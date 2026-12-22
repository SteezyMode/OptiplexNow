#!/usr/bin/env python3
"""A single, explicitly configured Wake-on-LAN target, owner Tailnet only."""
import argparse
from http.server import BaseHTTPRequestHandler, HTTPServer
import ipaddress
import json
import re
import subprocess
import time

from tailnet_owner_identity import own_tailnet_ipv4, pinned_owner_id, tailnet_ipv4, verify_owner_peer

PORT = 18794
ROUTE = "/v1/owner/wake"


def make_handler(owner, target, mac, broadcast, *, verify=verify_owner_peer,
                 runner=subprocess.run, clock=time.monotonic):
    if tailnet_ipv4(target) != target:
        raise ValueError("Invalid configured Wake target")
    if not re.fullmatch(r"(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}", mac):
        raise ValueError("Invalid configured Ethernet address")
    address = ipaddress.IPv4Address(broadcast)
    if not any(address in ipaddress.IPv4Network(n) for n in
               ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")):
        raise ValueError("Wake broadcast must be on a private LAN")
    last_sent = None

    class Handler(BaseHTTPRequestHandler):
        def setup(self):
            super().setup()
            self.connection.settimeout(3)

        def log_message(self, *_):
            pass

        def reply(self, code, data):
            raw = json.dumps(data, separators=(",", ":")).encode()
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def authorized(self):
            if self.path != ROUTE:
                self.reply(404, {"success": False})
                return False
            if (len(self.headers.get_all("Host") or []) != 1
                    or self.headers["Host"] != f"{self.server.server_address[0]}:{self.server.server_address[1]}"
                    or self.headers.get("Transfer-Encoding") is not None
                    or self.headers.get("Origin") is not None
                    or not verify(self.client_address[0], owner)):
                self.reply(403, {"success": False})
                return False
            return True

        def do_GET(self):
            if self.authorized():
                self.reply(200, {"success": True, "version": 1, "target": target})

        def do_POST(self):
            nonlocal last_sent
            if not self.authorized():
                return
            try:
                lengths = self.headers.get_all("Content-Length") or []
                if len(lengths) != 1 or not 0 < int(lengths[0]) <= 128:
                    raise ValueError()
                if self.headers.get("Content-Type") != "application/json":
                    raise ValueError()
                payload = json.loads(self.rfile.read(int(lengths[0])))
                if payload != {"target": target}:
                    raise ValueError()
            except (OSError, ValueError, TypeError):
                self.reply(400, {"success": False})
                return
            now = clock()
            if last_sent is not None and now - last_sent < 5:
                self.reply(429, {"success": False})
                return
            # Rate-limit attempts, including uncertain failures; never retry.
            last_sent = now
            try:
                result = runner(["/usr/bin/wakeonlan", "-i", str(address), mac],
                                capture_output=True, timeout=5, check=False)
                if result.returncode:
                    raise ValueError()
            except (OSError, ValueError, subprocess.TimeoutExpired):
                self.reply(503, {"success": False})
                return
            self.reply(200, {"success": True, "status": "sent"})

    return Handler


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--owner-id-file", required=True)
    parser.add_argument("--target", required=True)
    parser.add_argument("--mac", required=True)
    parser.add_argument("--broadcast", required=True)
    args = parser.parse_args()
    owner = pinned_owner_id(args.owner_id_file)
    bind = own_tailnet_ipv4()
    if not verify_owner_peer(bind, owner):
        raise ValueError("Relay is not signed into its pinned Tailscale owner")
    with HTTPServer((bind, PORT),
                    make_handler(owner, args.target, args.mac, args.broadcast)) as server:
        server.serve_forever()


if __name__ == "__main__":
    main()
