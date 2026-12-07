"""Publish a verified project release index."""
import base64
import json
import os
import subprocess
import time
from urllib.parse import urlsplit

import requests


MANIFEST_TAG = "manifests"
DOWNLOAD_BASE = "https://gitcode.com/Ethanshmily/software-releases/releases/download/manifests/"


def upload_release_asset(api, tag, file, *, timeout_seconds=180, diagnostics=False):
    """Retry transient upload failures using a fresh signed URL."""
    name = file.name
    release_path = f"/releases/tags/{tag}"
    for attempt in range(1, 4):
        if attempt > 1:
            time.sleep(5 * (attempt - 1))
            if any(a.get("name") == name for a in api("GET", release_path).get("assets", [])):
                print(f"Attachment already received: {name}; will verify digest", flush=True)
                return
        print(f"Uploading {name} ({file.stat().st_size} bytes), attempt {attempt}/3", flush=True)
        upload = api("GET", f"/releases/{tag}/upload_url", params={"file_name": name})
        url = upload["url"]
        if urlsplit(url).scheme != "https":
            raise RuntimeError("Insecure upload URL")
        write_out = "%{http_code}"
        if diagnostics:
            write_out += "\\n%{size_upload}\\n%{speed_upload}\\n%{time_total}\\n%{time_connect}\\n%{time_starttransfer}"
        args = ["curl", "--silent", "--output", os.devnull, "--write-out", write_out,
                "--connect-timeout", "20", "--max-time", str(timeout_seconds), "--upload-file", str(file)]
        for key, value in upload["headers"].items():
            args.extend(["--header", f"{key}: {value}"])
        args.extend(["--url", url])
        try:
            result = subprocess.run(args, capture_output=True, text=True, timeout=timeout_seconds + 10)
        except subprocess.TimeoutExpired:
            error = "process deadline exceeded"
        else:
            fields = result.stdout.strip().splitlines()
            code = fields[0] if fields else "000"
            if diagnostics and len(fields) == 6:
                try:
                    sent, speed, elapsed, connect, response = map(float, fields[1:])
                    print(f"Upload metrics: {name}, HTTP {code}, "
                          f"{int(sent)}/{file.stat().st_size} bytes, "
                          f"{speed / 1024:.1f} KiB/s, {elapsed:.1f}s total, "
                          f"{connect:.2f}s connect, {response:.2f}s first response byte", flush=True)
                except ValueError:
                    print(f"Upload metrics unavailable: {name}", flush=True)
            if result.returncode:
                error = f"curl exit {result.returncode}"
            elif code in ("200", "201", "204"):
                print(f"Uploaded {name}: HTTP {code}", flush=True)
                return
            else:
                error = f"HTTP {code}"
                if code not in ("000", "203", "403", "408", "409", "425", "429", "500", "502", "503", "504"):
                    raise RuntimeError(f"Upload {name}: {error}")
        print(f"Upload attempt {attempt}/3 failed: {name}, {error}", flush=True)
    if any(a.get("name") == name for a in api("GET", release_path).get("assets", [])):
        print(f"Attachment already received: {name}; will verify digest", flush=True)
        return
    raise RuntimeError(f"Upload failed after 3 attempts: {name}, {error}")


def public_manifest(name):
    try:
        response = requests.get(DOWNLOAD_BASE + name, timeout=(15, 30))
        if response.status_code == 200:
            return response.content
    except requests.RequestException:
        pass
    return None


def attachment_release(api, branch):
    path = f"/releases/tags/{MANIFEST_TAG}"
    release = api("GET", path, allowed=(200, 404))
    if release is None:
        try:
            api("POST", "/releases", data={
                "tag_name": MANIFEST_TAG, "name": "软件版本清单",
                "body": "各软件及组件的公开版本索引。",
                "target_commitish": branch, "release_status": "pre"
            }, allowed=(200, 201))
        except RuntimeError:
            # Another project may have created the shared release.
            if api("GET", path, allowed=(200, 404)) is None:
                raise
        release = api("GET", path)
    return release


def upload_manifest(api, name, content):
    info = api("GET", f"/releases/{MANIFEST_TAG}/upload_url", params={"file_name": name})
    if urlsplit(info["url"]).scheme != "https":
        raise RuntimeError("Insecure manifest upload URL")
    try:
        response = requests.put(info["url"], headers=info["headers"], data=content,
                                timeout=(20, 60), allow_redirects=False)
    except requests.RequestException:
        raise RuntimeError("Manifest upload network failure") from None
    if response.status_code not in (200, 201, 204):
        raise RuntimeError(f"Manifest upload HTTP {response.status_code}")


def verify_manifest(name, content):
    for attempt in range(12):
        if public_manifest(name) == content:
            print("Anonymous manifest attachment verified: " + name, flush=True)
            return True
        if attempt < 11:
            time.sleep(5)
    return False


def deliver_manifest(api, branch, name, content):
    path = f"/releases/tags/{MANIFEST_TAG}"
    release = attachment_release(api, branch)
    existing = [a for a in release.get("assets", []) if a.get("name") == name]
    old = public_manifest(name) if existing else None
    if len(existing) == 1 and old == content:
        print("Manifest attachment unchanged: " + name, flush=True)
        return
    for asset in existing:
        asset_id = asset.get("id") or asset.get("attach_file_id")
        if not str(asset_id).isdigit():
            raise RuntimeError("Manifest attachment ID unavailable")
        api("DELETE", f"/releases/{MANIFEST_TAG}/attach_files/{asset_id}", allowed=(200, 204))
    for _ in range(12):
        if not any(a.get("name") == name for a in api("GET", path).get("assets", [])):
            break
        time.sleep(2)
    else:
        raise RuntimeError("Old manifest attachment still listed")
    try:
        upload_manifest(api, name, content)
    except RuntimeError:
        # Restore the last publicly readable index if replacement failed.
        if old is not None and not any(a.get("name") == name for a in api("GET", path).get("assets", [])):
            try:
                upload_manifest(api, name, old)
                print("Previous manifest restored", flush=True)
            except RuntimeError:
                print("Previous manifest restoration failed", flush=True)
        raise
    if not verify_manifest(name, content):
        raise RuntimeError("Anonymous manifest attachment verification failed")
    

def update_manifest(api, repo, project, tag, prerelease, root, expected):
    branch = repo.get("default_branch") or "main"
    if branch != "main":
        raise RuntimeError("Manifest repository must use main")
    if project not in ("genshin-account-switcher", "openhoyoshade", "game-launcher") or not tag.startswith(project + "-"):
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
    deliver_manifest(api, branch, project + ".json", content)
