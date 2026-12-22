#!/usr/bin/env python3
from pathlib import Path
import os, re, shutil, subprocess

# Tagged releases use the committed version. PR validation can supply a
# distinct Debian version so installation is not confused with a release.
DEFAULT_VERSION = "1.23.3"
version = os.environ.get("NOW_PACKAGE_VERSION", DEFAULT_VERSION)
if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(?:\+pr[0-9]+\.[0-9]+)?", version):
    raise SystemExit("Invalid NOW_PACKAGE_VERSION")

root=Path(__file__).resolve().parent
out=root/'dist'; out.mkdir(exist_ok=True)
pkg=root/f'build/pkg/optiplex-now_{version}_amd64'
if pkg.exists(): shutil.rmtree(pkg)
for sub in ('DEBIAN','usr/bin','usr/lib/optiplex-now','usr/share/applications','usr/share/doc/optiplex-now'):
 (pkg/sub).mkdir(parents=True,exist_ok=True)
(pkg/'DEBIAN').chmod(0o755)
shutil.copy2(root/'build/optiplex-desk',pkg/'usr/bin/optiplex-now')
shutil.copy2(root/'build/optiplex-now-backup',pkg/'usr/lib/optiplex-now/optiplex-now-backup')
shutil.copy2(root/'src/open-remote-files.sh',pkg/'usr/lib/optiplex-now/open-remote-files')
(pkg/'usr/lib/optiplex-now/open-remote-files').chmod(0o755)
shutil.copy2(root/'src/open-web-gaming-admin.py',pkg/'usr/lib/optiplex-now/open-web-gaming-admin')
(pkg/'usr/lib/optiplex-now/open-web-gaming-admin').chmod(0o755)
shutil.copy2(root/'src/server-profile.py',pkg/'usr/lib/optiplex-now/server-profile.py')
# Optional user-authenticated OpenSubsonic read/stream transport (inert until used).
shutil.copy2(root/'src/music_subsonic.py',pkg/'usr/lib/optiplex-now/music_subsonic.py')
shutil.copy2(root/'src/music_art_audit.py',pkg/'usr/lib/optiplex-now/music_art_audit.py')
shutil.copy2(root/'src/music_keyring.py',pkg/'usr/lib/optiplex-now/music_keyring.py')
shutil.copy2(root/'src/music_player.py',pkg/'usr/lib/optiplex-now/music_player.py')
shutil.copy2(root/'src/music_http_stream.py',pkg/'usr/lib/optiplex-now/music_http_stream.py')
shutil.copy2(root/'src/music_rest.py',pkg/'usr/lib/optiplex-now/music_rest.py')
shutil.copy2(root/'src/music_device_client.py',pkg/'usr/lib/optiplex-now/music_device_client.py')
# Restricted per-device Games SSH transport; never an ordinary host-admin key.
shutil.copy2(root/'src/owner-games-client.py',pkg/'usr/lib/optiplex-now/owner-games-client.py')
# Shared theme used by main GTK UI and owner/host Python dialogs.
shutil.copy2(root/'src/now-theme.css',pkg/'usr/lib/optiplex-now/now-theme.css')
shutil.copy2(root/'src/now_theme.py',pkg/'usr/lib/optiplex-now/now_theme.py')
shutil.copy2(root/'src/find-servers.py',pkg/'usr/lib/optiplex-now/find-servers.py')
shutil.copy2(root/'src/find-personal-server.py',pkg/'usr/lib/optiplex-now/find-personal-server.py')
shutil.copy2(root/'src/personal-host-client.py',pkg/'usr/lib/optiplex-now/personal-host-client.py')
shutil.copy2(root/'src/personal-wake-client.py',pkg/'usr/lib/optiplex-now/personal-wake-client.py')
shutil.copy2(root/'src/tailscale-status.py',pkg/'usr/lib/optiplex-now/tailscale-status.py')
shutil.copy2(root/'src/tailscale-install.py',pkg/'usr/lib/optiplex-now/tailscale-install.py')
shutil.copy2(root/'src/ssh-authorize.py',pkg/'usr/lib/optiplex-now/ssh-authorize.py')
# Read-only host diagnostics and GTK review; no server installer or privileges.
shutil.copy2(root/'build/now-host-setup',pkg/'usr/lib/optiplex-now/now-host-setup')
(pkg/'usr/lib/optiplex-now/now-host-setup').chmod(0o755)
for host_module in ('host_preflight.py', 'host_plan.py', 'host_services.py', 'host_storage_review.py', 'host_adoption.py', 'host_stage.py', 'host_install.py', 'host_nvidia.py', 'host_games_readiness.py', 'host_dependencies.py', 'host_media_adoption.py', 'media_endpoint.py'):
 shutil.copy2(root/'server'/host_module,pkg/'usr/lib/optiplex-now'/host_module)
