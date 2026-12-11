import importlib.machinery
import importlib.util
from pathlib import Path
import tempfile
import subprocess
import shutil
import io
from contextlib import redirect_stdout
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
loader = importlib.machinery.SourceFileLoader("cpu_power_helper", str(ROOT / "server/bruiser-cpu-power"))
spec = importlib.util.spec_from_loader(loader.name, loader)
helper = importlib.util.module_from_spec(spec)
loader.exec_module(helper)
setup_spec = importlib.util.spec_from_file_location('cpu_power_setup', ROOT / 'src/cpu_power_setup.py')
setup = importlib.util.module_from_spec(setup_spec)
setup_spec.loader.exec_module(setup)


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

    def test_dashboard_shows_cap_over_max_without_sampling_energy(self):
        self.sustained.write_text("40000000")
        out = io.StringIO()
        # Redirect the lock's file open only; no actual sysfs or state reads.
        with patch.object(helper.os, "geteuid", return_value=0), \
                patch.object(helper, "package", return_value=self.p), \
                patch.object(helper, "bounds", return_value=(20,65,75)), \
                patch("builtins.open", return_value=open(self.p / "lock", "a")), \
                redirect_stdout(out):
            helper.main(["dashboard"])
        self.assertEqual(out.getvalue().strip(), "40/65 W")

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


class SetupTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.p = Path(self.tmp.name)
        for name in ("bruiser-cpu-power", "bruiser-cpu-power.service"):
            shutil.copyfile(ROOT / "server" / name, self.p / name)
        p = patch.object(setup, "__file__", str(self.p / "cpu_power_setup.py"))
        p.start()
        self.addCleanup(p.stop)

    def test_root_program_compiles(self):
        compile(setup.ROOT_SCRIPT, "<root setup>", "exec")

    def test_password_needed_only_after_verified_ssh(self):
        replies = iter([subprocess.CompletedProcess([], 0, b"optiplex\\n".replace(b"\\n",b"\n")),
                        subprocess.CompletedProcess([], 1, b"")])
        self.assertEqual(setup.provision("100.1.2.3", "optiplex", runner=lambda *a, **k: next(replies)),
                         "needs_password")

    def test_password_only_sent_on_stdin(self):
        def runner(argv, **kwargs):
            self.assertNotIn("test-secret", " ".join(argv))
            self.assertEqual(kwargs["input"], b"test-secret\n")
            return subprocess.CompletedProcess(argv, 0, b"BRUISER_CPU_READY\n")
        self.assertEqual(setup.provision("100.1.2.3", "optiplex", "test-secret", runner=runner), "ready")

    def test_unavailable_ssh_does_not_request_password(self):
        with self.assertRaises(RuntimeError):
            setup.provision("100.1.2.3", "optiplex",
                            runner=lambda *a, **k: subprocess.CompletedProcess([], 255, b""))


if __name__ == "__main__":
    unittest.main()
