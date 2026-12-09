"""Publish verified Game Launcher assets to a public CNB release repository."""
import hashlib
import json
import os
import re
import subprocess
import tempfile
import time
import traceback
from pathlib import Path
from urllib.parse import quote, urljoin, urlsplit

import requests

API = "https://api.cnb.cool"
TOKEN = os.environ.get("CNB_TOKEN", "")
REPO = os.environ.get("CNB_REPO", "").strip().removeprefix("https://cnb.cool/").rstrip("/").removesuffix(".git")
BRANCH = os.environ.get("CNB_BRANCH", "").strip()
VERSION = os.environ.get("VERSION", "")
PROJECT = "game-launcher"
TAG = PROJECT
VERSION_TAG = PROJECT + "-" + VERSION
NAMES = ("GameLauncher-Windows-x64.zip", "GameLauncher-Windows-x64.zip.sha256")
FPS_NAMES = ("fps-worker.zip", "fps-worker.zip.sha256")
ALL_NAMES = NAMES + FPS_NAMES
ROOT = Path("release")


def log(message):
    print(message, flush=True)


def api(method, path, *, data=None, params=None, allowed=(200,), operation="request"):
    url = urljoin(API + "/", path)
    parsed = urlsplit(url)
    if parsed.scheme != "https" or parsed.netloc != "api.cnb.cool":
        raise RuntimeError("Unexpected CNB API origin")
    try:
        r = requests.request(method, url, headers={"Authorization": "Bearer " + TOKEN,
                             "Accept": "application/json"}, json=data, params=params,
                             timeout=(20, 90), allow_redirects=False)
    except requests.RequestException:
        raise RuntimeError("CNB API network error") from None
    if r.status_code not in allowed:
        detail = ""
        if operation in ("release list", "release detail", "release creation", "asset upload URL"):
            try:
                payload = r.json()
                if isinstance(payload, dict):
                    parts = [str(payload[k]) for k in ("code", "message", "msg", "error", "error_description")
                             if isinstance(payload.get(k), (str, int))]
                    detail = " | ".join(parts)
            except ValueError:
                pass
            detail = detail.replace(TOKEN, "[REDACTED]") if TOKEN else detail
            detail = re.sub(r"https?://[^\s]+", "[URL]", detail)
            detail = re.sub(r"[\r\n\x00-\x1f]", " ", detail)[:500]
            if detail:
                detail = ": " + detail
        raise RuntimeError(f"CNB API {method} ({operation}): HTTP {r.status_code}{detail}")
    if not r.content:
        return None
    try:
        return r.json()
    except ValueError:
        if method in ("POST","DELETE") and r.status_code in (200, 201, 204):
            return None
        raise RuntimeError("Invalid CNB API response") from None


def releases():
    for page in range(1, 101):
        batch = api("GET", f"/{REPO}/-/releases", params={"page": page, "page_size": 50}, operation="release list")
        if batch is None:
            return
        if not isinstance(batch, list):
            raise RuntimeError("Invalid CNB release list")
        yield from batch
        if len(batch) < 50:
            return
    raise RuntimeError("CNB release pagination limit exceeded")


def find_release(tag):
    return next((r for r in releases() if r.get("tag_name") == tag), None)


def asset_names(release):
    assets = release.get("assets")
    if assets is None:
        return set()
    if not isinstance(assets, list) or any(not isinstance(a, dict) for a in assets):
        raise RuntimeError("Invalid CNB release asset list")
    return {a["name"] for a in assets if isinstance(a.get("name"), str)}


def release_detail(release):
    rid = quote(str(release["id"]), safe="")
    detail = api("GET", f"/{REPO}/-/releases/{rid}", operation="release detail")
    if not isinstance(detail, dict) or str(detail.get("id")) != str(release["id"]):
        raise RuntimeError("Invalid CNB release detail")
    return detail


def resolve_target():
    target = BRANCH or "main"
    ref = "refs/heads/" + target
    # Use the Git ref itself rather than assuming an API response schema.
    result = subprocess.run(
        ["git", "-c", "credential.helper=", "ls-remote", "--exit-code", "--heads",
         f"https://cnb.cool/{REPO}", ref],
        capture_output=True, text=True, timeout=30,
        env={**os.environ, "GIT_TERMINAL_PROMPT": "0"})
    for line in result.stdout.splitlines():
        fields = line.split()
        if result.returncode == 0 and len(fields) == 2 and fields[1] == ref and re.fullmatch(r"[0-9a-f]{40}", fields[0]):
            log(f"CNB release target: {target} ({fields[0]})")
            return fields[0]
    raise RuntimeError(f"Cannot resolve public CNB Git ref {ref}: git exit {result.returncode}")


