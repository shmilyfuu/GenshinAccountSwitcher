import hashlib
import os
import re
import subprocess
import time
from pathlib import Path
from urllib.parse import quote, urlsplit

import requests
from gitcode_manifest import update_manifest

TOKEN = os.environ.get("GITCODE_TOKEN", "")
OWNER = "shmilyfuu"
REPO = "software-releases"
API = f"https://api.gitcode.com/api/v5/repos/{OWNER}/{REPO}"
VERSION = os.environ.get("VERSION","")
if not re.fullmatch(r"v\d+\.\d+\.\d+(?:-test\.\d+)?",VERSION):
    raise SystemExit("Invalid VERSION")
TAG = "genshin-account-switcher-"+VERSION
NAMES = ("GenshinAccountSwitcher-Windows-x64.zip","GenshinAccountSwitcher-Windows-x64.zip.sha256",
         "fps-worker.zip","fps-worker.zip.sha256")
EXPECTED = {}

def api(method, path="", *, params=None, data=None, allowed=(200,)):
    try:
        r = requests.request(method, API+path, params={"access_token":TOKEN, **(params or {})},
                             json=data, timeout=(20,90), allow_redirects=False)
    except requests.RequestException:
        raise RuntimeError(f"GitCode {method} {path}: network error") from None
    if r.status_code not in allowed:
        raise RuntimeError(f"GitCode {method} {path}: HTTP {r.status_code}")
    if method == "DELETE" or r.status_code in (204, 404):
        return None
    try:
        return r.json()
    except ValueError:
        raise RuntimeError(f"GitCode {method} {path}: HTTP {r.status_code}, invalid JSON response") from None

def sha(p):
    with p.open("rb") as f:
        return hashlib.file_digest(f,"sha256").hexdigest()

def download(url,path):
    try:
        with requests.get(url,stream=True,timeout=(25,120)) as r:
            if r.status_code != 200:
                raise RuntimeError(f"Anonymous GET HTTP {r.status_code}")
            with path.open("wb") as f:
                for chunk in r.iter_content(1024*1024):
                    f.write(chunk)
    except requests.RequestException:
        raise RuntimeError("Anonymous download network error") from None

def main():
    if not TOKEN:
        raise RuntimeError("GITCODE_TOKEN is missing")
    global OWNER, API
    try:
        r=requests.get("https://api.gitcode.com/api/v5/user",params={"access_token":TOKEN},timeout=(20,90),allow_redirects=False)
    except requests.RequestException:
        raise RuntimeError("GitCode token validation network error") from None
    if r.status_code!=200:
        raise RuntimeError(f"GitCode token validation HTTP {r.status_code}")
    owner=r.json().get("login")
    if not isinstance(owner,str) or not re.fullmatch(r"[A-Za-z0-9_.-]+",owner):
        raise RuntimeError("GitCode account path unavailable")
    if owner!="Ethanshmily":
        raise RuntimeError("Unexpected GitCode account")
    OWNER=owner
    API=f"https://api.gitcode.com/api/v5/repos/{OWNER}/{REPO}"
    print(f"Authenticated account; checking {OWNER}/{REPO}",flush=True)
    repo=api("GET")
    print(f"GitCode repository verified: {OWNER}/{REPO}",flush=True)
    if repo.get("private") is True or repo.get("visibility")=="private":
        raise RuntimeError("Target repository must be public")
    root=Path("release")
    for n in NAMES:
        EXPECTED[n]=sha(root/n)
        print(f"Verified local payload: {n}",flush=True)
    for n in (NAMES[0],NAMES[2]):
        expected=(root/(n+".sha256")).read_text(encoding="utf-8-sig").split()[0].lower()
        if expected!=sha(root/n):
            raise RuntimeError(f"Source checksum sidecar mismatch: {n}")
    release=api("GET",f"/releases/tags/{TAG}",allowed=(200,404))
    if not isinstance(release,dict) or not release.get("tag_name"):
        release=api("POST","/releases",data={"tag_name":TAG,"name":f"原神账号管理器 {VERSION}",
                     "body":f"Windows x64 发行包及 SHA-256 校验文件。源码与原始发行版：https://github.com/shmilyfuu/GenshinAccountSwitcher/releases/tag/{VERSION}",
                     "target_commitish":repo.get("default_branch") or "main","release_status":"pre" if "-test." in VERSION else "latest"},allowed=(200,201))
    print(f"Release ready: {TAG}",flush=True)
    existing={a.get("name") for a in release.get("assets",[])}
    for n in NAMES:
        if n in existing:
            print(f"Existing attachment: {n}",flush=True)
            continue
        upload=api("GET",f"/releases/{TAG}/upload_url",params={"file_name":n})
        url=upload["url"]
        if urlsplit(url).scheme!="https":
            raise RuntimeError("Insecure upload URL")
        print(f"Uploading {n} ({(root/n).stat().st_size} bytes)",flush=True)
        args=["curl","--silent","--output",os.devnull,"--write-out","%{http_code}",
              "--connect-timeout","20","--max-time","180","--upload-file",str(root/n)]
        for key,value in upload["headers"].items():
            args.extend(["--header",f"{key}: {value}"])
        args.extend(["--url",url])
        try:
            response=subprocess.run(args,capture_output=True,text=True,timeout=190)
        except subprocess.TimeoutExpired:
            raise RuntimeError(f"Upload deadline exceeded: {n}") from None
        if response.returncode:
            raise RuntimeError(f"Upload network error: {n}, curl exit {response.returncode}")
        code=response.stdout.strip()
        if code not in ("200","201","204"):
            raise RuntimeError(f"Upload {n}: HTTP {code}")
        print(f"Uploaded {n}: HTTP {code}",flush=True)
    for i in range(12):
        release=api("GET",f"/releases/tags/{TAG}")
        assets={a.get("name"):a for a in release.get("assets",[])}
        if all(n in assets for n in NAMES):
            break
        time.sleep(5)
    else:
        raise RuntimeError("Uploaded assets not listed by GitCode")
    for n in NAMES:
        routes=[f"https://gitcode.com/{OWNER}/{REPO}/releases/download/{TAG}/{quote(n)}"]
        verified=False
        for index,url in enumerate(routes,1):
            try:
                download(url,root/("verify-"+n))
                if sha(root/("verify-"+n))!=EXPECTED[n]:
                    raise RuntimeError("digest mismatch")
                print(f"Anonymous download verified (route {index}): {n}",flush=True)
                verified=True
                break
            except RuntimeError as e:
                print(f"Route {index} {n}: {e}",flush=True)
        if not verified:
            raise RuntimeError(f"No verified anonymous download route: {n}")
    update_manifest(api,repo,"genshin-account-switcher",TAG,"-test." in VERSION,root,EXPECTED)
    print(f"GitCode release and manifest attachment verified: {TAG}",flush=True)

if __name__=="__main__":
    try:
        main()
    except Exception as e:
        # Never print exceptions carrying request URLs or signed upload parameters.
        print(str(e) if isinstance(e,RuntimeError) else f"Unexpected {type(e).__name__}",flush=True)
        raise SystemExit(1) from None
