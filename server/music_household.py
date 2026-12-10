"""Opt-in household Music access, independent of Wolf.

Called only by an authenticated, host-pinned Tailscale owner broker or
the local OS owner. Legacy Music grants and credentials stay untouched.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import stat
import sys
from urllib.parse import urlsplit

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"src"))
from owner_access import OwnerStore, PolicyError
from owner_enrollment import _read_private_config
from owner_music_ssh import read_owner_music_account
from music_device_provision import DroppedNeedleAPI, ProvisionError, ID
from music_subsonic import endpoint_for, MusicTransportError
from tailnet_owner_identity import own_tailnet_ipv4

LIMIT=4096
NOFOLLOW=getattr(os,"O_NOFOLLOW",0)


def _canonical(url):
    try:
        return endpoint_for(url,"ping").removesuffix("/subsonic/rest/ping")
    except MusicTransportError:
        raise PolicyError("Invalid Music server URL") from None


def _check_url(configured, requested, *, host_ip, local):
    a,b=map(urlsplit,(_canonical(configured),_canonical(requested)))
    if b.scheme=="https" and a==b:
        return
    allowed={"127.0.0.1","::1"}
    if host_ip:
        allowed.add(host_ip)
    if (a.scheme!=b.scheme or a.scheme!="http"
            or a.hostname not in allowed or b.hostname not in allowed
            or (a.port or 80)!=(b.port or 80) or a.path!=b.path
            or (not local and b.hostname!=host_ip)):
        raise PolicyError("Music URL does not identify the linked server")


def _record_name(identity):
    if (not isinstance(identity,tuple) or len(identity)!=2
            or not all(isinstance(v,str) and re.fullmatch(r"[A-Za-z0-9_-]{1,128}",v) for v in identity)):
        raise PolicyError("Verified household node required")
    return "music-household-"+hashlib.sha256((":".join(identity)).encode()).hexdigest()+".json"


def _read(fd,name,host_id):
    try:
        handle=os.open(name,os.O_RDONLY|NOFOLLOW,dir_fd=fd)
    except FileNotFoundError:
        return None
    try:
        info=os.fstat(handle)
        if (not stat.S_ISREG(info.st_mode) or info.st_uid!=os.geteuid()
                or stat.S_IMODE(info.st_mode)!=0o600 or info.st_nlink!=1
                or info.st_size>LIMIT):
            raise PolicyError("Unsafe household Music record")
        data=json.loads(os.read(handle,LIMIT+1))
    finally:
        os.close(handle)
    if (not isinstance(data,dict) or set(data)!={"host_id","dn_user_id","app_password_id","companion_session_id"}
            or data["host_id"]!=host_id
            or not isinstance(data["dn_user_id"],str) or not ID.fullmatch(data["dn_user_id"])
            or not isinstance(data["companion_session_id"],str) or not ID.fullmatch(data["companion_session_id"])
            or (data["app_password_id"] is not None and
                (not isinstance(data["app_password_id"],str) or not ID.fullmatch(data["app_password_id"])))):
        raise PolicyError("Invalid household Music record")
    return data


def _write(fd,name,data):
    raw=json.dumps(data,separators=(",",":")).encode()
    if len(raw)>LIMIT:
        raise PolicyError("Household Music record too large")
    tmp=".music-household-"+secrets.token_hex(12)
    handle=os.open(tmp,os.O_WRONLY|os.O_CREAT|os.O_EXCL|NOFOLLOW,0o600,dir_fd=fd)
    try:
        with os.fdopen(handle,"wb") as stream:
            stream.write(raw)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(tmp,name,src_dir_fd=fd,dst_dir_fd=fd)
        os.fsync(fd)
    finally:
        try: os.unlink(tmp,dir_fd=fd)
        except FileNotFoundError: pass


def issue(state_dir, identity, request, *, local=False,
          account_reader=read_owner_music_account, api_factory=DroppedNeedleAPI,
          host_address=own_tailnet_ipv4):
    if (not isinstance(request,dict) or set(request)!={"version","mode","music_url"}
            or type(request["version"]) is not int or request["version"]!=1
            or request["mode"] not in ("full","discover")
            or not isinstance(request["music_url"],str)):
        raise PolicyError("Invalid household Music request")
    name=_record_name(identity)
    store=OwnerStore(state_dir)
    with store.locked() as fd:
        policy=store.read(fd)
        if policy is None:
            raise PolicyError("Host owner not configured")
        account=account_reader()
        if account["owner_principal_id"]!=policy["principals"][0]["id"]:
            raise PolicyError("Music account does not match the linked owner")
        try: host_ip=host_address()
        except (OSError,ValueError): host_ip=None
        _check_url(account["base_url"],request["music_url"],host_ip=host_ip,local=local)
        old=_read(fd,name,policy["host_id"])
        if old is None and sum(n.startswith("music-household-") and n.endswith(".json") for n in os.listdir(fd))>=512:
            raise PolicyError("Household Music device limit reached")
        api=api_factory(account["base_url"])
        master,uid=api.login(account["username"],account["password"])
        if not isinstance(uid,str) or not ID.fullmatch(uid):
            raise PolicyError("Invalid Music account identity")
        if old is not None and old["dn_user_id"]!=uid:
            raise PolicyError("Linked Music account changed")
        full=request["mode"]=="full"
        app_id=old["app_password_id"] if old else None
        # Rotate only the credentials created by this household route for
        # this node. In particular, Discover recovery never revokes playback.
        if old:
            api.revoke(master,app_id=app_id if full else None,
                       session_id=old["companion_session_id"])
        new_app=new_session=None
        try:
            credentials={}
            label="Bruiser household "+name[16:32]+" "+secrets.token_hex(8)
            if full:
                credentials["app_password"],new_app=api.create_app(master,label)
                app_id=new_app
            credentials["rest_token"],new_session=api.create_companion(master,label,uid)
            _write(fd,name,{"host_id":policy["host_id"],"dn_user_id":uid,
                            "app_password_id":app_id,"companion_session_id":new_session})
            return {"success":True,"service":"music","credentials":credentials}
        except BaseException:
            try: api.revoke(master,app_id=new_app,session_id=new_session)
            except Exception: pass
            raise


def main():
    if os.getuid()==0 or os.getuid()!=os.geteuid() or os.environ.get("SSH_CONNECTION"):
        raise PolicyError("Local owner account required")
    cfg=_read_private_config()
    if cfg["enabled"] is not True or cfg["legacy_links_reviewed"] is not True:
        raise PolicyError("Owner host is not enabled")
    raw=sys.stdin.buffer.read(LIMIT+1)
    if len(raw)>LIMIT:
        raise PolicyError("Invalid household Music request")
    result=issue(cfg["state_dir"],("local",str(os.getuid())),json.loads(raw),local=True)
    print(json.dumps(result,separators=(",",":")))


if __name__=="__main__":
    try: main()
    except (OSError,ValueError,TypeError,KeyError,RuntimeError,ProvisionError):
        print('{"success":false,"status":"denied"}')
        sys.exit(1)