def get_release(tag, title, pre=False):
    release = find_release(tag)
    if release is None:
        target = resolve_target()
        log(f"Creating CNB release: {tag}; target={target}; prerelease={pre}")
        release = api("POST", f"/{REPO}/-/releases", allowed=(201,), operation="release creation", data={
            "tag_name": tag, "target_commitish": target, "name": title,
            "body": "Verified release assets from GitHub Actions.",
            "draft": False, "prerelease": pre, "make_latest": "false",
        })
    if not isinstance(release, dict) or not release.get("id") or release.get("draft"):
        raise RuntimeError("Invalid CNB release")
    release = release_detail(release)
    if release.get("tag_name") != tag or release.get("draft"):
        raise RuntimeError("CNB release identity mismatch")
    log(f"CNB release ready: {tag}; id={release['id']}; assets={len(asset_names(release))}; asset field={type(release.get('assets')).__name__}")
    return release


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def public_url(tag, name):
    return f"https://cnb.cool/{REPO}/-/releases/download/{quote(tag, safe='')}/{quote(name, safe='')}"


def public_download(tag, name, target, limit):
    try:
        with requests.get(public_url(tag, name), stream=True, timeout=(20, 120)) as r:
            if r.status_code != 200:
                raise RuntimeError(f"Anonymous download HTTP {r.status_code}: {name}")
            total = 0
            with target.open("wb") as f:
                for chunk in r.iter_content(1024 * 1024):
                    total += len(chunk)
                    if total > limit:
                        raise RuntimeError(f"Anonymous download exceeds expected size: {name}")
                    f.write(chunk)
    except requests.RequestException:
        raise RuntimeError(f"Anonymous download network error: {name}") from None


def verify(tag, path, expected):
    with tempfile.TemporaryDirectory() as tmp:
        target = Path(tmp) / path.name
        public_download(tag, path.name, target, path.stat().st_size)
        if sha(target) != expected:
            raise RuntimeError(f"Anonymous download digest mismatch: {path.name}")
    log(f"Anonymous SHA-256 verified: {path.name}")


def upload(release, tag, path, overwrite=False):
    rid = quote(str(release["id"]), safe="")
    expected = sha(path)
    timeout = max(900, min(3600, int(os.environ.get("CNB_UPLOAD_TIMEOUT", "900"))))
    for attempt in range(1, 4):
        try:
            signed = api("POST", f"/{REPO}/-/releases/{rid}/asset-upload-url", allowed=(201,), operation="asset upload URL",
                         data={"asset_name": path.name, "size": path.stat().st_size,
                               "overwrite": overwrite, "ttl": 0})
            if not isinstance(signed, dict) or not all(isinstance(signed.get(k), str) and signed[k] for k in ("upload_url", "verify_url")):
                raise RuntimeError("CNB upload URL response lacks required fields")
            url = signed["upload_url"]
            confirmation = urljoin(API + "/", signed["verify_url"])
            parsed_upload = urlsplit(url)
            if parsed_upload.scheme != "https" or not parsed_upload.hostname or parsed_upload.username or parsed_upload.password or urlsplit(confirmation).scheme != "https" or urlsplit(confirmation).netloc != "api.cnb.cool":
                raise RuntimeError("Invalid signed upload or confirmation origin")
            log(f"Uploading {path.name}: {path.stat().st_size} bytes; attempt {attempt}/3; "
                f"authorization expires_in_sec={signed.get('expires_in_sec')}")
            # CNB-hosted upload endpoints accept Bearer authentication. Never send
            # the access token to a separate presigned object-storage host.
            args = ["curl", "--silent", "--output", os.devnull, "--connect-timeout", "20",
                    "--max-time", str(timeout), "--request", "PUT", "--upload-file", str(path),
                    "--write-out", "%{http_code} %{size_upload} %{speed_upload} %{time_total}"]
            if parsed_upload.netloc in ("api.cnb.cool", "cnb.cool"):
                args += ["--header", "Authorization: Bearer " + TOKEN]
            args += ["--url", url]
            result = subprocess.run(args, capture_output=True, text=True, timeout=timeout+10)
            fields = result.stdout.strip().split()
            if len(fields) == 4:
                try:
                    code, sent, speed, elapsed = map(float, fields)
                    log(f"Upload metrics: HTTP {int(code)}, {int(sent)} bytes, "
                        f"{speed / 1024:.1f} KiB/s, {elapsed:.1f}s")
                except (ValueError, OverflowError):
                    pass
            if result.returncode or not fields or fields[0] not in ("200", "201", "204"):
                raise RuntimeError(f"CNB upload failed: curl exit {result.returncode}, HTTP {fields[0] if fields and re.fullmatch(r'\d{3}', fields[0]) else 'unknown'}")
            api("POST", confirmation, params={"ttl": 0}, allowed=(200, 201, 204), operation="asset confirmation")
            log(f"CNB upload confirmed: {path.name}")
            for check in range(4):
                try:
                    verify(tag, path, expected)
                    return
                except RuntimeError:
                    if check == 3:
                        raise
                    time.sleep(3)
        except (RuntimeError, subprocess.TimeoutExpired, KeyError) as e:
            log(str(e) if isinstance(e, RuntimeError) else f"Upload failure: {type(e).__name__}")
            if not overwrite:
                current = find_release(tag)
                if current and path.name in asset_names(release_detail(current)):
                    verify(tag, path, expected)
                    return
            if attempt == 3:
                raise RuntimeError(f"CNB upload failed after three attempts: {path.name}") from None
            time.sleep(attempt * 5)


