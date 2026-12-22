"""Personal host control: fixed host-side commands only, no remote shell."""
import os
import subprocess

METRICS = 'printf \'READY\nMODEL=\'; cat /sys/class/dmi/id/product_name 2>/dev/null | head -1; printf \'CPU=\'; sensors 2>/dev/null | awk \'/Package id 0:/ {print $4; exit}\' | tr -d \'+\r\'; printf \'GPU=\'; nvidia-smi --query-gpu=temperature.gpu --format=csv,noheader,nounits 2>/dev/null | head -1; printf \'CPU_LOAD=\'; awk \'NR==1 {total=0; for(i=2;i<=NF;i++)total+=$i; idle=$5+$6; print total,idle}\' /proc/stat | awk \'{a=$1;b=$2; system("sleep 0.2"); getline < "/proc/stat"; total=0; for(i=2;i<=NF;i++)total+=$i; idle=$5+$6; if(total>a)printf "%.0f%%\\n",100*(1-(idle-b)/(total-a)); else print "--"}\' ; printf \'RAM_USED=\'; awk \'/MemTotal:/ {t=$2} /MemAvailable:/ {a=$2} END {if(t>0)printf "%.1f / %.1f GiB\\n",(t-a)/1048576,t/1048576}\' /proc/meminfo; printf \'CPU_POWER=\'; if [ -x /usr/local/sbin/bruiser-cpu-power ]; then sudo -n /usr/local/sbin/bruiser-cpu-power dashboard 2>/dev/null; else printf \'\\n\'; fi; printf \'\\n\'; printf \'GPU_LOAD=\'; nvidia-smi --query-gpu=utilization.gpu --format=csv,noheader,nounits 2>/dev/null | head -1 | awk \'NF {print $1"%"}\'; printf \'VRAM_USED=\'; nvidia-smi --query-gpu=memory.used,memory.total --format=csv,noheader,nounits 2>/dev/null | head -1 | awk -F, \'NF>=2 {printf "%.1f / %.1f GiB\\n",$1/1024,$2/1024}\'; printf \'GPU_CAP=\'; if [ "$NOW_GPU_POWER" = 1 ] && [ -e /usr/local/sbin/bruiser-gpu-power ]; then sudo -n /usr/local/sbin/bruiser-gpu-power status 2>/dev/null | python3 -c \'import json,sys; w=json.load(sys.stdin).get("requested_w"); print(f"{w}/65 W",end="") if type(w) is int and 20<=w<=65 else None\' 2>/dev/null; elif [ "$NOW_GPU_POWER" = 1 ] && [ -S /run/lactd.sock ] && python3 -c \'import socket; s=socket.socket(socket.AF_UNIX); s.settimeout(0.4); s.connect("/run/lactd.sock"); s.close()\' 2>/dev/null; then nvidia-smi --query-gpu=power.limit,power.max_limit --format=csv,noheader,nounits 2>/dev/null | head -1 | awk -F, \'NF>=2 {a=$1+0;b=$2+0;if(a>0 && b>=a)printf "%.0f/%.0f W",a,b}\'; fi; printf \'\\n\'; printf \'VPN_STATUS=\'; if command -v docker >/dev/null 2>&1; then vpn_id=$(docker ps -a --format \'{{.ID}}|{{.Image}}\' 2>/dev/null | awk -F\'|\' \'$2 ~ /(^|\\/)gluetun(:|@|$)/ {print $1; exit}\'); if [ -n "$vpn_id" ]; then docker inspect "$vpn_id" --format \'{{.State.Status}}|{{if .State.Health}}{{.State.Health.Status}}{{else}}no-healthcheck{{end}}\' 2>/dev/null; else echo \'missing|no-healthcheck\'; fi | awk -F\'|\' \'{if($1=="missing")print "VPN  unavailable"; else if($1!="running")print "VPN  " $1; else if($2=="healthy")print "VPN  HEALTHY"; else if($2=="unhealthy")print "VPN  UNHEALTHY"; else if($2=="starting")print "VPN  CHECKING"; else print "VPN  RUNNING (UNVERIFIED)"}\'; else echo \'DOCKER UNAVAILABLE\'; fi; printf \'WOLF_STATUS=\'; if command -v docker >/dev/null 2>&1; then docker inspect wolf --format \'{{.State.Status}}\' 2>/dev/null | awk \'NF {printf "WOLF SERVICE  %s\\n",$1}\'; else echo \'DOCKER UNAVAILABLE\'; fi; printf \'WOLF_DESKTOPS=\'; if command -v docker >/dev/null 2>&1; then n=$(docker ps --format \'{{.Names}}\' 2>/dev/null | grep -c \'^Wolf.*Desktop_\'); printf \'WOLF DESKTOPS  %s running (not client count)\\n\' "$n"; else echo \'DOCKER UNAVAILABLE\'; fi; printf \'DRIVES_BEGIN\n\'; df -hPT -x tmpfs -x devtmpfs -x overlay -x squashfs -x zramfs 2>/dev/null | awk \'NR>1 && index($1,"/dev/")==1 && $7 !~ "^/(boot|efi|snap)(/|$)" {print "DRIVE=" $7 "|" $3 "|" $5 "|" $6}\' ; printf \'DRIVES_END\n\'; printf \'GPU_DRAW=\'; nvidia-smi --query-gpu=power.draw --format=csv,noheader,nounits 2>/dev/null | head -1; printf \'GPU_CLOCK=\'; nvidia-smi --query-gpu=clocks.gr --format=csv,noheader,nounits 2>/dev/null | head -1; printf \'GPU_NAME=\'; nvidia-smi --query-gpu=name --format=csv,noheader 2>/dev/null | head -1'
SPECS = "printf 'MODEL='; cat /sys/class/dmi/id/product_name 2>/dev/null | head -1; printf 'CPU_MODEL='; sed -n 's/^[[:space:]]*model name[[:space:]]*:[[:space:]]*//p' /proc/cpuinfo | head -1; printf 'GPU_MODEL='; gpu=$(nvidia-smi --query-gpu=name --format=csv,noheader 2>/dev/null | head -1); if [ -z \"$gpu\" ]; then gpu=$(nvidia-smi -L 2>/dev/null | head -1 | sed 's/^GPU [0-9][0-9]*: //;s/ (UUID:.*$//'); fi; printf '%s\\n' \"$gpu\"; printf 'VRAM='; nvidia-smi --query-gpu=memory.total --format=csv,noheader 2>/dev/null | head -1; printf 'RAM='; awk '/MemTotal:/ {printf \"%.1f GiB\\n\",$2/1048576}' /proc/meminfo; printf 'OS='; . /etc/os-release; printf '%s\\n' \"$PRETTY_NAME\"; printf 'DRIVER='; nvidia-smi --query-gpu=driver_version --format=csv,noheader 2>/dev/null | head -1"
POWER = ("suspend", "reboot", "poweroff")

