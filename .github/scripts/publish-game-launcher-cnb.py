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
TAG = PROJECT + "-" + VERSION
NAMES = ("GameLauncher-Windows-x64.zip", "GameLauncher-Windows-x64.zip.sha256")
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
        if method == "POST" and r.status_code in (200, 201, 204):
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
                    "--max-time", "900", "--request", "PUT", "--upload-file", str(path),
                    "--write-out", "%{http_code} %{size_upload} %{speed_upload} %{time_total}"]
            if parsed_upload.netloc in ("api.cnb.cool", "cnb.cool"):
                args += ["--header", "Authorization: Bearer " + TOKEN]
            args += ["--url", url]
            result = subprocess.run(args, capture_output=True, text=True, timeout=910)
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


def main():
    if not TOKEN:
        raise RuntimeError("CNB_TOKEN is missing")
    if not re.fullmatch(r"[A-Za-z0-9_.-]+(?:/[A-Za-z0-9_.-]+)+", REPO) or any(
            part in (".", "..") for part in REPO.split("/")):
        raise RuntimeError("CNB_REPO repository variable is missing or invalid; use org/repo")
    if not re.fullmatch(r"v\d+\.\d+\.\d+(?:-test\.\d+)?", VERSION):
        raise RuntimeError("Invalid VERSION")
    expected = {name: sha(ROOT / name) for name in NAMES}
    sidecar = (ROOT / NAMES[1]).read_text(encoding="utf-8-sig").split()[0].lower()
    if sidecar != expected[NAMES[0]]:
        raise RuntimeError("Source checksum mismatch")
    pre = "-test." in VERSION
    release = get_release(TAG, "游戏启动管理器 " + VERSION, pre)
    if bool(release.get("prerelease")) != pre:
        raise RuntimeError("Release prerelease state mismatch")
    existing = asset_names(release)
    # Verify the small checksum attachment first, before transferring the ZIP.
    for name in reversed(NAMES):
        if name in existing:
            verify(TAG, ROOT / name, expected[name])
        else:
            upload(release, TAG, ROOT / name)
    record = {"tag_name": TAG, "prerelease": pre, "draft": False,
              "assets": [{"name": n, "digest": "sha256:" + expected[n],
                          "size": (ROOT / n).stat().st_size} for n in sorted(NAMES)]}
    index_release = get_release("manifests", "Software release manifests")
    index_name = PROJECT + ".json"
    with tempfile.TemporaryDirectory() as tmp:
        index = Path(tmp) / index_name
        entries = []
        index_exists = index_name in asset_names(index_release)
        if index_exists:
            public_download("manifests", index_name, index, 4 * 1024 * 1024)
            manifest = json.loads(index.read_bytes())
            if manifest.get("schema") != 1 or manifest.get("project") != PROJECT:
                raise RuntimeError("Existing manifest schema mismatch")
            entries = manifest["releases"]
            if not isinstance(entries, list):
                raise RuntimeError("Invalid existing manifest release list")
        previous = next((entry for entry in entries if entry["tag_name"] == TAG), None)
        if previous is not None and previous != record:
            raise RuntimeError("Immutable release record changed")
        entries = [entry for entry in entries if entry["tag_name"] != TAG] + [record]
        entries.sort(key=lambda entry: entry["tag_name"])
        content = (json.dumps({"schema": 1, "project": PROJECT, "releases": entries},
                              ensure_ascii=False, indent=2) + "\n").encode()
        if index.exists() and index.read_bytes() == content:
            log("CNB manifest unchanged")
        else:
            index.write_bytes(content)
            upload(index_release, "manifests", index, overwrite=index_exists)
    log(f"CNB release and manifest verified: {TAG}")


if __name__ == "__main__":
    try:
        main()
    except Exception as e:
        log(str(e) if isinstance(e, RuntimeError) else f"Unexpected {type(e).__name__}")
        for frame in traceback.extract_tb(e.__traceback__):
            if Path(frame.filename).name == Path(__file__).name:
                log(f"Failure location: {frame.name}:{frame.lineno}")
        raise SystemExit(1) from None
