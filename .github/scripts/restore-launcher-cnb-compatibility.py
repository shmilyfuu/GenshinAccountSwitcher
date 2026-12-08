"""Publish the v1.0.0-test.1 upgrade bridge for pre-grouping clients."""
import importlib.util
import json
import tempfile
from pathlib import Path

spec = importlib.util.spec_from_file_location("cnb", Path(__file__).with_name("publish-game-launcher-cnb.py"))
cnb = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cnb)
TAG = "game-launcher-v1.0.0-test.1"
CHANNEL = "game-launcher-test"


def compatible_record(record, remote):
    if record.get("tag_name") != TAG or record.get("download_tag") != CHANNEL or record.get("prerelease") is not True or record.get("draft") is not False:
        raise RuntimeError("Unexpected grouped release record")
    assets = {a["name"]: a for a in record["assets"]}
    for name in cnb.NAMES:
        archive = remote[name]
        grouped = assets.get(cnb.grouped_name(TAG, name))
        expected = {"name": name, "digest": archive["digest"], "size": archive["size"]}
        if not grouped or any(grouped.get(k) != expected[k] for k in ("digest", "size")):
            raise RuntimeError("Grouped release does not match GitHub: " + name)
        if name in assets and assets[name] != expected:
            raise RuntimeError("Legacy asset digest mismatch: " + name)
        assets[name] = expected
    return {**record, "assets": sorted(assets.values(), key=lambda a: a["name"])}


def main():
    if not cnb.TOKEN or cnb.REPO != "ethanshmily/github-mirror":
        raise RuntimeError("CNB repository configuration invalid")
    manifest_release = cnb.get_release("manifests", "Software release manifests")
    with tempfile.TemporaryDirectory() as tmp:
        index = Path(tmp) / "game-launcher.json"
        cnb.public_download("manifests", index.name, index, 4 * 1024 * 1024)
        manifest = json.loads(index.read_bytes())
        if manifest.get("schema") != 1 or manifest.get("project") != "game-launcher":
            raise RuntimeError("Invalid launcher manifest")
        matches = [e for e in manifest["releases"] if e["tag_name"] == TAG]
        if len(matches) != 1:
            raise RuntimeError("Expected exactly one matching release")
        record = matches[0]
        remote = cnb.archived_assets(record)
        merged = compatible_record(record, remote)
        for name in cnb.NAMES:
            path = cnb.ROOT / name
            if path.stat().st_size != remote[name]["size"] or "sha256:" + cnb.sha(path) != remote[name]["digest"]:
                raise RuntimeError("Build artifact differs from GitHub release: " + name)
        if (cnb.ROOT / cnb.NAMES[1]).read_text(encoding="utf-8-sig").split()[0].lower() != cnb.sha(cnb.ROOT / cnb.NAMES[0]):
            raise RuntimeError("Archive checksum mismatch")
        release = cnb.get_release(TAG, "游戏启动管理器 v1.0.0-test.1", True)
        if not release.get("prerelease"):
            raise RuntimeError("Expected legacy prerelease")
        existing = cnb.asset_names(release)
        for name in reversed(cnb.NAMES):
            path = cnb.ROOT / name
            if name in existing:
                cnb.verify(TAG, path, cnb.sha(path))
            else:
                cnb.upload(release, TAG, path)
        manifest["releases"] = [merged if e["tag_name"] == TAG else e for e in manifest["releases"]]
        data = (json.dumps(manifest, ensure_ascii=False, indent=2) + "\n").encode()
        if index.read_bytes() != data:
            index.write_bytes(data)
            cnb.upload(manifest_release, "manifests", index, overwrite=True)
        else:
            cnb.verify("manifests", index, cnb.sha(index))
        cnb.log("Both grouped and legacy v1.0.0-test.1 download entries verified")


if __name__ == "__main__":
    main()