shutil.copy2(root/'server/nvidia-driver.Dockerfile', pkg/'usr/lib/optiplex-now/nvidia-driver.Dockerfile')
shutil.copy2(root/'server/LICENSE-nvidia-driver-upstream.txt', pkg/'usr/share/doc/optiplex-now/LICENSE-nvidia-driver-upstream.txt')
shutil.copy2(root/'src/host-media-setup.py', pkg/'usr/lib/optiplex-now/host-media-setup.py')
(pkg/'usr/lib/optiplex-now/host-media-setup.py').chmod(0o755)
(pkg/'usr/lib/optiplex-now/host_media_adoption.py').chmod(0o755)
shutil.copy2(root/'server/host_jellyfin_install.py', pkg/'usr/lib/optiplex-now/host_jellyfin_install.py')
shutil.copy2(root/'src/host-jellyfin-new-ui.py', pkg/'usr/lib/optiplex-now/host-jellyfin-new-ui.py')
(pkg/'usr/lib/optiplex-now/host_jellyfin_install.py').chmod(0o755)
(pkg/'usr/lib/optiplex-now/host-jellyfin-new-ui.py').chmod(0o755)
(pkg/'usr/lib/optiplex-now/host_install.py').chmod(0o755)
(pkg/'usr/lib/optiplex-now/host_dependencies.py').chmod(0o755)
shutil.copy2(root/'build/now-ssh-askpass',pkg/'usr/lib/optiplex-now/now-ssh-askpass')
(pkg/'usr/lib/optiplex-now/now-ssh-askpass').chmod(0o755)
shutil.copy2(root/'src/wolf-pair-client.py',pkg/'usr/lib/optiplex-now/wolf-pair-client.py')
# Inert owner-only Moonlight pairing coordinator (explicit CLI pilot only).
# Never started during install, login, Games launch or service setup.
shutil.copy2(root/'src/moonlight-auto-pair.py',pkg/'usr/lib/optiplex-now/moonlight-auto-pair.py')
(pkg/'usr/lib/optiplex-now/moonlight-auto-pair.py').chmod(0o755)
# Host enrollment and authorization remain explicit owner actions.
# Client-side owner GPU power window, with host-local LACT bridge streamed over
# existing owner-admin SSH. Installing the .deb makes no changes to the host.
for name in ('gpu-power-ui.py', 'gpu_power_host.py', 'cpu-power-ui.py', 'cpu_power_setup.py'):
 shutil.copy2(root/'src'/name, pkg/'usr/lib/optiplex-now'/name)
 (pkg/'usr/lib/optiplex-now'/name).chmod(0o755)
# CPU power helper is shipped inert, installed to a privileged path only
# by the host administrator. No sudoers changes during package installation.
shutil.copy2(root/'server/bruiser-cpu-power',pkg/'usr/lib/optiplex-now/bruiser-cpu-power')
(pkg/'usr/lib/optiplex-now/bruiser-cpu-power').chmod(0o755)
shutil.copy2(root/'server/bruiser-cpu-power.service',pkg/'usr/lib/optiplex-now/bruiser-cpu-power.service')
# Owner-only alpha enrollment: client stage request, local host approval.
# Never install a new host authorized_keys line or grant access on package setup.
for name in ('owner-enroll-client.py', 'owner-enroll-ui.py', 'owner-approvals-ui.py', 'owner-qr.py', 'moonlight-identity-proof.py'):
 shutil.copy2(root/'src'/name, pkg/'usr/lib/optiplex-now'/name)
 (pkg/'usr/lib/optiplex-now'/name).chmod(0o755)
bridge=pkg/'usr/lib/optiplex-now/owner-bridge'
(bridge/'src').mkdir(parents=True,exist_ok=True)
(bridge/'server').mkdir(parents=True,exist_ok=True)
for name in ('owner_access.py','wolf_docker_adapter.py','wolf_socket_adapter.py',
             'wolf-pair-local.py', 'music_subsonic.py'):
 shutil.copy2(root/'src'/name,bridge/'src'/name)
