import json
import os
import time
import requests

TOKEN=os.environ["GITCODE_TOKEN"]
API="https://api.gitcode.com/api/v5/repos/Ethanshmily/software-releases"
TAG="manifest-delivery-test"
NAME="manifest-test.json"
URL=f"https://gitcode.com/Ethanshmily/software-releases/releases/download/{TAG}/{NAME}"

def api(method,path="",params=None,data=None,allowed=(200,)):
    try:
        r=requests.request(method,API+path,params={"access_token":TOKEN,**(params or {})},json=data,timeout=(20,60),allow_redirects=False)
    except requests.RequestException:
        raise RuntimeError(f"{method} {path}: network failure") from None
    if r.status_code not in allowed:
        raise RuntimeError(f"{method} {path}: HTTP {r.status_code}")
    if r.status_code in (204,404) or not r.content:
        return None
    return r.json()

def release():
    return api("GET",f"/releases/tags/{TAG}",allowed=(200,404))

def upload(value):
    body=(json.dumps(value,sort_keys=True)+"\n").encode()
    info=api("GET",f"/releases/{TAG}/upload_url",params={"file_name":NAME})
    if not info["url"].startswith("https://"):
        raise RuntimeError("Insecure upload URL")
    try:
        r=requests.put(info["url"],headers=info["headers"],data=body,timeout=(20,60),allow_redirects=False)
    except requests.RequestException:
        raise RuntimeError("Upload network failure") from None
    print(f"Upload revision {value['revision']}: HTTP {r.status_code}",flush=True)
    if r.status_code not in (200,201,204):
        raise RuntimeError("Upload failed")
    return body

def assets():
    return [a for a in release().get("assets",[]) if a.get("name")==NAME]

def wait_assets():
    for _ in range(12):
        found=assets()
        if found:
            return found
        time.sleep(2)
    raise RuntimeError("Attachment absent")

def verify(expected,attempts=12):
    start=time.monotonic()
    for _ in range(attempts):
        try:
            r=requests.get(URL,timeout=(15,30))
        except requests.RequestException:
            print("Anonymous GET network failure",flush=True)
            time.sleep(5)
            continue
        elapsed=round(time.monotonic()-start,1)
        print(f"Anonymous GET: HTTP {r.status_code}; elapsed={elapsed}s; ETag={r.headers.get('ETag','')}; Age={r.headers.get('Age','')}; cache={r.headers.get('nginx-hit','')}; matches={r.content==expected}",flush=True)
        if r.status_code==200 and r.content==expected:
            return True
        if r.status_code==429:
            break
        time.sleep(5)
    return False

def main():
    repo=api("GET")
    if repo.get("private") or repo.get("visibility")=="private":
        raise RuntimeError("Repository not public")
    if release() is not None:
        raise RuntimeError("Test tag already exists; preserve evidence, use a new test tag")
    api("POST","/releases",data={"tag_name":TAG,"name":"版本清单附件验证","body":"独立的 JSON 附件传输测试，不包含软件发行包。","target_commitish":repo.get("default_branch") or "main","release_status":"pre"},allowed=(200,201))
    initial=upload({"revision":1,"version":"v1.2.5"})
    first=wait_assets()
    if not verify(initial):
        raise RuntimeError("Initial anonymous download failed")
    print("Initial attachment verified",flush=True)
    # Test same-name upload first, with no deletion.
    try:
        updated=upload({"revision":2,"version":"v1.2.6"})
        second=wait_assets()
        print(f"Same-name upload attachment count={len(second)}",flush=True)
        if len(second)==1 and verify(updated,6):
            print("PASS: same-name upload updates fixed URL",flush=True)
            return
    except RuntimeError as e:
        print(f"Same-name upload: {e}",flush=True)
    # Only delete attachments belonging to this dedicated test tag.
    for a in assets():
        id=a.get("id") or a.get("attach_file_id")
        if not isinstance(id,(int,str)) or not str(id).isdigit():
            raise RuntimeError("Attachment ID unavailable; metadata fields: "+",".join(sorted(a.keys())))
        api("DELETE",f"/releases/{TAG}/attach_files/{id}",allowed=(200,204))
        print("Deleted test attachment",flush=True)
    for _ in range(12):
        if not assets():
            break
        time.sleep(2)
    else:
        raise RuntimeError("Deleted attachment still listed")
    updated=upload({"revision":3,"version":"v1.2.6"})
    found=wait_assets()
    if len(found)!=1 or not verify(updated):
        raise RuntimeError("Fixed URL replacement verification failed")
    print("PASS: delete and reupload updates fixed URL",flush=True)

if __name__=="__main__":
    try:
        main()
    except Exception as e:
        print(str(e) if isinstance(e,RuntimeError) else f"Unexpected {type(e).__name__}",flush=True)
        raise SystemExit(1) from None
