import hashlib
import json
import os
import re
import subprocess
import tempfile
from pathlib import Path
import urllib.parse
import urllib.request
import urllib.error

TOKEN=os.environ["GITEE_TOKEN"]
TAG=os.environ["VERSION"]
if not re.fullmatch(r"v\d+\.\d+\.\d+(?:-test\.\d+)?",TAG):
    raise SystemExit("Invalid release tag")
API="https://gitee.com/api/v5/repos/shmilyfuu/GenshinAccountSwitcher"
NAMES=("GenshinAccountSwitcher-Windows-x64.zip","GenshinAccountSwitcher-Windows-x64.zip.sha256",
       "fps-worker.zip","fps-worker.zip.sha256")

def api(method,path,payload=None,allowed=(200,)):
    url=API+path
    headers={"Accept":"application/json"}
    if payload is None:
        url+=("&" if "?" in url else "?")+urllib.parse.urlencode({"access_token":TOKEN})
        body=None
    else:
        body=json.dumps({**payload,"access_token":TOKEN}).encode()
        headers["Content-Type"]="application/json"
    req=urllib.request.Request(url,data=body,headers=headers,method=method)
    try:
        with urllib.request.urlopen(req,timeout=60) as r:
            if r.status not in allowed:raise RuntimeError(f"API HTTP {r.status}")
            raw=r.read()
            return json.loads(raw) if raw else None
    except urllib.error.HTTPError as e:
        if e.code in allowed:return None
        raise RuntimeError(f"Gitee API HTTP {e.code}") from None

def sha(path):
    with path.open("rb") as f:return hashlib.file_digest(f,"sha256").hexdigest()

# Publish the exact release commit as a tag without rewriting Gitee's main branch.
with tempfile.TemporaryDirectory() as tmp:
    helper=Path(tmp)/"askpass"
    helper.write_text('#!/bin/sh\ncase "$1" in *Username*) echo oauth2;; *) printf "%s\\n" "$GITEE_TOKEN";; esac\n')
    helper.chmod(0o700)
    subprocess.run(["git","push","https://gitee.com/shmilyfuu/GenshinAccountSwitcher.git",
                    f"{os.environ['GITHUB_SHA']}:refs/tags/{TAG}"],check=True,
                   env={**os.environ,"GIT_ASKPASS":str(helper),"GIT_TERMINAL_PROMPT":"0"})
    release=api("GET",f"/releases/tags/{TAG}",allowed=(200,404))
    if not isinstance(release,dict) or not release.get("id"):
        release=api("POST","/releases",{"tag_name":TAG,"target_commitish":TAG,
            "name":f"原神账号管理 {TAG}","body":"Windows x64 发行包。更新保留本地数据和用户资源。",
            "prerelease":"-test." in TAG},allowed=(200,201))
    endpoint=f"/releases/{release['id']}/attach_files"
    existing={a["name"]:a for a in (api("GET",endpoint) or [])}
    for name in NAMES:
        path=Path("release")/name
        if name not in existing:
            proc=subprocess.run(["curl","--silent","--show-error","--fail","--connect-timeout","30",
                "--max-time","7200","--speed-limit","1024","--speed-time","180","--request","POST",API+endpoint,"--form-string",f"access_token={TOKEN}",
                "--form",f"file=@{path}","--output",str(Path(tmp)/"upload.json")],capture_output=True)
            if proc.returncode:raise RuntimeError(f"Gitee upload failed: {name} (curl {proc.returncode})")
            print(f"Uploaded {name}",flush=True)
    files={a["name"]:a for a in (api("GET",endpoint) or [])}
    for name in NAMES:
        url=files[name].get("browser_download_url") or files[name].get("browserDownloadUrl")
        if not url or not url.startswith("https://"):raise RuntimeError(f"Missing download URL: {name}")
        test=Path(tmp)/name
        proc=subprocess.run(["curl","--silent","--show-error","--fail","--location","--connect-timeout","30",
                             "--max-time","7200","--speed-limit","1024","--speed-time","180","--output",str(test),url],capture_output=True)
        if proc.returncode or sha(test)!=sha(Path("release")/name):
            raise RuntimeError(f"Public Gitee attachment verification failed: {name}")
    print(f"Verified Gitee release {TAG}",flush=True)
