#!/usr/bin/env python3
"""Discover a single Bruiser host over the signed-in owner's Tailnet."""
import http.client
import ipaddress
import json
import re
import subprocess
from concurrent.futures import ThreadPoolExecutor

TAILNET = ipaddress.ip_network("100.64.0.0/10")
USER = re.compile(r"[a-z_][a-z0-9_-]{0,31}\Z", re.I)

def probe(address, connection=http.client.HTTPConnection):
    client = connection(address, 18793, timeout=3)
    try:
        client.request("GET", "/v1/owner/connection",
                       headers={"Accept": "application/json"})
        response = client.getresponse()
        raw = response.read(513)
        if response.status != 200 or len(raw) > 512:
            return None
        data = json.loads(raw)
        if (not isinstance(data, dict) or set(data) != {"success", "version", "user"}
                or data["success"] is not True or type(data["version"]) is not int
                or data["version"] != 1 or not isinstance(data["user"], str)
                or not USER.fullmatch(data["user"]) or data["user"] == "root"):
            return None
        return address, data["user"]
    except (OSError, ValueError, http.client.HTTPException):
        return None
    finally:
        client.close()

def discover(status, check=probe):
    if not isinstance(status, dict) or status.get("BackendState") != "Running":
        return None
    self_node = status.get("Self")
    peers = status.get("Peer")
    if not isinstance(self_node, dict) or not isinstance(peers, dict):
        return None
    owner = self_node.get("UserID")
    if type(owner) is not int or owner <= 0:
        return None
    addresses = set()
    # A host running its own desktop app is also a valid candidate. The
    # same authenticated HTTP probe must succeed; local IP alone grants nothing.
    candidates = [(self_node, True)] + [(peer, False) for peer in peers.values()]
    for peer, local in candidates:
        if (not isinstance(peer, dict) or peer.get("UserID") != owner
                or peer.get("Tags") or (not local and peer.get("Online") is not True)):
            continue
        for raw in peer.get("TailscaleIPs") or []:
            try:
                ip = ipaddress.ip_address(raw)
            except ValueError:
                continue
            if ip.version == 4 and ip in TAILNET and str(ip) != "100.100.100.100":
                addresses.add(str(ip))
    if not addresses or len(addresses) > 32:
        return None
    with ThreadPoolExecutor(max_workers=16) as pool:
        found = [answer for answer in pool.map(check, sorted(addresses)) if answer]
    return found[0] if len(found) == 1 else None

def main():
    try:
        result = subprocess.run(["tailscale", "status", "--json"],
                                capture_output=True, text=True, timeout=4)
        if result.returncode:
            return 1
        found = discover(json.loads(result.stdout))
        if found is None:
            return 1
        print(*found, sep="\t")
        return 0
    except (OSError, ValueError, subprocess.TimeoutExpired):
        return 1

if __name__ == "__main__":
    raise SystemExit(main())
