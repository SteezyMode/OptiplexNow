#!/usr/bin/python3
"""Owner CPU power window. Calls a separately installed, fixed host helper."""
import ipaddress
import json
import re
import subprocess
import sys
import threading

import gi
gi.require_version("Gtk", "3.0")
from gi.repository import GLib, Gtk
from cpu_power_setup import provision


def valid_target(host, user):
    try:
        ipaddress.ip_address(host)
    except ValueError:
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9.-]{0,252}", host) or ".." in host:
            return False
    return bool(re.fullmatch(r"[a-z_][a-z0-9_-]{0,31}", user, re.I))


def invoke(host, user, value=None, turbo=None):
    if not valid_target(host, user):
        raise ValueError("Invalid owner server")
    command = "sudo -n /usr/local/sbin/bruiser-cpu-power"
    if value is None and turbo is None:
        command += " status"
    elif type(value) is int and 10 <= value <= 350 and type(turbo) is bool:
        command += f" set {value} {int(turbo)}"
    else:
        raise ValueError("Invalid CPU power request")
    result = subprocess.run(
        ["ssh", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=yes",
         "-o", "ConnectTimeout=5", "-o", "ConnectionAttempts=1",
         "-o", "ClearAllForwardings=yes", "-T", "-l", user, host, command],
        stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=12)
    if result.returncode or len(result.stdout) > 8192:
        raise RuntimeError("CPU control unavailable or change unverified. Check owner host helper and permissions.")
    s = json.loads(result.stdout)
    if (not isinstance(s, dict) or s.get("success") is not True
            or type(s.get("min_w")) is not int or type(s.get("max_w")) is not int
            or not 10 <= s["min_w"] < s["max_w"] <= 350
            or type(s.get("turbo")) is not bool
            or not isinstance(s.get("limit_w"), (int, float))):
        raise ValueError("Invalid CPU host response")
    if s.get("api_version") != 2:
        raise RuntimeError("CPU helper upgrade required")
    return s


