#!/usr/bin/python3
"""Local, administrator-approved host hardware authorization.

The executable paths point to root-owned package files, so normal host package
upgrades update the implementation without copying another stale helper.
Ordinary client package installs never invoke this module.
"""
import argparse
import json
import os
from pathlib import Path
import pwd
import re
import stat
import subprocess
import tempfile

LIB = Path("/usr/lib/optiplex-now")
CPU = Path("/usr/local/sbin/bruiser-cpu-power")
GPU = Path("/usr/local/sbin/bruiser-gpu-power")
UNIT = Path("/etc/systemd/system/bruiser-cpu-power.service")
CONFIG = Path("/etc/bruiser-cpu-power.json")
STATE = Path("/var/lib/bruiser-cpu-power")
POLICY = Path("/etc/sudoers.d/bruiser-host-hardware")
RAPL = Path("/sys/class/powercap")
PSTATE = Path("/sys/devices/system/cpu/intel_pstate")

class SetupError(RuntimeError):
    pass

def owner_account():
    # pkexec identifies the local invoking user; sudo is a CLI alternative.
    raw = os.environ.get("PKEXEC_UID") or os.environ.get("SUDO_UID", "")
    if not raw.isdecimal() or not 0 < int(raw) < 2**32:
        raise SetupError("Run Host Setup from the local owner's desktop")
    name = pwd.getpwuid(int(raw)).pw_name
    if not re.fullmatch(r"[a-z_][a-z0-9_-]{0,31}", name, re.I):
        raise SetupError("Unsupported local account")
    return name

def trusted(path, *, directory=False):
    s = path.lstat()
    kind = stat.S_ISDIR if directory else stat.S_ISREG
    if not kind(s.st_mode) or s.st_uid != 0 or s.st_mode & 0o022:
        raise SetupError("Unsafe system path: " + str(path))

def trusted_package(path):
    for directory in (LIB, LIB.parent, LIB.parent.parent):
        trusted(directory, directory=True)
    trusted(path)

def link_package(path, source):
    """Do not overwrite unmanaged files or an existing unexpected link."""
    trusted_package(source)
    trusted(path.parent, directory=True)
    if path.is_symlink():
        if path.readlink() != source or path.lstat().st_uid != 0:
            raise SetupError("Unexpected existing link: " + str(path))
        return
    if path.exists():
        raise SetupError("Existing helper needs explicit migration: " + str(path))
    path.symlink_to(source)

def atomic(path, data, mode):
    trusted(path.parent, directory=True)
    if path.exists() or path.is_symlink():
        trusted(path)
    fd, temp = tempfile.mkstemp(prefix=".bruiser-", dir=path.parent)
    try:
        with os.fdopen(fd, "wb") as out:
            os.fchmod(out.fileno(), mode)
            out.write(data)
            out.flush()
            os.fsync(out.fileno())
        os.replace(temp, path)
    finally:
        if os.path.exists(temp):
            os.unlink(temp)

def command(*args):
    cp = subprocess.run(args, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                        stderr=subprocess.PIPE, timeout=30, check=False,
                        env={"PATH": "/usr/sbin:/usr/bin:/sbin:/bin", "LC_ALL":"C"})
    if cp.returncode:
        raise SetupError("Host setup command failed: " + args[0])
    return cp.stdout

def cpu_bounds():
    roots = [p for p in RAPL.glob("intel-rapl:*")
             if re.fullmatch(r"intel-rapl:\d+",p.name)
             and (p/"name").read_text().strip().startswith("package-")]
    if len(roots) != 1:
        return None
    p = roots[0]
    try:
        if ((p/"constraint_0_name").read_text().strip() != "long_term"
                or (p/"constraint_1_name").read_text().strip() != "short_term"
                or (p/"enabled").read_text().strip() != "1"
                or (PSTATE/"status").read_text().strip() != "active"):
            return None
        sustained = int((p/"constraint_0_power_limit_uw").read_text()) // 1000000
        burst = int((p/"constraint_1_power_limit_uw").read_text()) // 1000000
    except (OSError, ValueError):
        return None
    high = min(350, sustained)
    low = min(20, high-1)
    if not 10 <= low < high:
        return None
    return {"min_w":low,"max_w":high,"max_burst_w":min(350,max(high,min(burst,high+10)))}

def provision():
    if os.geteuid() != 0:
        raise SetupError("Local administrator approval required")
    owner = owner_account()
    result = {"cpu":"unsupported","gpu":"LACT or NVIDIA unavailable",
              "owner":owner,"power_limits_changed":False}
    paths = []
    bounds = cpu_bounds()
    if bounds:
        if CONFIG.exists() or CONFIG.is_symlink():
            trusted(CONFIG)
        else:
            atomic(CONFIG,json.dumps(bounds).encode(),0o644)
        STATE.mkdir(mode=0o700,exist_ok=True)
        trusted(STATE,directory=True)
        if STATE.stat().st_mode & 0o077:
            raise SetupError("CPU profile directory must be private")
        link_package(CPU, LIB/"bruiser-cpu-power")
        link_package(UNIT, LIB/"bruiser-cpu-power.service")
        command("/usr/bin/systemctl","daemon-reload")
        command("/usr/bin/systemctl","enable","bruiser-cpu-power.service")
        command(str(CPU),"status")
        paths.append(str(CPU))
        result["cpu"]="ready"
    # Install the narrow GPU bridge when LACT is already installed and NVIDIA
    # is present. Do not install third-party packages or widen socket ACLs.
    if Path("/usr/bin/nvidia-smi").is_file():
        try:
            if stat.S_ISSOCK(Path("/run/lactd.sock").stat().st_mode):
                link_package(GPU, LIB/"gpu_power_host.py")
                s = json.loads(command(str(GPU),"status"))
                if s.get("control_available") is True:
                    paths.append(str(GPU))
                    result["gpu"]="ready"
        except FileNotFoundError:
            pass
    if paths:
        rule = (owner + " ALL=(root) NOPASSWD: " + ", ".join(paths) + "\n").encode()
        fd, temp = tempfile.mkstemp(prefix=".bruiser-check-",dir=POLICY.parent)
        try:
            with os.fdopen(fd,"wb") as out:
                os.fchmod(out.fileno(),0o440)
                out.write(rule)
            command("/usr/sbin/visudo","-cf",temp)
            atomic(POLICY,rule,0o440)
        finally:
            os.unlink(temp)
        for path in paths:
            command("/usr/sbin/runuser","-u",owner,"--","/usr/bin/sudo","-n",path,"status")
    return result

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("--confirm",required=True,choices=["SETUP-HARDWARE"])
    parser.parse_args()
    try:
        print(json.dumps(provision(),sort_keys=True))
    except (OSError, ValueError, KeyError, SetupError, subprocess.TimeoutExpired) as exc:
        print(json.dumps({"error":str(exc),"power_limits_changed":False}))
        return 1
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
