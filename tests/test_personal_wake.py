import http.client
from http.server import HTTPServer
import json
from pathlib import Path
import runpy
import sys
import threading
import unittest
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "server"))
from tailnet_wake_relay import make_handler, ROUTE
wake = runpy.run_path(str(ROOT / "src/personal-wake-client.py"))["wake"]

TARGET = "100.121.156.34"
RELAY = "100.64.160.61"
MAC = "00:11:22:33:44:55"


class RelayTests(unittest.TestCase):
    def setUp(self):
        self.allowed = True
        self.calls = []
        self.now = 0
        def run(argv, **kw):
            self.calls.append(argv)
            return SimpleNamespace(returncode=0)
        self.server = HTTPServer(("127.0.0.1", 0), make_handler(
            "123", TARGET, MAC, "192.168.1.255",
            verify=lambda source, owner: self.allowed and owner == "123",
            runner=run, clock=lambda: self.now))
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.thread.join)
        self.addCleanup(self.server.shutdown)

    def request(self, method, payload=None, headers=None):
        c = http.client.HTTPConnection(*self.server.server_address, timeout=2)
        try:
            c.request(method, ROUTE, json.dumps(payload) if payload is not None else None,
                      headers or {"Content-Type": "application/json"})
            r = c.getresponse()
            return r.status, json.loads(r.read())
        finally:
            c.close()

    def test_fixed_target_and_broadcast_and_rate_limit(self):
        self.assertEqual(self.request("GET"), (200, {"success": True, "version": 1, "target": TARGET}))
        self.assertEqual(self.request("POST", {"target": TARGET}), (200, {"success": True, "status": "sent"}))
        self.assertEqual(self.calls, [["/usr/bin/wakeonlan", "-i", "192.168.1.255", MAC]])
        self.assertEqual(self.request("POST", {"target": TARGET})[0], 429)
        self.assertEqual(len(self.calls), 1)

    def test_unverified_and_extra_fields_and_browser_origin_denied(self):
        self.allowed = False
        self.assertEqual(self.request("GET")[0], 403)
        self.assertEqual(self.request("POST", {"target": TARGET})[0], 403)
        self.allowed = True
        for payload in ({"target": "100.64.10.1"}, {"target": TARGET, "mac": "arbitrary"}):
            self.assertEqual(self.request("POST", payload)[0], 400)
        self.assertEqual(self.request("POST", {"target": TARGET},
                                     {"Content-Type": "application/json", "Origin": "http://example.com"})[0], 403)
        self.assertEqual(self.calls, [])


class DiscoveryTests(unittest.TestCase):
    def test_local_relay_wakes_even_without_saved_host(self):
        status = {"BackendState": "Running", "Self": {"UserID": 123, "TailscaleIPs": [RELAY]}, "Peer": {}}
        calls = []
        def call(address, method, payload=None):
            calls.append((address, method, payload))
            return ({"success": True, "version": 1, "target": TARGET} if method == "GET"
                    else {"success": True, "status": "sent"})
        self.assertTrue(wake(status, call=call))
        self.assertEqual(calls, [(RELAY, "GET", None), (RELAY, "POST", {"target": TARGET})])

    def test_ambiguous_relay_or_wrong_target_does_not_send(self):
        status = {"BackendState": "Running", "Self": {"UserID": 123, "TailscaleIPs": [RELAY]},
                  "Peer": {"a": {"UserID": 123, "Online": True, "TailscaleIPs": ["100.64.160.62"]}}}
        def call(address, method, payload=None):
            self.assertEqual(method, "GET")
            return {"success": True, "version": 1, "target": TARGET}
        self.assertFalse(wake(status, call=call))
        self.assertFalse(wake(status, "100.64.160.63", call=call))

    def test_denied_send_never_retries(self):
        status = {"BackendState":"Running","Self":{"UserID":123,"TailscaleIPs":[RELAY]},"Peer":{}}
        actions=[]
        def call(address, method, payload=None):
            actions.append(method)
            return {"success":True,"version":1,"target":TARGET} if method=="GET" else None
        self.assertFalse(wake(status, TARGET, call=call))
        self.assertEqual(actions, ["GET","POST"])


if __name__ == "__main__":
    unittest.main()