class PowerWindow:
    def __init__(self, host, user):
        self.host, self.user = host, user
        self.busy = self.closed = self.dirty = self.updating = False
        self.bounds = None
        self.pending = None
        self.setup_attempted = False
        self.window = Gtk.Window(title="Bruiser | Host CPU")
        self.window.set_default_size(440, 425)
        self.window.connect("destroy", self.destroy)
        area = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        area.set_border_width(22)
        self.window.add(area)
        def label(text):
            w = Gtk.Label(label=text)
            w.set_xalign(0)
            w.set_line_wrap(True)
            area.pack_start(w, False, False, 0)
            return w
        label("HOST CPU POWER")
        self.status = label("Checking Intel package power…")
        self.telemetry = label("")
        buttons = Gtk.Box(spacing=6)
        area.pack_start(buttons, False, False, 0)
        self.presets = []
        for i, title in enumerate(("POWER SAVER", "BALANCED", "PERFORMANCE")):
            b = Gtk.Button(label=title)
            b.connect("clicked", self.preset, i)
            buttons.pack_start(b, True, True, 0)
            self.presets.append(b)
        label("Custom sustained power limit (W)")
        self.slider = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 20, 65, 1)
        self.slider.set_digits(0)
        self.slider.connect("value-changed", self.changed)
        area.pack_start(self.slider, False, False, 0)
        self.turbo = Gtk.CheckButton(label="Allow Turbo Boost")
        self.turbo.connect("toggled", self.changed)
        area.pack_start(self.turbo, False, False, 0)
        self.apply = Gtk.Button(label="APPLY CUSTOM LIMIT")
        self.apply.connect("clicked", self.apply_clicked)
        area.pack_start(self.apply, False, False, 0)
        refresh = Gtk.Button(label="REFRESH / DISCARD UNAPPLIED CHANGES")
        refresh.connect("clicked", self.refresh)
        area.pack_start(refresh, False, False, 0)
        label("The CPU manages frequency automatically. Burst limit is managed with the sustained cap. Applied settings are saved for boot restoration when the host service is enabled.")
        self.setup = Gtk.Button(label="ENABLE / REPAIR CPU CONTROLS")
        self.setup.connect("clicked", self.start_setup)
        area.pack_start(self.setup, False, False, 0)
        self.window.show_all()
        self.setup.hide()
        self.work()
        GLib.timeout_add_seconds(3, self.poll)

    def destroy(self, *_):
        self.closed = True
        Gtk.main_quit()

    def changed(self, *_):
        if not self.updating:
            self.dirty = True

    def controls(self):
        active = self.bounds is not None and not self.busy
        for w in self.presets + [self.slider, self.turbo, self.apply]:
            w.set_sensitive(active)

    def poll(self):
        if self.closed:
            return False
        if not self.busy and self.bounds is not None:
            self.work()
        return True

    def refresh(self, *_):
        if not self.busy:
            self.dirty = False
            self.work()

    def start_setup(self, *_):
        if self.busy or self.closed:
            return
        self.setup_attempted = True
        self.busy = True
        self.controls()
        self.setup.hide()
        self.status.set_text("Checking host administrator access…")
        self.setup_worker(None)

    def setup_worker(self, password):
        def run():
            try:
                result, error = provision(self.host, self.user, password), None
            except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as exc:
                result, error = None, str(exc)
            GLib.idle_add(self.setup_finished, result, error)
        threading.Thread(target=run, daemon=True).start()

    def setup_finished(self, result, error):
        if self.closed:
            return False
        if result == "needs_password":
            dialog = Gtk.Dialog(title="Enable host CPU controls", transient_for=self.window,
                                modal=True)
            dialog.add_button("Cancel", Gtk.ResponseType.CANCEL)
            dialog.add_button("Enable", Gtk.ResponseType.OK)
            dialog.set_default_response(Gtk.ResponseType.OK)
            area = dialog.get_content_area()
            label = Gtk.Label(label="One-time administrator password for the OptiPlex. "
                                    "Bruiser will remember the permission, not the password.")
            label.set_line_wrap(True)
            area.pack_start(label, False, False, 8)
            entry = Gtk.Entry()
            entry.set_visibility(False)
            entry.set_activates_default(True)
            area.pack_start(entry, False, False, 8)
            dialog.show_all()
            approved = dialog.run() == Gtk.ResponseType.OK
            password = entry.get_text() if approved else None
            entry.set_text("")
            dialog.destroy()
            if approved and password:
                self.setup_worker(password)
                return False
            error = "CPU setup canceled."
        self.busy = False
        if result == "ready":
            self.status.set_text("Host controls enabled. Reading power settings…")
            self.work()
        else:
            self.status.set_text(error or "Host CPU setup unavailable.")
            self.setup.show()
            self.controls()
        return False

    def preset(self, _, index):
        if self.bounds is None:
            return
        lo, hi = self.bounds
        # For the verified 20–65 W host: 25 / 45 / 65 W.
        w = (min(hi, lo + 5), round((lo + (hi - lo) * 0.55) / 5) * 5, hi)[index]
        self.work(max(lo, min(hi, w)), self.turbo.get_active())

    def apply_clicked(self, *_):
        if self.bounds is not None:
            self.work(int(self.slider.get_value()), self.turbo.get_active())

    def work(self, value=None, turbo=None):
        if self.closed:
            return
        if self.busy:
            if value is not None:
                self.pending = (value, turbo)
            return
        self.busy = True
        # Background telemetry does not disable an in-progress slider gesture.
        if value is not None or self.bounds is None:
            self.controls()
        if value is not None:
            self.status.set_text(f"Applying {value} W…")
        def run():
            try:
                s, error = invoke(self.host, self.user, value, turbo), None
            except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as exc:
                s, error = None, str(exc)
            GLib.idle_add(self.finished, value, s, error)
        threading.Thread(target=run, daemon=True).start()

    def finished(self, value, s, error):
        if self.closed:
            return False
        self.busy = False
        if error:
            self.bounds = None
            self.dirty = False
            self.pending = None
            self.status.set_text(error)
            self.controls()
            self.setup.show()
            if value is None and not self.setup_attempted:
                self.start_setup()
            return False
        self.setup.hide()
        self.bounds = (s["min_w"], s["max_w"])
        self.telemetry.set_text(
            f'{s.get("model", "CPU")}\n'
            f'Power draw: {s.get("draw_w")} W  |  Cap: {s["limit_w"]:g} W\n'
            f'Burst cap: {s.get("burst_w")} W  |  Temp: {s.get("temp_c")} °C\n'
            f'Average reported clock: {s.get("clock_mhz")} MHz  |  '
            f'Turbo: {"On" if s["turbo"] else "Off"}')
        if value is not None:
            self.dirty = False
        if not self.dirty:
            self.updating = True
            self.slider.set_range(*self.bounds)
            self.slider.set_value(s["limit_w"])
            self.turbo.set_active(s["turbo"])
            self.updating = False
        self.status.set_text("Limit confirmed and saved." if value is not None else
                             "Select a preset or an exact cap.")
        self.controls()
        if self.pending is not None:
            pending, self.pending = self.pending, None
            self.work(*pending)
        return False


def main():
    if len(sys.argv) != 3 or not valid_target(*sys.argv[1:]):
        return 2
    Gtk.init([])
    from now_theme import install
    install()
    PowerWindow(*sys.argv[1:])
    Gtk.main()
    return 0


if __name__ == "__main__":
    sys.exit(main())
