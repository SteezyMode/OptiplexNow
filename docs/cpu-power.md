# Owner CPU power controls (Intel RAPL pilot)

The package includes a GPU-style CPU control window and an inert privileged helper.
No install/upgrade action changes power limits, authorizes SSH keys, installs sudo
policy, or starts a service. The dashboard displays configured sustained cap / supported maximum only when the host administrator has explicitly installed and authorized the
helper. Other hosts retain normal CPU temperature and utilization. System Info
remains available in Settings.

On an already paired owner client, open the CPU dashboard shortcut. If the
host helper is absent or outdated, the client verifies the existing SSH login
and provisions the packaged root-owned helper, narrowly scoped sudo policy,
and boot restoration service. If the existing host sudo policy requires a
password, a single GTK administrator prompt authorizes this initial operation.
The password is sent over SSH stdin, never saved or included in arguments.
No separate terminal or host package installation is required. Provisioning
does not change the current cap or restart media, gaming or VPN services.
An unsuccessful setup exposes a retry button rather than repeatedly prompting.
The owner must explicitly apply a setting before it is saved for reboot.

The i7-9700 profile permits 20–65 W sustained, with a maximum burst allowance
of 75 W; existing administrator bounds are retained. Other supported Intel
hosts use conservative bounds from the currently reported sustained limit.
The helper validates its complete argument list and uses fixed sysfs paths;
it does not authorize arbitrary commands or a restricted Games credential.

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
