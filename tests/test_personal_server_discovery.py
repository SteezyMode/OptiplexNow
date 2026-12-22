import importlib.util
from pathlib import Path
import unittest

path = Path(__file__).resolve().parents[1] / "src/find-personal-server.py"
spec = importlib.util.spec_from_file_location("finder", path)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)

def status(peers):
    return {"BackendState": "Running", "Self": {"UserID": 123}, "Peer": peers}

def peer(ip, owner=123, **kw):
    return dict({"UserID": owner, "Online": True, "TailscaleIPs": [ip]}, **kw)

class DiscoveryTests(unittest.TestCase):
    def test_only_same_owner_online_untagged_tailnet_nodes_probed(self):
        checked = []
        def probe(ip):
            checked.append(ip)
            return ip, "owner"
        data = status({"a": peer("100.64.1.2"),
                       "b": peer("100.64.1.3", owner=124),
                       "c": peer("100.64.1.4", Tags=["tag:server"]),
                       "d": peer("100.64.1.5", Online=False),
                       "e": peer("192.168.1.1")})
        self.assertEqual(module.discover(data, probe), ("100.64.1.2", "owner"))
        self.assertEqual(checked, ["100.64.1.2"])

    def test_host_can_discover_itself_and_still_requires_valid_broker(self):
        data = status({})
        data["Self"]["TailscaleIPs"] = ["100.64.1.2"]
        self.assertEqual(module.discover(data, lambda ip: (ip, "owner")),
                         ("100.64.1.2", "owner"))
        self.assertIsNone(module.discover(data, lambda ip: None))

    def test_self_and_remote_host_are_ambiguous(self):
        data = status({"a": peer("100.64.1.3")})
        data["Self"]["TailscaleIPs"] = ["100.64.1.2"]
        self.assertIsNone(module.discover(data, lambda ip: (ip, "owner")))

    def test_ambiguous_hosts_are_not_selected(self):
        data = status({"a": peer("100.64.1.2"), "b": peer("100.64.1.3")})
        self.assertIsNone(module.discover(data, lambda ip: (ip, "owner")))

    def test_offline_or_wrong_service_is_not_selected(self):
        self.assertIsNone(module.discover({"BackendState": "Stopped"}))
        self.assertIsNone(module.discover(status({"a": peer("100.64.1.2")}), lambda ip: None))

if __name__ == "__main__":
    unittest.main()