def execute(request, *, runner=subprocess.run):
    if not isinstance(request, dict):
        raise ValueError("Invalid host control")
    action = request.get("action")
    env = os.environ.copy()
    if action == "metrics":
        if set(request) != {"action", "gpu_power"} or type(request["gpu_power"]) is not bool:
            raise ValueError("Invalid metrics request")
        env["NOW_GPU_POWER"] = "1" if request["gpu_power"] else "0"
        command = ["/bin/sh", "-c", METRICS]
    elif action == "cpu_status" and set(request) == {"action"}:
        command = ["sudo", "-n", "/usr/local/sbin/bruiser-cpu-power", "status"]
    elif action == "cpu_set" and set(request) == {"action", "watts", "turbo"}:
        watts, turbo = request["watts"], request["turbo"]
        if type(watts) is not int or not 20 <= watts <= 65 or type(turbo) is not bool:
            raise ValueError("Invalid CPU power limit")
        command = ["sudo", "-n", "/usr/local/sbin/bruiser-cpu-power",
                   "set", str(watts), "1" if turbo else "0"]
    elif action in ("gpu_status", "gpu_set"):
        expected = {"action", "watts"} if action == "gpu_set" else {"action"}
        if set(request) != expected:
            raise ValueError("Invalid GPU request")
        helper = os.path.lexists("/usr/local/sbin/bruiser-gpu-power")
        if helper:
            command = ["sudo", "-n", "/usr/local/sbin/bruiser-gpu-power"]
        else:
            command = ["/usr/bin/python3", "/usr/lib/optiplex-now/gpu_power_host.py"]
        if action == "gpu_set":
            watts = request["watts"]
            if type(watts) is not int or not ((20 <= watts <= 65) if helper else (1 <= watts <= 1000)):
                raise ValueError("Invalid GPU power limit")
            command += ["set", str(watts)]
        else:
            command += ["status"]
    elif action == "specs" and set(request) == {"action"}:
        command = ["/bin/sh", "-c", SPECS]
    elif action in POWER and set(request) == {"action"}:
        command = ["sudo", "-n", "/usr/bin/systemctl", action]
    else:
        raise ValueError("Unsupported host control")
    result = runner(command, stdin=subprocess.DEVNULL, capture_output=True,
                    env=env, timeout=10, check=False)
    if result.returncode or len(result.stdout) > 8192:
        raise ValueError("Host control failed")
    return {"success": True, "output": result.stdout.decode("utf-8", errors="replace")}

