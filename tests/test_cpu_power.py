import importlib.machinery
import importlib.util
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
loader = importlib.machinery.SourceFileLoader("cpu_power_helper", str(ROOT / "server/bruiser-cpu-power"))
spec = importlib.util.spec_from_loader(loader.name, loader)
helper = importlib.util.module_from_spec(spec)
loader.exec_module(helper)


class CpuPowerTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.p = Path(self.tmp.name)
        self.sustained = self.p / "constraint_0_power_limit_uw"
        self.burst = self.p / "constraint_1_power_limit_uw"
        self.turbo = self.p / "no_turbo"
        for f, v in ((self.sustained, 65000000), (self.burst, 122000000), (self.turbo, 1)):
            f.write_text(str(v))
        p = patch.object(helper, "PSTATE", self.p)
        p.start()
        self.addCleanup(p.stop)

    def test_exact_cap_and_turbo(self):
        helper.set_limits(self.p, 25, 1, 20, 65, 75)
        self.assertEqual(helper.read(self.sustained), 25000000)
        self.assertEqual(helper.read(self.burst), 35000000)
        self.assertEqual(helper.read(self.turbo), 0)

    def test_persist_and_restore(self):
        with patch.object(helper, "STATE", self.p / "settings.json"):
            helper.set_limits(self.p, 45, 1, 20, 65, 75, persist=True)
            self.assertEqual(helper.load_settings(), (45, 1))
            self.sustained.write_text("65000000")
            self.burst.write_text("122000000")
            self.turbo.write_text("1")
            helper.set_limits(self.p, *helper.load_settings(), 20, 65, 75)
            self.assertEqual(helper.read(self.sustained), 45000000)
            self.assertEqual(helper.read(self.burst), 55000000)
            self.assertEqual(helper.read(self.turbo), 0)

    def test_failed_save_rolls_back(self):
        with patch.object(helper, "STATE", self.p / "missing" / "settings.json"):
            with self.assertRaises(OSError):
                helper.set_limits(self.p, 25, 1, 20, 65, 75, persist=True)
        self.assertEqual(helper.read(self.sustained), 65000000)
        self.assertEqual(helper.read(self.burst), 122000000)
        self.assertEqual(helper.read(self.turbo), 1)

    def test_reject_out_of_bounds_without_writes(self):
        for value in (19, 66):
            with self.assertRaises(ValueError):
                helper.set_limits(self.p, value, 1, 20, 65, 75)
        self.assertEqual(helper.read(self.sustained), 65000000)
        self.assertEqual(helper.read(self.burst), 122000000)
        self.assertEqual(helper.read(self.turbo), 1)

    def test_readback_failure_restores_original_settings(self):
        original = Path.write_text
        def fail_once(path, value, *args, **kwargs):
            if path == self.burst and value == "35000000":
                raise OSError("locked")
            return original(path, value, *args, **kwargs)
        with patch.object(Path, "write_text", fail_once):
            with self.assertRaises(OSError):
                helper.set_limits(self.p, 25, 1, 20, 65, 75)
        self.assertEqual(helper.read(self.sustained), 65000000)
        self.assertEqual(helper.read(self.burst), 122000000)
        self.assertEqual(helper.read(self.turbo), 1)


if __name__ == "__main__":
    unittest.main()
