#!/usr/bin/env python3
"""Discover exactly one authenticated owner relay and send one wake request."""
import argparse
import http.client
import ipaddress
import json
from pathlib import Path
import runpy
import subprocess

PORT = 18794
ROUTE = "/v1/owner/wake"
TAILNET = ipaddress.ip_network("100.64.0.0/10")


def valid_target(value):
    try:
        ip = ipaddress.ip_address(value)
        return ip in TAILNET and str(ip) != "100.100.100.100"
    except (TypeError, ValueError):
        return False


def request(address, method, payload=None, *, connection=http.client.HTTPConnection):
    client = connection(address, PORT, timeout=3 if method == "GET" else 10)
    try:
        headers = {"Accept": "application/json"}
        body = None
        if payload is not None:
            headers["Content-Type"] = "application/json"
            body = json.dumps(payload)
        client.request(method, ROUTE, body, headers)
        reply = client.getresponse()
        raw = reply.read(513)
        if reply.status != 200 or len(raw) > 512:
            return None
        return json.loads(raw)
    except (OSError, ValueError, http.client.HTTPException):
        return None
    finally:
        client.close()


def wake(status, target="", *, call=request):
    if target and not valid_target(target):
        return False
    discover = runpy.run_path(str(Path(__file__).with_name("find-personal-server.py")))["discover"]

    def probe(address):
        reply = call(address, "GET")
        if (not isinstance(reply, dict) or set(reply) != {"success", "version", "target"}
                or reply["success"] is not True or type(reply["version"]) is not int
                or reply["version"] != 1 or not valid_target(reply["target"])
                or (target and reply["target"] != target)):
            return None
        return address, reply["target"]

    found = discover(status, probe)
    if found is None:
        return False
    address, target = found
    return call(address, "POST", {"target": target}) == {"success": True, "status": "sent"}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("target", nargs="?", default="")
    args = parser.parse_args()
    try:
        result = subprocess.run(["tailscale", "status", "--json"],
                                capture_output=True, text=True, timeout=4, check=False)
        if result.returncode == 0 and wake(json.loads(result.stdout), args.target):
            print("WAKE SENT. WAITING FOR SERVER")
            return 0
    except (OSError, ValueError, subprocess.TimeoutExpired):
        pass
    print("WAKE UNCONFIRMED. CHECK THE TAILSCALE WAKE RELAY")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
