#!/usr/bin/env python3
"""Owner-only, bounded library browser / explicit torrent Add transport.

Never stores credentials, uses a shell, or connects directly to qBittorrent.
One restricted SSH request per user action; the host verifies each selection.
"""
import json
from pathlib import Path
import re
import subprocess
import sys

from download_owner_transport import downloads_transport_argv, is_local_owner_target, is_tailnet_target

KEY = Path.home() / ".local/share/optiplex-now/games-client/id_ed25519"
ROOT = re.compile(r"[a-z][a-z0-9_-]{0,31}\Z")
HOST = re.compile(r"[A-Za-z0-9.:-]{1,253}\Z")
USER = re.compile(r"[a-zA-Z_][a-zA-Z0-9_-]{0,31}\Z")

def safe_text(value, limit=160):
    if (not isinstance(value,str) or not value or len(value)>limit or
        any(ord(c)<32 or ord(c)==127 for c in value)):
        raise ValueError("Invalid folder metadata")
    return value

def relative(value):
    if not isinstance(value,str) or len(value)>512:
        raise ValueError("Invalid destination folder")
    if value and (len(value.split("/"))>12 or
       any(not p or p in (".","..") or len(p)>160 or
           any(ord(c)<32 or ord(c)==127 for c in p)
           for p in value.split("/"))):
        raise ValueError("Invalid destination folder")
    return value

def present(action,data):
    if not isinstance(data,dict) or data.get("success") is not True:
        raise ValueError("Owner service denied the operation")
    if action=="vpn":
        records=data.get("downloaders")
        if (data.get("version")!=1 or not isinstance(records,list) or
                len(records)!=1 or not isinstance(records[0],dict) or
                records[0].get("service")!="qbittorrent"):
            raise ValueError("VPN status cannot be verified")
        entry=records[0]
        if (type(entry.get("gateway_bound")) is not bool or
                (entry["gateway_bound"] and
                 type(entry.get("gateway_healthy")) is not bool)):
            raise ValueError("Invalid VPN status fields")
        provider=entry.get("vpn_provider")
        if provider not in ("airvpn","other",None):
            raise ValueError("Invalid VPN provider")
        status=("HEALTHY" if entry["gateway_bound"] and
                entry["gateway_healthy"] else "UNVERIFIED")
        return f"VPN\t{status}\t{provider or 'other'}"
    if action=="manage":
        if (data.get("status")!="submitted" or
                data.get("operation") not in ("pause","resume","reannounce","recheck","remove","remove_delete")):
            raise ValueError("Torrent operation was not accepted")
        return "MANAGED"
    if action=="files":
        hash_value=data.get("torrent_hash")
        entries=data.get("files")
        truncated=data.get("truncated")
        if (data.get("service")!="qbittorrent" or
                not isinstance(hash_value,str) or
                not re.fullmatch(r"[0-9a-fA-F]{40}(?:[0-9a-fA-F]{24})?",hash_value) or
                not isinstance(entries,list) or len(entries)>240 or
                type(truncated) is not bool):
            raise ValueError("Invalid file listing")
        lines=[f"FILES\t{hash_value.lower()}\t{int(truncated)}\t{len(entries)}"]
        for entry in entries:
            if not isinstance(entry,dict):
                raise ValueError("Invalid torrent file")
            name=entry.get("name")
            size=entry.get("size")
            progress=entry.get("progress_percent")
            priority=entry.get("priority")
            if (not isinstance(name,str) or not 1<=len(name)<=220 or
                    name.startswith("/") or "\\" in name or
                    any(p in ("",".","..") for p in name.split("/")) or
                    any(ord(c)<32 or ord(c)==127 for c in name) or
                    type(size) is not int or not 0<=size<=2**63-1 or
                    type(progress) not in (int,float) or not 0<=progress<=100 or
                    type(priority) is not int or not 0<=priority<=7):
                raise ValueError("Invalid torrent file fields")
            lines.append(f"FILE\t{size}\t{progress:.1f}\t{priority}\t{name}")
        result="\n".join(lines)
        if len(result.encode("utf-8"))>32768:
            raise ValueError("File listing too long")
        return result
    if action=="mkdir":
        if data.get("status")!="created":
            raise ValueError("Host did not create the selected folder")
        return "CREATED"
    if action in ("add","addpath"):
        if data.get("status")!="submitted":
            raise ValueError("Downloader did not accept the torrent")
        return "SUBMITTED"
    if data.get("service")!="qbittorrent":
        raise ValueError("Not an approved downloader response")
    if action=="roots":
        entries=data.get("roots")
        if not isinstance(entries,list) or len(entries)>12:
            raise ValueError("Unusable destination roots")
        lines=["ROOTS"]
        for item in entries:
            if (not isinstance(item,dict) or
                    not isinstance(item.get("id"),str) or
                    not ROOT.fullmatch(item["id"])):
                raise ValueError("Invalid destination root")
            label=safe_text(item.get("label"))
            lines.append(f"ROOT\t{item['id']}\t{label}")
        return "\n".join(lines)
    if action=="browse":
        root=data.get("root")
        if not isinstance(root,str) or not ROOT.fullmatch(root):
            raise ValueError("Invalid destination root")
        path=relative(data.get("relative"))
        folders=data.get("folders")
        if not isinstance(folders,list) or len(folders)>100:
            raise ValueError("Invalid destination folder listing")
        return "\n".join([f"FOLDERS\t{root}\t{path}"]+
                         [f"FOLDER\t{safe_text(name)}" for name in folders])
    raise ValueError("Unsupported operation")

