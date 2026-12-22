"""Shared fixed SSH argument vector for owner-approved Downloads clients.

Only argv construction belongs here. Each caller must validate host/user/key,
the requested action and the bounded request/response independently.
Preserve the existing forced-command transport: no shell, no admin key,
no host-provided command, no relaxed host-key policy.
"""


def restricted_ssh_argv(host, user, key):
    """Return the exact v1.22.1 Downloads SSH argv (no subprocess execution).

    This is NOT an authorization or host validation function. All call sites
    must reject unapproved targets and missing device credentials first.
    """
    return [
        "ssh", "-F", "/dev/null", "-T", "-i", str(key),
        "-o", "IdentitiesOnly=yes", "-o", "BatchMode=yes",
        "-o", "StrictHostKeyChecking=yes", "-o", "ConnectTimeout=6",
        f"{user}@{host}",
    ]

import json
import http.client
import ipaddress
import sys
import os
from pathlib import Path
import pwd
import socket
import stat
import subprocess

LOCAL_HELPER = "/usr/lib/optiplex-now/owner-bridge/server/owner_downloads_local.py"


def is_local_owner_target(host, user):
    """True only for the same logged-in owner and an assigned host IPv4."""
    if not isinstance(host, str) or not isinstance(user, str):
        return False
    try:
        if os.getuid() == 0 or pwd.getpwuid(os.getuid()).pw_name != user:
            return False
        config = Path.home() / ".config/optiplex-now/owner-games-host.json"
        helper = Path(LOCAL_HELPER)
        if (config.is_symlink() or not config.is_file()
                or not helper.is_file() or helper.is_symlink()):
            return False
        info = config.stat()
        if (info.st_uid != os.getuid() or stat.S_IMODE(info.st_mode) != 0o600):
            return False
        interfaces = subprocess.run(
            ["ip", "-j", "-4", "addr", "show"], capture_output=True,
            text=True, timeout=3, check=True)
        ips = {"127.0.0.1"}
        for dev in json.loads(interfaces.stdout):
            for entry in dev.get("addr_info", []):
                if entry.get("family") == "inet":
                    ips.add(entry.get("local"))
        targets = {row[4][0] for row in socket.getaddrinfo(
            host, None, socket.AF_INET, socket.SOCK_STREAM)}
        return bool(targets) and targets.issubset(ips)
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError):
        return False


def downloads_transport_argv(host, user, key):
    if is_local_owner_target(host, user):
        return ["/usr/bin/python3", LOCAL_HELPER]
    if is_tailnet_target(host):
        return ["/usr/bin/python3", str(Path(__file__).resolve()), host]
    return restricted_ssh_argv(host, user, key)

def is_tailnet_target(host):
    try:
        ip = ipaddress.ip_address(host)
        return (ip.version == 4 and ip in ipaddress.ip_network("100.64.0.0/10")
                and str(ip) != "100.100.100.100")
    except (ValueError, TypeError):
        return False


def tailnet_request(host, payload, emit, *, connection=http.client.HTTPConnection):
    """Transport only. Each request is authorized by the host's Tailscale WhoIs."""
    if not is_tailnet_target(host) or not isinstance(payload, bytes) or len(payload) > 2048:
        raise ValueError("Invalid Tailnet Downloads request")
    request = json.loads(payload)
    if (not isinstance(request, dict) or not isinstance(request.get("action"), str)
            or not request["action"].startswith("downloads_")):
        raise ValueError("Not a Downloads request")
    client = connection(host, 18793, timeout=65)
    try:
        client.request("POST", "/v1/owner/downloads", body=payload,
                       headers={"Content-Type": "application/json"})
        response = client.getresponse()
        if response.status != 200:
            raise ValueError("Tailnet owner Downloads unavailable")
        if request.get("stream") is True:
            for _ in range(128):
                line = response.readline(262145)
                if not line:
                    return
                if len(line) > 262144 or not line.endswith(b"\n"):
                    raise ValueError("Invalid Downloads stream")
                emit(line)
            if response.read(1):
                raise ValueError("Downloads stream exceeds limit")
        else:
            body = response.read(262145)
            if not body or len(body) > 262144:
                raise ValueError("Invalid Downloads response")
            emit(body + b"\n")
    finally:
        client.close()


if __name__ == "__main__":
    try:
        if len(sys.argv) != 2:
            raise ValueError("Expected one Tailnet host")
        def emit(data):
            sys.stdout.buffer.write(data)
            sys.stdout.buffer.flush()
        tailnet_request(sys.argv[1], sys.stdin.buffer.read(2049), emit)
    except (OSError, ValueError, TypeError, http.client.HTTPException):
        sys.exit(1)
