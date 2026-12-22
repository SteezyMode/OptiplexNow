import importlib.util
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "server"))
from personal_host_controls import execute, METRICS, SPECS

class PersonalHostTests(unittest.TestCase):
    def test_metrics_and_power_are_fixed_commands(self):
        runner = Mock(return_value=SimpleNamespace(returncode=0, stdout=b"READY"))
        self.assertEqual(execute({"action":"metrics","gpu_power":True}, runner=runner)["output"],"READY")
        self.assertEqual(runner.call_args.args[0], ["/bin/sh","-c",METRICS])
        self.assertEqual(runner.call_args.kwargs["env"]["NOW_GPU_POWER"], "1")
        execute({"action":"specs"}, runner=runner)
        self.assertEqual(runner.call_args.args[0], ["/bin/sh","-c",SPECS])
        execute({"action":"reboot"}, runner=runner)
        self.assertEqual(runner.call_args.args[0], ["sudo","-n","/usr/bin/systemctl","reboot"])

    def test_fixed_gpu_helper_uses_bounded_actions_and_no_shell(self):
        runner = Mock(return_value=SimpleNamespace(returncode=0, stdout=b'{"success":true,"requested_w":35}'))
        with patch("personal_host_controls.os.path.lexists", return_value=True):
            execute({"action":"gpu_status"}, runner=runner)
            self.assertEqual(runner.call_args.args[0], ["sudo","-n","/usr/local/sbin/bruiser-gpu-power","status"])
            execute({"action":"gpu_set","watts":35}, runner=runner)
            self.assertEqual(runner.call_args.args[0], ["sudo","-n","/usr/local/sbin/bruiser-gpu-power","set","35"])
            runner.reset_mock()
            for watts in (19, 66, True, "35", 35.5):
                with self.assertRaises(ValueError):
                    execute({"action":"gpu_set","watts":watts}, runner=runner)
            runner.assert_not_called()

    def test_legacy_lact_remains_host_local_when_helper_absent(self):
        runner = Mock(return_value=SimpleNamespace(returncode=0, stdout=b"{}"))
        with patch("personal_host_controls.os.path.lexists", return_value=False):
            execute({"action":"gpu_set","watts":70}, runner=runner)
        self.assertEqual(runner.call_args.args[0], ["/usr/bin/python3","/usr/lib/optiplex-now/gpu_power_host.py","set","70"])

    def test_never_accepts_shell_or_credential_fields(self):
        runner = Mock()
        for payload in ({"action":"reboot; touch /tmp/evil"}, {"action":"specs","command":"sh"},
                        {"action":"metrics","gpu_power":"1;sh"}, {"action":"poweroff","client_id":"1"}):
            with self.assertRaises(ValueError):
                execute(payload, runner=runner)
        runner.assert_not_called()

if __name__ == "__main__":
    unittest.main()