def version_of(record):
    m = re.fullmatch(r"game-launcher-v(\d+)\.(\d+)\.(\d+)(?:-test\.(\d+))?", record.get("tag_name", ""))
    if not m or record.get("draft") is not False or record.get("prerelease") is not (m[4] is not None):
        raise RuntimeError("Invalid launcher release record")
    return tuple(map(int,m.groups()[:3])) + (int(m[4] or 0),)


def keep_recent(entries):
    for entry in entries:
        version_of(entry)
    if len({e["tag_name"] for e in entries}) != len(entries):
        raise RuntimeError("Duplicate launcher version")
    return sorted([e for pre in (False, True) for e in sorted(
        (r for r in entries if r["prerelease"] is pre), key=version_of, reverse=True)[:3]], key=version_of, reverse=True)


def grouped_name(tag, original):
    if original not in ALL_NAMES:
        raise RuntimeError("Invalid launcher filename")
    version = tag.removeprefix(PROJECT+"-")
    stem = "fps-worker-" + version + ".zip" if original in FPS_NAMES else "GameLauncher-" + version + "-Windows-x64.zip"
    return stem + (".sha256" if original.endswith(".sha256") else "")


def archived_assets(record):
    tag=record["tag_name"]
    version_of(record)
    try:
        response=requests.get("https://api.github.com/repos/shmilyfuu/GenshinAccountSwitcher/releases/tags/"+tag,
                              timeout=(20,60), headers={"Accept":"application/vnd.github+json"})
    except requests.RequestException:
        raise RuntimeError("GitHub archive request failed") from None
    if response.status_code!=200:
        raise RuntimeError("GitHub archive missing: "+tag)
    remote=response.json()
    if remote.get("tag_name")!=tag or remote.get("draft") or bool(remote.get("prerelease"))!=record["prerelease"]:
        raise RuntimeError("GitHub archive identity mismatch: "+tag)
    assets={a["name"]:a for a in remote["assets"]}
    if not all(name in assets and re.fullmatch(r"sha256:[a-f0-9]{64}",assets[name].get("digest") or "") for name in NAMES):
        raise RuntimeError("GitHub archive assets unverified: "+tag)
    return assets


def channel_tag(pre):
    return PROJECT + ("-test" if pre else "")


def channel_release(pre):
    title = "游戏启动管理器 · " + ("测试版" if pre else "正式版")
    release = get_release(channel_tag(pre), title, pre)
    if release.get("name") != title or bool(release.get("prerelease")) != pre:
        api("PATCH", f"/{REPO}/-/releases/{quote(str(release['id']),safe='')}",
            data={"name":title,"prerelease":pre,"make_latest":"false"}, operation="channel metadata")
        release=release_detail(release)
    return release


