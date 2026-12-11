"""Mirror the newest complete upstream OpenHoYoShade release to CNB."""
import hashlib
import importlib.util
import json
import os
import re
import tempfile
from pathlib import Path

import requests

spec = importlib.util.spec_from_file_location(
    "cnb", Path("cnb-lib/.github/scripts/publish-game-launcher-cnb.py"))
cnb = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cnb)
PROJECT = "openhoyoshade"


def version(tag):
    match = re.fullmatch(r"[vV](\d+)\.(\d+)\.(\d+)(?:-[Bb]eta\.(\d+))?", tag)
    if not match:
        return None
    return tuple(map(int, match.groups()[:3])) + (match[4] is None, int(match[4] or 0))


def upstream():
    response = requests.get(
        "https://api.github.com/repos/DuolaD/HoYoShade/releases",
        params={"per_page": 100},
        headers={"Authorization": "Bearer " + os.environ["GH_TOKEN"],
                 "Accept": "application/vnd.github+json"}, timeout=(20, 60))
    response.raise_for_status()
    candidates = []
    for record in response.json():
        tag = record.get("tag_name", "")
        order = version(tag)
        if order is None or record.get("draft"):
            continue
        name = "OpenHoYoShade-" + tag + ".zip"
        assets = {a["name"]: a for a in record.get("assets") or []}
        if all(n in assets for n in (name, name + ".sha256")):
            candidates.append((order, record, [assets[name + ".sha256"], assets[name]]))
    if not candidates:
        raise RuntimeError("No complete upstream OpenHoYoShade release")
    _, release, assets = max(candidates, key=lambda r: r[0])
    return release, assets


def fetch(asset, path):
    url = asset["browser_download_url"]
    if not url.startswith("https://github.com/DuolaD/HoYoShade/releases/download/"):
        raise RuntimeError("Unexpected upstream download URL")
    with requests.get(url, stream=True, timeout=(20, 120)) as r:
        r.raise_for_status()
        size = 0
        with path.open("wb") as f:
            for chunk in r.iter_content(1024 * 1024):
                size += len(chunk)
                if size > asset["size"]:
                    raise RuntimeError("Upstream asset exceeds declared size")
                f.write(chunk)
    if size != asset["size"]:
        raise RuntimeError("Upstream asset size mismatch")
    digest = asset.get("digest")
    if digest and digest.lower() != "sha256:" + cnb.sha(path):
        raise RuntimeError("Upstream API digest mismatch")


def main():
    if not cnb.TOKEN or cnb.REPO != "ethanshmily/github-mirror":
        raise RuntimeError("CNB repository configuration invalid")
    upstream_release, assets = upstream()
    tag = upstream_release["tag_name"]
    cnb.log("OpenHoYoShade upstream: " + tag)
    release = cnb.get_release(PROJECT, "OpenHoYoShade", False)
    manifest = cnb.get_release("manifests", "Software release manifests")
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        index = root / (PROJECT + ".json")
        exists = index.name in cnb.asset_names(manifest)
        previous = None
        if exists:
            cnb.public_download("manifests", index.name, index, 4 * 1024 * 1024)
            previous = json.loads(index.read_bytes())
            if previous.get("schema") != 1 or previous.get("project") != PROJECT:
                raise RuntimeError("Unexpected existing manifest schema")
        record = {"tag_name": PROJECT + "-" + tag, "download_tag": PROJECT,
                  "prerelease": bool(upstream_release.get("prerelease")),
                  "draft": False, "assets": []}
        existing = cnb.asset_names(release)
        for asset in assets:
            path = root / asset["name"]
            fetch(asset, path)
        checksum, archive = [root / a["name"] for a in assets]
        expected = checksum.read_text(encoding="utf-8-sig").split()[0].lower()
        if not re.fullmatch("[0-9a-f]{64}", expected) or cnb.sha(archive) != expected:
            raise RuntimeError("Upstream ZIP checksum mismatch")
        for path in (checksum, archive):
            if path.name in existing:
                cnb.verify(PROJECT, path, cnb.sha(path))
            else:
                cnb.upload(release, PROJECT, path)
            record["assets"].append({"name": path.name, "digest": "sha256:" + cnb.sha(path),
                                     "size": path.stat().st_size})
        entries = previous["releases"] if previous else []
        record["assets"].sort(key=lambda asset: asset["name"])
        old = next((e for e in entries if e["tag_name"] == record["tag_name"]), None)
        if old:
            old_assets = old["assets"]
            if len({asset["name"] for asset in old_assets}) != len(old_assets):
                raise RuntimeError("Duplicate OpenHoYoShade manifest assets")
            normalized = {**old, "assets": sorted(old_assets, key=lambda asset: asset["name"])}
            if normalized != record:
                raise RuntimeError("Upstream release assets changed for existing version")
        entries = [e for e in entries if e["tag_name"] != record["tag_name"]] + [record]
        content = (json.dumps({"schema": 1, "project": PROJECT, "releases": entries},
                              ensure_ascii=False, indent=2) + "\n").encode()
        if not exists or index.read_bytes() != content:
            index.write_bytes(content)
            cnb.upload(manifest, "manifests", index, overwrite=exists)
        cnb.log("CNB OpenHoYoShade manifest verified: " + tag)


if __name__ == "__main__":
    main()
