import hashlib
import os
import re
import time
from pathlib import Path
from urllib.parse import quote, urlsplit

import requests

TOKEN = os.environ.get("GITCODE_TOKEN", "")
OWNER = "shmilyfuu"
REPO = "software-releases"
API = f"https://api.gitcode.com/api/v5/repos/{OWNER}/{REPO}"
TAG = "genshin-account-switcher-v1.2.1"
SOURCE = "https://github.com/shmilyfuu/GenshinAccountSwitcher/releases/download/v1.2.1/"
NAMES = ("GenshinAccountSwitcher-Windows-x64.zip", "GenshinAccountSwitcher-Windows-x64.zip.sha256",
         "fps-worker.zip", "fps-worker.zip.sha256")
EXPECTED = {
    NAMES[0]: "293c22a612fa38dcdad1dc231959263d36dd953052b09c298ce2d4ebf912c7c1",
    NAMES[1]: "9e5b8b9b062601301a62f173a24902bf7e8e277f750cec83b1d3b1f6df684564",
    NAMES[2]: "3d0ca01c00e801d0a7688bccfe7535f9b2b1fdf42fa8b60f96474fc1ff517429",
    NAMES[3]: "083266c57791d4f355acbc430040ebf8830753e4a953dbddc0156cf696190e43",
}

def api(method, path="", *, params=None, data=None, allowed=(200,)):
    try:
        r = requests.request(method, API+path, params={"access_token":TOKEN, **(params or {})},
                             json=data, timeout=(20,90), allow_redirects=False)
    except requests.RequestException:
        raise RuntimeError(f"GitCode {method} {path}: network error") from None
    if r.status_code not in allowed:
        raise RuntimeError(f"GitCode {method} {path}: HTTP {r.status_code}")
    if r.status_code==404:
        return None
    return r.json()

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
    OWNER=owner
    API=f"https://api.gitcode.com/api/v5/repos/{OWNER}/{REPO}"
    print(f"Authenticated account; checking {OWNER}/{REPO}",flush=True)
    repo=api("GET")
    print(f"GitCode repository verified: {OWNER}/{REPO}",flush=True)
    if repo.get("private") is True or repo.get("visibility")=="private":
        raise RuntimeError("Target repository must be public")
    root=Path("gitcode-test-files")
    root.mkdir(exist_ok=True)
    for n in NAMES:
        download(SOURCE+n,root/n)
        if sha(root/n)!=EXPECTED[n]:
            raise RuntimeError(f"GitHub digest mismatch: {n}")
        print(f"Verified source: {n}",flush=True)
    for n in (NAMES[0],NAMES[2]):
        expected=(root/(n+".sha256")).read_text(encoding="utf-8-sig").split()[0].lower()
        if expected!=sha(root/n):
            raise RuntimeError(f"Source checksum sidecar mismatch: {n}")
    release=api("GET",f"/releases/tags/{TAG}",allowed=(200,404))
    if not isinstance(release,dict) or not release.get("tag_name"):
        release=api("POST","/releases",data={"tag_name":TAG,"name":"原神账号管理器 v1.2.1",
                     "body":"Windows x64 正式发行包及 SHA-256 校验文件。源码与原始发行版：https://github.com/shmilyfuu/GenshinAccountSwitcher/releases/tag/v1.2.1",
                     "target_commitish":repo.get("default_branch") or "main","release_status":"latest"},allowed=(200,201))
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
        try:
            with (root/n).open("rb") as f:
                response=requests.put(url,headers=upload["headers"],data=f,timeout=(30,300),allow_redirects=False)
        except requests.RequestException:
            raise RuntimeError(f"Upload network error: {n}") from None
        if response.status_code not in (200,201,204):
            raise RuntimeError(f"Upload {n}: HTTP {response.status_code}")
        print(f"Uploaded {n}: HTTP {response.status_code}",flush=True)
    for i in range(12):
        release=api("GET",f"/releases/tags/{TAG}")
        assets={a.get("name"):a for a in release.get("assets",[])}
        if all(n in assets for n in NAMES):
            break
        time.sleep(5)
    else:
        raise RuntimeError("Uploaded assets not listed by GitCode")
    try:
        r=requests.get(API+f"/releases/tags/{TAG}",timeout=(20,90))
        anonymous_ok=r.status_code==200 and r.json().get("tag_name")==TAG
    except (requests.RequestException,ValueError):
        anonymous_ok=False
    print(f"Anonymous release metadata: {'OK' if anonymous_ok else 'unavailable'}",flush=True)
    for n in NAMES:
        routes=[f"https://gitcode.com/{OWNER}/{REPO}/releases/download/{TAG}/{quote(n)}",
                API+f"/releases/{TAG}/attach_files/{quote(n)}/download"]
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
    if not anonymous_ok:
        raise RuntimeError("Files verified, but anonymous version query unavailable")
    print("GitCode release test passed: all four files and anonymous metadata verified.",flush=True)

if __name__=="__main__":
    try:
        main()
    except Exception as e:
        # Never print exceptions carrying request URLs or signed upload parameters.
        print(str(e) if isinstance(e,RuntimeError) else f"Unexpected {type(e).__name__}",flush=True)
        raise SystemExit(1) from None