# The same .deb carries the narrow, authenticated host service implementation.
# It is inert until the owner explicitly adopts the packaged handler. After
# adoption, normal package upgrades also upgrade Games/Media/Downloads host code.
for name in ('owner_lobby.py', 'owner_launch.py', 'owner_host_pilot.py'):
 shutil.copy2(root/'src'/name, bridge/'src'/name)
for name in ('owner_games_ssh.py', 'owner_games_request.py', 'owner_downloads_local.py',
             'owner_games_enroll.py', 'owner_music_ssh.py',
             'music_device_provision.py', 'music_device_ledger.py',
             'music_owner_bootstrap.py', 'music_link_existing.py', 'music_household.py',
             'download_inventory.py',
             'download_queue.py', 'download_search.py', 'download_manage.py',
             'download_files.py',
             'download_destinations.py', 'media_endpoint.py'):
 shutil.copy2(root/'server'/name, bridge/'server'/name)
shutil.copy2(root/'src/owner-host-upgrade.py', pkg/'usr/lib/optiplex-now/owner-host-upgrade.py')
(pkg/'usr/lib/optiplex-now/owner-host-upgrade.py').chmod(0o755)
# Optional owner-only Tailscale staging pilot; packaged but NEVER enabled by .deb.
# Disabled-by-default: remote owner confirmation requires an explicit host
# --enable-remote-approval flag and the already-reviewed forced-command broker.
# Packaging never opens a listener, changes authorized_keys or grants Wolf access.
for name in ('owner_enrollment.py','owner_games_enroll.py',
             'tailnet_owner_identity.py','tailnet_enrollment.py','personal_host_controls.py',
             'tailnet_wake_relay.py',
             'owner_qr_approval.py',
             'moonlight_cert_identity.py', 'owner_certificate_attestation.py',
             'tailnet_wolf_review.py','tailnet_wolf_pair.py',
             'tailnet_pair_witness.py','tailnet_wolf_fresh.py'):
 shutil.copy2(root/'server'/name,bridge/'server'/name)
# The package includes the forced-command broker, but installing it never
# changes authorized_keys, grants devices or reconfigures the running host.
# Existing hosts explicitly opt in from NOW Host Setup once.

shutil.copy2(root/'src/media-discover.py',pkg/'usr/lib/optiplex-now/media-discover.py')
# Installed next to all three Downloads clients for ordinary Python imports.
shutil.copy2(root/'src/download_owner_transport.py',pkg/'usr/lib/optiplex-now/download_owner_transport.py')
shutil.copy2(root/'src/download-queue-client.py',pkg/'usr/lib/optiplex-now/download-queue-client.py')
shutil.copy2(root/'src/download-search-client.py',pkg/'usr/lib/optiplex-now/download-search-client.py')
# Ship the reviewed search-provider source and an operator-only migration tool.
# No postinst, no automatic plugin install, no qBittorrent or VPN mutation.
# These artifacts are used only from an explicitly approved host maintenance
# workflow; package installation by itself remains entirely inert.
search_dir=pkg/'usr/share/optiplex-now/search'
search_dir.mkdir(parents=True,exist_ok=True)
shutil.copy2(root/'server/search_plugins/bruiser_apibay.py',
             search_dir/'bruiser_apibay.py')
shutil.copy2(root/'server/search_plugins/bruiser_bitsearch.py',
             search_dir/'bruiser_bitsearch.py')
shutil.copy2(root/'tools/manage_apibay_search.py',
             search_dir/'manage_apibay_search.py')
shutil.copy2(root/'tools/manage_dual_search.py',
             search_dir/'manage_dual_search.py')
shutil.copy2(root/'server/search_plugins/README.md',
             pkg/'usr/share/doc/optiplex-now/search-providers.md')
