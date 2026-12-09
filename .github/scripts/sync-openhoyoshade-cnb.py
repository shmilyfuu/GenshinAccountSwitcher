"""Mirror the latest verified OpenHoYoShade release to CNB."""
import importlib.util
import json
import re
import tempfile
from pathlib import Path

import requests

spec = importlib.util.spec_from_file_location("publisher", Path(__file__).with_name("publish-game-launcher-cnb.py"))
publisher = importlib.util.module_from_spec(spec)
spec.loader.exec_module(publisher)
PROJECT = "openhoyoshade"
UPSTREAM = "https://api.github.com/repos/DuolaD/HoYoShade/releases?per_page=100"
VERSION_RE = re.compile(r"[vV](\d{1,6})\.(\d{1,6})\.(\d{1,6})(?:-(test|[Bb]eta)\.(\d{1,6}))?")


def version(tag):
    m = VERSION_RE.fullmatch(tag)
    if not m:
        return None
    return tuple(map(int, m.groups()[:3])) + (0 if m[4] else 1, int(m[5] or 0))


def upstream():
    response = requests.get(UPSTREAM, timeout=(20, 90), headers={"Accept": "application/vnd.github+json"})
    response.raise_for_status()
    releases = response.json()
    candidates = []
    for release in releases:
        tag = release.get("tag_name", "")
        key = version(tag)
        if key is None or release.get("draft"):
            continue
        name = f"OpenHoYoShade-{tag}.zip"
        assets = {a["name"]: a for a in release.get("assets", [])}
        if all(n in assets and re.fullmatch(r"sha256:[a-f0-9]{64}", assets[n].get("digest") or "") for n in (name, name+".sha256")):
            candidates.append((key, tag, release, [assets[name], assets[name+".sha256"]]))
    if not candidates:
        raise RuntimeError("No verified OpenHoYoShade release")
    return max(candidates, key=lambda x: x[0])[1:]


def download(asset, path):
    url = asset["browser_download_url"]
    if not url.startswith("https://github.com/DuolaD/HoYoShade/releases/download/"):
        raise RuntimeError("Unexpected OpenHoYoShade download origin")
    total = 0
    with requests.get(url, stream=True, timeout=(20,120)) as response:
        response.raise_for_status()
        with path.open("wb") as output:
            for chunk in response.iter_content(1024*1024):
                total += len(chunk)
                if total > asset["size"]:
                    raise RuntimeError("OpenHoYoShade archive size mismatch")
                output.write(chunk)
    if total != asset["size"] or "sha256:"+publisher.sha(path) != asset["digest"]:
        raise RuntimeError("OpenHoYoShade archive digest mismatch")


def main():
    if not publisher.TOKEN or publisher.REPO != "ethanshmily/github-mirror":
        raise RuntimeError("CNB repository configuration invalid")
    tag, release, assets = upstream()
    channel = publisher.get_release(PROJECT, "OpenHoYoShade")
    index_release = publisher.get_release("manifests", "Software release manifests")
    existing = publisher.asset_names(publisher.release_detail(channel))
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        paths = [root / asset["name"] for asset in assets]
        for asset, path in zip(assets, paths):
            download(asset,path)
        if paths[1].read_text(encoding="utf-8-sig").split()[0].lower() != publisher.sha(paths[0]):
            raise RuntimeError("OpenHoYoShade checksum mismatch")
        for asset, path in zip(assets, paths):
            if path.name in existing:
                publisher.verify(PROJECT,path,publisher.sha(path))
            else:
                publisher.upload(channel,PROJECT,path)
        record = {"tag_name":PROJECT+"-"+tag,"download_tag":PROJECT,
                  "prerelease":bool(release.get("prerelease")),"draft":False,
                  "assets":[{"name":a["name"],"digest":a["digest"],"size":a["size"]} for a in assets]}
        index = root/(PROJECT+".json")
        exists = index.name in publisher.asset_names(publisher.release_detail(index_release))
        records = []
        if exists:
            publisher.public_download("manifests",index.name,index,4*1024*1024)
            data = json.loads(index.read_bytes())
            if data.get("schema") != 1 or data.get("project") != PROJECT:
                raise RuntimeError("Invalid OpenHoYoShade manifest")
            records = data["releases"]
            for old in records:
                if old["tag_name"] == record["tag_name"]:
                    old_digests = {a["name"]:a["digest"] for a in old["assets"]}
                    if any(old_digests.get(a["name"]) != a["digest"] for a in record["assets"]):
                        raise RuntimeError("Immutable OpenHoYoShade release changed")
        records = [r for r in records if r["tag_name"] != record["tag_name"]] + [record]
        content = (json.dumps({"schema":1,"project":PROJECT,"releases":records},ensure_ascii=False,indent=2)+"\n").encode()
        if not index.exists() or index.read_bytes()!=content:
            index.write_bytes(content)
            publisher.upload(index_release,"manifests",index,overwrite=exists)
        else:
            publisher.verify("manifests",index,publisher.sha(index))
    publisher.log("CNB OpenHoYoShade release verified: "+tag)


if __name__ == "__main__":
    main()