def group_record(record, release, root, source_paths=None):
    tag=record["tag_name"]
    destination=channel_tag(record["prerelease"])
    source=record.get("download_tag")
    grouped=source is not None
    if source not in (None,PROJECT,destination):
        raise RuntimeError("Invalid launcher download tag")
    remote=archived_assets(record)
    old={a["name"]:a for a in record["assets"]}
    def old_asset(original):
        return old.get(grouped_name(tag,original) if grouped else original)
    fps_present=[bool(old_asset(n)) for n in FPS_NAMES]
    if any(fps_present) and not all(fps_present):
        raise RuntimeError("Incomplete FPS release metadata: "+tag)
    names=ALL_NAMES if all(fps_present) else NAMES
    if not all(n in remote and re.fullmatch(r"sha256:[a-f0-9]{64}",remote[n].get("digest") or "") for n in names):
        raise RuntimeError("GitHub component archive assets unverified: "+tag)
    result={"tag_name":tag,"download_tag":destination,"prerelease":record["prerelease"],"draft":False,"assets":[]}
    existing=asset_names(release_detail(release))
    for original in reversed(names):
        filename=grouped_name(tag,original)
        asset=old_asset(original)
        archive=remote[original]
        if not asset or asset.get("digest")!=archive["digest"] or asset.get("size")!=archive["size"]:
            raise RuntimeError("Launcher release digest mismatch: "+tag)
        path=root/filename
        if source_paths is not None:
            path.write_bytes(source_paths[original].read_bytes())
        else:
            if filename in existing:
                public_download(destination,filename,path,archive["size"])
            else:
                public_download(source if grouped else tag,filename if grouped else original,path,archive["size"])
        if path.stat().st_size!=archive["size"] or "sha256:"+sha(path)!=archive["digest"]:
            raise RuntimeError("Launcher source file mismatch: "+filename)
        if filename not in existing:
            upload(release,destination,path)
        else:
            verify(destination,path,sha(path))
        result["assets"].append({"name":filename,"digest":archive["digest"],"size":archive["size"]})
    if grouped and any(n in old for n in NAMES):
        for original in NAMES:
            alias=old.get(original)
            archive=remote[original]
            if not alias or alias.get("digest")!=archive["digest"] or alias.get("size")!=archive["size"]:
                raise RuntimeError("Invalid legacy compatibility asset: "+tag)
            result["assets"].append(alias)
    result["assets"].sort(key=lambda a:a["name"])
    return result


def cleanup(releases_by_channel, kept):
    keep_tags={r["tag_name"] for r in kept}
    compatible_tags={r["tag_name"] for r in kept if set(NAMES).issubset({a["name"] for a in r["assets"]})}
    cutoffs={}
    for pre in (False,True):
        versions=[version_of(r) for r in kept if r["prerelease"] is pre]
        if len(versions)==3:
            cutoffs[pre]=min(versions)
    # Discover legacy releases even if a previous run already updated the manifest.
    for legacy in list(releases()):
        tag=legacy.get("tag_name","")
        if not re.fullmatch(r"game-launcher-v\d+\.\d+\.\d+(?:-test\.\d+)?",tag) or tag in compatible_tags:
            continue
        record={"tag_name":tag,"draft":False,"prerelease":"-test." in tag}
        version=version_of(record)
        cutoff=cutoffs.get(record["prerelease"])
        if tag not in keep_tags and (cutoff is None or version>=cutoff):
            continue
        remote=archived_assets(record)
        detail=release_detail(legacy)
        legacy_names=asset_names(detail)
        if detail["tag_name"]!=tag or bool(detail.get("prerelease"))!=record["prerelease"] or legacy_names not in (set(NAMES),set(ALL_NAMES)):
            raise RuntimeError("Unexpected legacy release assets: "+tag)
        for name in sorted(legacy_names):
            with tempfile.TemporaryDirectory() as tmp:
                path=Path(tmp)/name
                public_download(tag,name,path,remote[name]["size"])
                if path.stat().st_size!=remote[name]["size"] or "sha256:"+sha(path)!=remote[name]["digest"]:
                    raise RuntimeError("Legacy archive digest mismatch: "+tag)
        api("DELETE",f"/{REPO}/-/releases/{quote(str(detail['id']),safe='')}",allowed=(200,204),operation="legacy release deletion")
        api("DELETE",f"/{REPO}/-/git/tags/{quote(tag,safe='')}",allowed=(200,204,404),operation="legacy tag deletion")
        log("Removed archived legacy release: "+tag)
    for pre,release in releases_by_channel.items():
        current=release_detail(release)
        destination=channel_tag(pre)
        keep_names={a["name"] for r in kept if r["prerelease"] is pre for a in r["assets"]}
        for asset in current.get("assets") or []:
            name=asset.get("name","")
            match=re.fullmatch(r"GameLauncher-(v\d+\.\d+\.\d+(?:-test\.\d+)?)-Windows-x64\.zip(\.sha256)?",name)
            fps_match=re.fullmatch(r"fps-worker-(v\d+\.\d+\.\d+(?:-test\.\d+)?)\.zip(\.sha256)?",name)
            if (not match and not fps_match) or name in keep_names:
                continue
            is_fps=fps_match is not None
            match=fps_match or match
            tag=PROJECT+"-"+match[1]
            record={"tag_name":tag,"draft":False,"prerelease":"-test." in tag}
            version=version_of(record)
            cutoff=cutoffs.get(record["prerelease"])
            if record["prerelease"]!=pre:
                if not (not pre and record["prerelease"] and (tag in keep_tags or (cutoff is not None and version<cutoff))):
                    continue
            elif cutoff is None or version>=cutoff:
                continue
            pair=FPS_NAMES if is_fps else NAMES
            original=pair[1] if match[2] else pair[0]
            remote=archived_assets(record)[original]
            with tempfile.TemporaryDirectory() as tmp:
                path=Path(tmp)/name
                public_download(destination,name,path,remote["size"])
                if path.stat().st_size!=remote["size"] or "sha256:"+sha(path)!=remote["digest"]:
                    raise RuntimeError("Archived attachment digest mismatch: "+name)
            api("DELETE",f"/{REPO}/-/releases/{quote(str(current['id']),safe='')}/assets/{quote(str(asset['id']),safe='')}",allowed=(200,204),operation="asset deletion")
            log("Removed archived CNB attachment: "+name)