shutil.copy2(root/'src/download-operations-client.py',pkg/'usr/lib/optiplex-now/download-operations-client.py')
(pkg/'usr/lib/optiplex-now/owner-games-client.py').chmod(0o755)
shutil.copy2(root/'src/restart-streaming.sh',pkg/'usr/lib/optiplex-now/restart-streaming')
shutil.copy2(root/'server/wolf-driver-maintenance.py',pkg/'usr/lib/optiplex-now/wolf-driver-maintenance')
(pkg/'usr/lib/optiplex-now/wolf-driver-maintenance').chmod(0o755)
shutil.copy2(root/'server/moonlightweb-maintenance.py',pkg/'usr/lib/optiplex-now/moonlightweb-maintenance')
(pkg/'usr/lib/optiplex-now/moonlightweb-maintenance').chmod(0o755)
shutil.copy2(root/'src/web-gaming-maintenance.sh',pkg/'usr/lib/optiplex-now/web-gaming-maintenance')
(pkg/'usr/lib/optiplex-now/web-gaming-maintenance').chmod(0o755)
(pkg/'usr/lib/optiplex-now/restart-streaming').chmod(0o755)
(pkg/'usr/bin/optiplex-desk').symlink_to('optiplex-now')
for f in (pkg/'usr/bin/optiplex-now',pkg/'usr/lib/optiplex-now/optiplex-now-backup'): f.chmod(0o755)
try:
 from PIL import Image
 icon=Image.open(root/'assets/optiplex-now.png').convert('RGBA')
 for n in (16,22,24,32,48,64,128,256):
  dest=pkg/f'usr/share/icons/hicolor/{n}x{n}/apps'; dest.mkdir(parents=True,exist_ok=True)
  icon.resize((n,n),Image.Resampling.NEAREST).save(dest/'optiplex-now.png')
 # Tray art is borderless with a genuine alpha channel and enlarged silhouette.
 small=Image.open(root/'assets/optiplex-now-tray.png').convert('RGBA')
 for n in (16,22,24,32,48,64):
  dest=pkg/f'usr/share/icons/hicolor/{n}x{n}/apps'; dest.mkdir(parents=True,exist_ok=True)
  small.resize((n,n),Image.Resampling.NEAREST).save(dest/'optiplex-now-tray.png')
except ImportError as exc:
 raise SystemExit('ERROR: Pillow is required to package all tray icon sizes. Install python3-pil or pip install Pillow.') from exc
(pkg/'usr/share/applications/optiplex-now.desktop').write_text('''[Desktop Entry]
Type=Application
Name=Bruiser
GenericName=Remote server launcher
Comment=Games, video, music and remote control
Exec=/usr/bin/optiplex-now
Icon=optiplex-now
Terminal=false
Categories=Network;Utility;
StartupNotify=true
''')
(pkg/'usr/share/applications/optiplex-desk.desktop').write_text((pkg/'usr/share/applications/optiplex-now.desktop').read_text()+'NoDisplay=true\n')
(pkg/'usr/share/applications/optiplex-now-owner-approvals.desktop').write_text('''[Desktop Entry]
Type=Application
Name=Bruiser Owner Device Approvals (Host)
Comment=Local owner-only approval of paired streaming devices
Exec=/usr/bin/python3 /usr/lib/optiplex-now/owner-approvals-ui.py
Icon=optiplex-now
Terminal=false
Categories=Network;Utility;
StartupNotify=true
''')
shutil.copy2(root/'OFL-1.1.txt',pkg/'usr/share/doc/optiplex-now/OFL-1.1.txt')
(pkg/'DEBIAN/control').write_text(f'''Package: optiplex-now
Replaces: optiplex-desk
Conflicts: optiplex-desk
Provides: optiplex-desk
Version: {version}
Section: utils
Priority: optional
Architecture: amd64
Maintainer: Bruiser <local@localhost>
Depends: python3, python3-gi, gir1.2-secret-1, qrencode, python3-cryptography, gir1.2-gtk-3.0, libc6 (>= 2.34), libgtk-3-0t64 | libgtk-3-0, libfontconfig1, openssh-client, xdg-utils, gvfs-backends, gvfs-fuse, libglib2.0-bin, libssl3t64 | libssl3
Recommends: mpv, gnome-keyring, libayatana-appindicator3-1, flatpak, curl, gvfs-backends, pkexec, libwebkit2gtk-4.1-0
Description: Bruiser remote server launcher
 Native GTK client with native tray quick actions, owner-managed Steam streaming, live hardware info and encrypted backup.
''')
subprocess.run(['dpkg-deb','--build','--root-owner-group',str(pkg),str(out/f'OptiPlex-Now_{version}_amd64.deb')],check=True)
