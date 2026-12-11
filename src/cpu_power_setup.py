"""Provision CPU control via the existing verified owner SSH connection.

The remote root action requires existing sudo authority, optionally with one
graphical password prompt. No generic passwordless sudo rule is created.
"""
import base64
import re
from pathlib import Path
import shlex
import subprocess

ROOT_SCRIPT = r'''
import base64
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
import tempfile

def trusted(path):
    s = path.lstat()
    if not stat.S_ISREG(s.st_mode) or s.st_uid != 0 or s.st_mode & 0o022:
        raise ValueError("Unsafe existing root file")

def atomic(path, data, mode):
    path = Path(path)
    if path.exists() or path.is_symlink():
        trusted(path)
    fd, tmp = tempfile.mkstemp(prefix=".bruiser-cpu-", dir=path.parent)
    try:
        with os.fdopen(fd, "wb") as out:
            os.fchmod(out.fileno(), mode)
            out.write(data)
            out.flush()
            os.fsync(out.fileno())
        os.replace(tmp, path)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)

def run(*args):
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL, timeout=20)

def provision():
    user, helper, unit = sys.argv[1:]
    if (os.geteuid() != 0 or not re.fullmatch(r"[a-z_][a-z0-9_-]{0,31}", user, re.I)
            or os.environ.get("SUDO_USER") != user):
        raise ValueError("Owner administrator authorization required")
    roots = [p for p in Path("/sys/class/powercap").glob("intel-rapl:*")
             if re.fullmatch(r"intel-rapl:\d+", p.name)
             and (p / "name").read_text().strip().startswith("package-")]
    if len(roots) != 1:
        raise ValueError("Unsupported Intel package")
    p = roots[0]
    if ((p / "constraint_0_name").read_text().strip() != "long_term"
            or (p / "constraint_1_name").read_text().strip() != "short_term"
            or (p / "enabled").read_text().strip() != "1"
            or Path("/sys/devices/system/cpu/intel_pstate/status").read_text().strip() != "active"):
        raise ValueError("Unsupported Intel power controls")
    # The tested i7-9700 has a 65 W rated sustained maximum. On other
    # hardware never increase the discovered cap when provisioning.
    model = Path("/proc/cpuinfo").read_text()
    current = int((p / "constraint_0_power_limit_uw").read_text()) // 1000000
    current_burst = int((p / "constraint_1_power_limit_uw").read_text()) // 1000000
    config = Path("/etc/bruiser-cpu-power.json")
    if config.exists() or config.is_symlink():
        trusted(config)
    else:
        high = 65 if re.search(r"\bi7-9700\b(?![A-Za-z0-9])", model) else min(350, current)
        low = min(20, high - 1)
        burst = 75 if high == 65 and re.search(r"\bi7-9700\b(?![A-Za-z0-9])", model) else min(350, max(high, min(current_burst, high + 10)))
        if not 10 <= low < high <= burst:
            raise ValueError("Unsupported power range")
        atomic(config, json.dumps(dict(min_w=low,max_w=high,max_burst_w=burst)).encode(), 0o644)
    state = Path("/var/lib/bruiser-cpu-power")
    state.mkdir(mode=0o700, exist_ok=True)
    s = state.lstat()
    if not stat.S_ISDIR(s.st_mode) or s.st_uid != 0 or s.st_mode & 0o077:
        raise ValueError("Unsafe CPU state directory")
    atomic("/usr/local/sbin/bruiser-cpu-power", base64.b64decode(helper,validate=True), 0o755)
    atomic("/etc/systemd/system/bruiser-cpu-power.service", base64.b64decode(unit,validate=True), 0o644)
    policy = f"{user} ALL=(root) NOPASSWD: /usr/local/sbin/bruiser-cpu-power\n".encode()
    fd, tmp = tempfile.mkstemp(prefix=".bruiser-cpu-", dir="/etc/sudoers.d")
    try:
        with os.fdopen(fd,"wb") as out:
            os.fchmod(out.fileno(),0o440)
            out.write(policy)
        run("/usr/sbin/visudo","-cf",tmp)
        atomic("/etc/sudoers.d/bruiser-cpu-power",policy,0o440)
    finally:
        os.unlink(tmp)
    run("/usr/bin/systemctl","daemon-reload")
    run("/usr/bin/systemctl","enable","bruiser-cpu-power.service")
    # Readback only, no change to current CPU or running services.
    run("/usr/local/sbin/bruiser-cpu-power","status")
    print("BRUISER_CPU_READY")

try:
    provision()
except Exception as exc:
    print("CPU setup failed: " + type(exc).__name__, file=sys.stderr)
    sys.exit(1)
'''


def provision(host, user, password=None, *, runner=subprocess.run):
    """Return ready, needs_password, or raise. Never retry a failed root action."""
    if not re.fullmatch(r"[a-z_][a-z0-9_-]{0,31}", user, re.I) or not host or host.startswith("-"):
        raise ValueError("Invalid owner server")
    files = Path(__file__).resolve().parent
    args = ["/usr/bin/python3", "-I", "-c", ROOT_SCRIPT, user]
    for name in ("bruiser-cpu-power", "bruiser-cpu-power.service"):
        data = (files / name).read_bytes()
        if not data or len(data) > 32768:
            raise ValueError("Invalid packaged CPU helper")
        args.append(base64.b64encode(data).decode("ascii"))
    # Distinguish a denied sudo probe from a failed provisioning operation.
    # Do not pass the password as a command-line argument or environment value.
    ssh = ["ssh", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=yes",
           "-o", "ConnectTimeout=5", "-o", "ClearAllForwardings=yes",
           "-T", "-l", user, host]
    if password is None:
        identity = runner(ssh + ["id -un"], stdin=subprocess.DEVNULL,
                          stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=10)
        if identity.returncode or identity.stdout.strip() != user.encode():
            raise RuntimeError("Owner SSH connection unavailable")
        probe = runner(ssh + ["sudo -n -l /usr/bin/python3"],
                       stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                       stderr=subprocess.DEVNULL, timeout=10)
        if probe.returncode != 0:
            return "needs_password"
    command = "sudo " + ("-n" if password is None else "-S -p ''") + " " + shlex.join(args)
    result = runner(ssh + [command], input=None if password is None else (password+"\n").encode(),
                    stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60)
    if result.returncode or result.stdout.strip() != b"BRUISER_CPU_READY":
        raise RuntimeError("Automatic CPU setup failed. Check host administrator credentials and supported hardware.")
    return "ready"
