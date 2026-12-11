# Owner CPU power controls (Intel RAPL pilot)

The package includes a GPU-style CPU control window and an inert privileged helper.
No install/upgrade action changes power limits, authorizes SSH keys, installs sudo
policy, or starts a service. The dashboard displays live package watts / sustained
cap only when the host administrator has explicitly installed and authorized the
helper. Other hosts retain normal CPU temperature and utilization. System Info
remains available in Settings.

On the verified i7-9700 OptiPlex, after installing a reviewed test package on the
host, the local administrator can explicitly enable the helper:

```sh
sudo install -o root -g root -m 0755 /usr/lib/optiplex-now/bruiser-cpu-power /usr/local/sbin/bruiser-cpu-power
printf '%s\n' '{"min_w":20,"max_w":65,"max_burst_w":75}' | sudo tee /etc/bruiser-cpu-power.json >/dev/null
sudo chown root:root /etc/bruiser-cpu-power.json
sudo chmod 0644 /etc/bruiser-cpu-power.json
sudo install -d -o root -g root -m 0700 /var/lib/bruiser-cpu-power
sudo install -o root -g root -m 0644 /usr/lib/optiplex-now/bruiser-cpu-power.service /etc/systemd/system/bruiser-cpu-power.service
sudo systemctl daemon-reload
sudo systemctl enable bruiser-cpu-power.service
sudo visudo -f /etc/sudoers.d/bruiser-cpu-power
```

For this specific owner account, the sudoers file contains only:

```sudoers
optiplex ALL=(root) NOPASSWD: /usr/local/sbin/bruiser-cpu-power
```

The helper validates its complete argument list and uses fixed sysfs paths; it
does not execute commands or accept arbitrary paths. Do not authorize Python,
a shell, a client-writable file, or a restricted Games SSH credential. Select
bounds appropriate for the actual host; the example is not universal. Verify
with `sudo -n /usr/local/sbin/bruiser-cpu-power status` as the owner account.

Power Saver/Balanced/Performance correspond to 25/45/65 W with those bounds.
Turbo is independent; burst cap is sustained +10 W, bounded by the configured
maximum. Frequency is a read-only average reported by /proc/cpuinfo, not a
guarantee of effective clock. Power readings are short sample averages, not wall
power. Successful explicit changes are saved atomically to a root-owned state file.
The enabled oneshot service restores the saved cap and turbo flag at boot; if
nothing has been saved, the service does not change the host. Factory restore
is not implemented in this pilot. The host's original 65/122 W factory configuration
can be restored manually by the administrator if desired.

Disable the boot service and remove the sudoers file to revoke control. Removing the helper does not
automatically restore previously applied settings. Do not run the control
against unsupported or multi-package hardware. Hardware acceptance and full
CI must precede official release.