def fetch(host,user,action,root=None,path=None,magnet=None,*,runner=subprocess.run):
    if (not isinstance(host,str) or not HOST.fullmatch(host) or
        host.startswith("-") or not isinstance(user,str) or
        not USER.fullmatch(user) or (not KEY.is_file() and not is_local_owner_target(host,user) and not is_tailnet_target(host))):
        raise ValueError("Not an enrolled NOW owner device")
    request={"version":1,"action":{
        "roots":"downloads_roots","browse":"downloads_browse",
        "add":"downloads_add","addpath":"downloads_add_path",
        "mkdir":"downloads_mkdir","manage":"downloads_manage",
        "files":"downloads_files","vpn":"downloads_status"}.get(action)}
    if request["action"] is None:
        raise ValueError("Invalid download action")
    if action=="manage":
        if (root not in ("pause","resume","reannounce","recheck","remove","remove_delete") or
                not isinstance(path,str) or
                not re.fullmatch(r"[0-9a-fA-F]{40}(?:[0-9a-fA-F]{24})?",path)):
            raise ValueError("Invalid torrent operation")
        request.update(operation=root,torrent_hash=path.lower())
    elif action=="files":
        if not isinstance(root,str) or not re.fullmatch(
                r"[0-9a-fA-F]{40}(?:[0-9a-fA-F]{24})?",root):
            raise ValueError("Invalid torrent hash")
        request["torrent_hash"]=root.lower()
    elif action=="addpath":
        from posixpath import normpath
        host_path=root
        if (not isinstance(host_path,str) or not 2<=len(host_path)<=1024
                or not host_path.startswith("/") or host_path.startswith("//")
                or normpath(host_path)!=host_path
                or any(ord(ch)<32 or ord(ch)==127 for ch in host_path)
                or any(part in (".","..") for part in host_path.split("/")[1:])):
            raise ValueError("Invalid OptiPlex folder")
        if (not isinstance(path,str) or not 10<=len(path)<=1024
                or not path.startswith("magnet:?xt=urn:bt")
                or any(ord(ch)<33 or ord(ch)>126 for ch in path)):
            raise ValueError("Invalid magnet URI")
        request.update(path=host_path,magnet=path)
    elif action not in ("roots","vpn"):
        if not isinstance(root,str) or not ROOT.fullmatch(root):
            raise ValueError("Invalid library root")
        request.update(root=root,relative=relative(path))
        if action=="mkdir":
            if (not isinstance(magnet,str) or not 1<=len(magnet)<=160 or
                    magnet in (".","..") or "/" in magnet or "\\" in magnet or
                    any(ord(c)<32 or ord(c)==127 for c in magnet)):
                raise ValueError("Invalid folder name")
            request["name"]=magnet
        if action=="add":
            if (not isinstance(magnet,str) or not 10<=len(magnet)<=1024 or
                not magnet.startswith("magnet:?xt=urn:bt") or
                any(ord(c)<33 or ord(c)>126 for c in magnet)):
                raise ValueError("Invalid magnet")
            request["magnet"]=magnet
    payload=(json.dumps(request,ensure_ascii=False,separators=(",",":"))+"\n").encode()
    if len(payload)>2047:
        raise ValueError("Request too large")
    argv=downloads_transport_argv(host,user,KEY)
    output=runner(argv,input=payload,stdout=subprocess.PIPE,
                  stderr=subprocess.DEVNULL,timeout=25,check=False)
    if (output.returncode or not isinstance(output.stdout,bytes) or
            len(output.stdout)>32768):
        raise ValueError("Approved host operation failed")
    try:
        return present(action,json.loads(output.stdout))
    except (ValueError,UnicodeDecodeError) as exc:
        raise ValueError("Unusable host response") from exc

if __name__=="__main__":
    try:
        args=sys.argv[1:]
        if len(args)<3 or args[2] not in ("roots","browse","add","addpath","mkdir","manage","files","vpn") or (
            (args[2] in ("roots","vpn") and len(args)!=3) or
            (args[2]=="browse" and len(args)!=5) or
            (args[2]=="add" and len(args)!=6) or
            (args[2]=="addpath" and len(args)!=5) or
            (args[2]=="mkdir" and len(args)!=6) or
            (args[2]=="manage" and len(args)!=5) or
            (args[2]=="files" and len(args)!=4)):
            raise ValueError("Expected owner host, action and checked selection")
        print(fetch(args[0],args[1],args[2],
                    *(args[3:]+[None]*(3-len(args[3:])))))
    except (ValueError,OSError,subprocess.SubprocessError):
        print("Owner download request unavailable.",file=sys.stderr)
        sys.exit(1)
