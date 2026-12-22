"""No real GTK, SSH, HTTP, GPU, or host mutations."""
import importlib.util
import json
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]

def load(name, path):
    spec = importlib.util.spec_from_file_location(name, ROOT / path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module

client = load("personal_host_test", "src/personal-host-client.py")
with patch.dict(sys.modules, {"gi": SimpleNamespace(require_version=lambda *a: None), "gi.repository": SimpleNamespace(GLib=None, Gtk=None)}):
    ui = load("gpu_power_ui_test", "src/gpu-power-ui.py")

class TransportTests(unittest.TestCase):
    def test_helper_status_uses_requested_not_driver_cap(self):
        calls = []
        def req(host, action, gpu_power=False, *, watts=None):
            calls.append(action)
            if action == "gpu_status":
                return '{"success":true,"requested_w":35}'
            return "GPU=50\nGPU_CAP=80/140 W\nGPU_DRAW=34.1\nGPU_CLOCK=1900\nGPU_LOAD=90%"
        result = ui.invoke("100.64.1.2", None, "status", request=req)
        self.assertEqual((result["limit_w"], result["min_w"], result["max_w"]), (35,20,65))
        self.assertEqual(result["backend"], "requested_policy")
        self.assertEqual(calls, ["gpu_status","metrics"])

    def test_unknown_cap_stays_unknown(self):
        def req(host, action, gpu_power=False, *, watts=None):
            return '{"success":true,"requested_w":null}' if action == "gpu_status" else ""
        self.assertIsNone(ui.invoke("100.64.1.2",None,"status",request=req)["limit_w"])

    def test_set_uses_single_authenticated_request(self):
        calls=[]
        def req(host, action, gpu_power=False, *, watts=None):
            calls.append((host,action,watts))
            return '{"success":true,"requested_w":35}'
        ui.invoke("100.64.1.2",None,"set",35,request=req)
        self.assertEqual(calls,[("100.64.1.2","gpu_set",35)])

    def test_set_failure_never_retries(self):
        calls=[]
        def req(*args,**kwargs):
            calls.append(args)
            raise OSError()
        with self.assertRaises(RuntimeError):
            ui.invoke("100.64.1.2",None,"set",35,request=req)
        self.assertEqual(len(calls),1)

    def test_rejects_non_tailnet(self):
        with self.assertRaises(RuntimeError):
            ui.invoke("192.168.1.2",None,"status",request=lambda *a,**k:self.fail("No request"))

    def test_transport_post_payload(self):
        class Conn:
            def __init__(self, host, port, timeout): pass
            def request(self, method, path, body, headers):
                self.payload=json.loads(body)
                self.path=path
            def getresponse(self):
                self_outer.assertEqual(self.path,"/v1/owner/host-control")
                self_outer.assertEqual(self.payload,{"action":"gpu_set","watts":40})
                return SimpleNamespace(status=200,read=lambda n:b'{"success":true,"output":"ok"}')
            def close(self): pass
        self_outer=self
        self.assertEqual(client.request("100.64.1.2","gpu_set",watts=40,connection=Conn),"ok")

if __name__ == "__main__":
    unittest.main()