def main():
    if not TOKEN or REPO != "ethanshmily/github-mirror":
        raise RuntimeError("CNB repository configuration invalid")
    if not re.fullmatch(r"v\d+\.\d+\.\d+(?:-test\.\d+)?",VERSION):
        raise RuntimeError("Invalid VERSION")
    expected={name:sha(ROOT/name) for name in ALL_NAMES}
    for archive,checksum in (NAMES,FPS_NAMES):
        if (ROOT/checksum).read_text(encoding="utf-8-sig").split()[0].lower()!=expected[archive]:
            raise RuntimeError("Source checksum mismatch: "+archive)
    record={"tag_name":VERSION_TAG,"prerelease":"-test." in VERSION,"draft":False,
            "assets":[{"name":name,"digest":"sha256:"+expected[name],"size":(ROOT/name).stat().st_size} for name in ALL_NAMES]}
    releases_by_channel={pre:channel_release(pre) for pre in (False,True)}
    index_release=get_release("manifests","Software release manifests")
    with tempfile.TemporaryDirectory() as tmp:
        root=Path(tmp)
        index=root/(PROJECT+".json")
        exists=index.name in asset_names(index_release)
        entries=[]
        if exists:
            public_download("manifests",index.name,index,4*1024*1024)
            data=json.loads(index.read_bytes())
            if data.get("schema")!=1 or data.get("project")!=PROJECT:
                raise RuntimeError("Invalid launcher manifest")
            entries=data["releases"]
        previous=next((e for e in entries if e["tag_name"]==VERSION_TAG),None)
        if previous:
            known={a["name"]:a["digest"] for a in previous["assets"]}
            if any(known.get(grouped_name(VERSION_TAG,n) if previous.get("download_tag") in (PROJECT,PROJECT+"-test") else n)!="sha256:"+expected[n] for n in ALL_NAMES):
                raise RuntimeError("Immutable launcher release changed")
        if previous and previous.get("download_tag"):
            record=previous
        all_entries=[e for e in entries if e["tag_name"]!=VERSION_TAG]+[record]
        selected=keep_recent(all_entries)
        kept=[]
        for entry in selected:
            kept.append(group_record(entry,releases_by_channel[entry["prerelease"]],root,{n:ROOT/n for n in ALL_NAMES} if entry["tag_name"]==VERSION_TAG else None))
        content=(json.dumps({"schema":1,"project":PROJECT,"releases":kept},ensure_ascii=False,indent=2)+"\n").encode()
        if not index.exists() or index.read_bytes()!=content:
            index.write_bytes(content)
            upload(index_release,"manifests",index,overwrite=exists)
        cleanup(releases_by_channel,kept)
    log("CNB grouped launcher release and manifest verified: "+VERSION_TAG)


if __name__ == "__main__":
    try:
        main()
    except Exception as e:
        log(str(e) if isinstance(e,RuntimeError) else f"Unexpected {type(e).__name__}")
        for frame in traceback.extract_tb(e.__traceback__):
            if Path(frame.filename).name==Path(__file__).name:
                log(f"Failure location: {frame.name}:{frame.lineno}")
        raise SystemExit(1) from None
