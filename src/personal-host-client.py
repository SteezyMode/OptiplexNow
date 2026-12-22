#!/usr/bin/env python3
"""Read and control an owner's Bruiser host, authenticated by Tailscale."""
import http.client
import ipaddress
import json
import sys

def request(host, action, gpu_power=False, *, watts=None, connection=http.client.HTTPConnection):
    ip = ipaddress.ip_address(host)
    if ip.version != 4 or ip not in ipaddress.ip_network("100.64.0.0/10") or str(ip) == "100.100.100.100":
        raise ValueError("Tailscale host required")
    if action not in ("metrics", "specs", "suspend", "reboot", "poweroff", "gpu_status", "gpu_set"):
        raise ValueError("Unknown host action")
    payload = {"action": action}
    if action == "metrics":
        payload["gpu_power"] = gpu_power
    if action == "gpu_set":
        if type(watts) is not int or not 1 <= watts <= 1000:
            raise ValueError("Invalid GPU power limit")
        payload["watts"] = watts
    elif watts is not None:
        raise ValueError("Unexpected GPU power limit")
    client = connection(host, 18793, timeout=12)
    try:
        client.request("POST", "/v1/owner/host-control",
                       body=json.dumps(payload), headers={"Content-Type": "application/json"})
        response = client.getresponse()
        body = response.read(32769)
        if response.status != 200 or len(body) > 32768:
            raise ValueError("Host unavailable")
        data = json.loads(body)
        if (not isinstance(data, dict) or data.get("success") is not True
                or not isinstance(data.get("output"), str)
                or len(data["output"]) > 8192):
            raise ValueError("Invalid host output")
        return data["output"]
    finally:
        client.close()

def main():
    try:
        if len(sys.argv) not in (3, 4):
            return 1
        print(request(sys.argv[1], sys.argv[2],
                      len(sys.argv) == 4 and sys.argv[3] == "1"), end="")
        return 0
    except (OSError, ValueError, http.client.HTTPException):
        return 1

if __name__ == "__main__":
    raise SystemExit(main())

