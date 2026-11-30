"""Publish a verified project release index."""
import base64
import json
import time

import requests


def update_manifest(api, repo, project, tag, prerelease, root, expected):
    branch = repo.get("default_branch") or "main"
    if branch != "main":
        raise RuntimeError("Manifest repository must use main")
    if project not in ("genshin-account-switcher", "openhoyoshade") or not tag.startswith(project + "-"):
        raise RuntimeError("Invalid manifest project or tag")
    path = f"manifests/{project}.json"
    endpoint = "/contents/" + path
    record = {
        "tag_name": tag,
        "prerelease": bool(prerelease),
        "draft": False,
        "assets": [
            {"name": name, "digest": "sha256:" + digest, "size": (root / name).stat().st_size}
            for name, digest in sorted(expected.items())
        ],
    }
    current = api("GET", endpoint, params={"ref": branch}, allowed=(200, 404))
    if current is not None:
        if not isinstance(current, dict) or current.get("encoding") != "base64":
            raise RuntimeError("Invalid existing manifest response")
        manifest = json.loads(base64.b64decode(current["content"]))
        if manifest.get("schema") != 1 or manifest.get("project") != project:
            raise RuntimeError("Existing manifest schema mismatch")
        releases = manifest["releases"]
        if not isinstance(releases, list):
            raise RuntimeError("Invalid existing release list")
    else:
        releases = []
    previous = next((entry for entry in releases if entry["tag_name"] == tag), None)
    if previous is not None and previous["assets"] != record["assets"]:
        raise RuntimeError("Published manifest asset digest changed for immutable release")
    releases = [entry for entry in releases if entry["tag_name"] != tag] + [record]
    releases.sort(key=lambda entry: entry["tag_name"])
    manifest = {"schema": 1, "project": project, "releases": releases}
    content = (json.dumps(manifest, ensure_ascii=False, indent=2) + "\n").encode()
    if current is None or base64.b64decode(current["content"]) != content:
        data = {"content": base64.b64encode(content).decode(), "branch": branch,
                "message": "Publish verified " + tag}
        if current is None:
            api("POST", endpoint, data=data, allowed=(200, 201))
        else:
            data["sha"] = current["sha"]
            api("PUT", endpoint, data=data, allowed=(200, 201))
        print("Manifest committed: " + path, flush=True)
    else:
        print("Manifest unchanged: " + path, flush=True)
    raw = f"https://raw.gitcode.com/Ethanshmily/software-releases/raw/{branch}/{path}"
    last = "unavailable"
    for attempt in range(5):
        try:
            response = requests.get(raw, timeout=(15, 45), headers={"Cache-Control": "no-cache"})
            last = f"HTTP {response.status_code}"
            if response.status_code == 200 and response.json() == manifest:
                print("Anonymous static manifest verified: " + raw, flush=True)
                return
            if response.status_code == 200:
                last = "stale or unexpected content"
            if response.status_code == 429:
                break
        except (requests.RequestException, ValueError):
            last = "invalid response"
        if attempt < 4:
            time.sleep(5)
    raise RuntimeError("Anonymous static manifest verification failed: " + last)
