#!/usr/bin/python3
"""Owner-only GPU power window using the authenticated Tailscale host bridge."""
import importlib.util
import http.client
import ipaddress
import json
import math
from pathlib import Path
import sys
import threading

import gi
gi.require_version("Gtk", "3.0")
from gi.repository import GLib, Gtk

def owner_request():
    source = Path(__file__).resolve().with_name("personal-host-client.py")
    spec = importlib.util.spec_from_file_location("personal_host_client", source)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.request
def valid_target(host, user=None):
    try:
        ip = ipaddress.ip_address(host)
    except ValueError:
        return False
    return ip.version == 4 and ip in ipaddress.ip_network("100.64.0.0/10") and str(ip) != "100.100.100.100"


def invoke(host, user, action, value=None, *, request=None):
    if action not in ("status", "set"):
        raise ValueError("Invalid GPU action")
    if action == "set" and (type(value) is not int or not 1 <= value <= 1000):
        raise ValueError("Invalid power limit")
    if action == "status" and value is not None:
        raise ValueError("Unexpected GPU value")
    try:
        request = request or owner_request()
        ip = ipaddress.ip_address(host)
        if ip.version != 4 or ip not in ipaddress.ip_network("100.64.0.0/10") or str(ip) == "100.100.100.100":
            raise ValueError("Tailscale host required")
        output = request(host, "gpu_" + action, watts=value)
        data = json.loads(output)
        if not isinstance(data, dict) or data.get("success") is not True:
            raise ValueError("Invalid GPU response")
        if action == "set":
            if data.get("requested_w") != value:
                raise ValueError("Mismatched GPU power response")
            return data
        if "requested_w" not in data:
            return data
        # The fixed helper records the requested policy, not NVIDIA's
        # unrelated standard power-limit reading. Fetch read-only telemetry.
        watts = data["requested_w"]
        if watts is not None and (type(watts) is not int or not 20 <= watts <= 65):
            raise ValueError("Invalid recorded GPU limit")
        metrics = {}
        try:
            for line in request(host, "metrics", True).splitlines():
                key, sep, val = line.partition("=")
                if sep:
                    metrics[key] = val
        except (OSError, ValueError, http.client.HTTPException):
            pass
        return {"success": True, "gpu": metrics.get("GPU_NAME", "NVIDIA GPU"), "backend": "requested_policy",
                "limit_w": watts, "min_w": 20, "max_w": 65,
                "control_available": True, "draw_w": metrics.get("GPU_DRAW", "—").removesuffix(" W"),
                "temp_c": metrics.get("GPU", "—"), "util_pct": metrics.get("GPU_LOAD", "—").rstrip("%"),
                "clock_mhz": metrics.get("GPU_CLOCK", "—").removesuffix(" MHz"), "pstate": "—"}
    except (OSError, ValueError, RuntimeError, http.client.HTTPException):
        if action == "set":
            raise RuntimeError("Power change not verified. Refresh before retrying.") from None
        raise RuntimeError("GPU control unavailable on the authenticated host.") from None


class PowerWindow:
    def __init__(self, host, user=None):
        self.host, self.user = host, user
        self.busy = False
        self.closed = False
        self.bounds = None
        self.window = Gtk.Window(title="Bruiser | Host GPU")
        self.window.set_default_size(440, 425)
        self.window.connect("destroy", self.on_destroy)
        area = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        area.set_border_width(22)
        self.window.add(area)
        heading = Gtk.Label(label="HOST GPU POWER")
        heading.set_xalign(0)
        area.pack_start(heading, False, False, 0)
        self.status = Gtk.Label(label="Checking GPU power controls…")
        self.status.set_xalign(0)
        self.status.set_line_wrap(True)
        self.status.set_selectable(True)
        area.pack_start(self.status, False, False, 0)
        self.telemetry = Gtk.Label(label="")
        self.telemetry.set_xalign(0)
        self.telemetry.set_line_wrap(True)
        area.pack_start(self.telemetry, False, False, 0)
        self.buttons = Gtk.Box(spacing=6)
        area.pack_start(self.buttons, False, False, 0)
        self.presets = []
        for title in ("POWER SAVER", "BALANCED", "PERFORMANCE"):
            button = Gtk.Button(label=title)
            button.connect("clicked", self.preset_clicked, len(self.presets))
            button.set_sensitive(False)
            self.buttons.pack_start(button, True, True, 0)
            self.presets.append(button)
        self.slider_text = Gtk.Label(label="Custom power limit")
        self.slider_text.set_xalign(0)
        area.pack_start(self.slider_text, False, False, 0)
        self.slider = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 1, 100, 1)
        self.slider.set_digits(0)
        self.slider.set_sensitive(False)
        area.pack_start(self.slider, False, False, 0)
        self.apply = Gtk.Button(label="APPLY CUSTOM LIMIT")
        self.apply.set_sensitive(False)
        self.apply.connect("clicked", self.apply_clicked)
        area.pack_start(self.apply, False, False, 0)
        self.hint = Gtk.Label(label=(
            "Changes affect the host immediately. Requires "
            "owner access over Tailscale. No automatic clock or P-state changes."))
        self.hint.set_xalign(0)
        self.hint.set_line_wrap(True)
        area.pack_start(self.hint, False, False, 0)
        self.window.show_all()
        self.work("status")

    def on_destroy(self, *_args):
        self.closed = True
        Gtk.main_quit()

    def set_busy(self, busy):
        self.busy = busy
        available = self.bounds is not None and not busy
        for button in self.presets:
            button.set_sensitive(available)
        self.slider.set_sensitive(available)
        self.apply.set_sensitive(available)

    def work(self, action, value=None):
        if self.busy:
            return
        self.set_busy(True)
        if action == "set":
            self.status.set_text(f"Applying {value} W…")
        def thread():
            try:
                response = invoke(self.host, self.user, action, value)
                error = None
            except (RuntimeError, ValueError) as exc:
                response, error = None, str(exc)
            GLib.idle_add(self.finished, action, response, error)
        threading.Thread(target=thread, daemon=True).start()

    def finished(self, action, response, error):
        if self.closed:
            return False
        if error:
            # Never leave stale power ranges active after a failed read or an
            # ambiguous write: reopening rechecks the actual driver limit.
            self.bounds = None
            self.status.set_text(error)
            self.set_busy(False)
            return False
        if action == "set":
            self.status.set_text("Power request accepted. Refreshing…")
            self.set_busy(False)
            self.work("status")
            return False
        gpu = response["gpu"]
        limit = response["limit_w"]
        low, high = response.get("min_w"), response.get("max_w")
        cap_text = f"{limit:g} W" if isinstance(limit, (int, float)) else "Unknown"
        cap_label = "Last requested cap" if response.get("backend") == "requested_policy" else "Power cap"
        self.telemetry.set_text(
            f'{gpu}\n{cap_label}: {cap_text}  |  Maximum: {high:g} W\n'
            f'Power draw: {response.get("draw_w")} W  |  '
            f'Temperature: {response.get("temp_c")} °C\n'
            f'Utilization: {response.get("util_pct")} %  |  '
            f'Core clock: {response.get("clock_mhz")} MHz  |  '
            f'P-state: {response.get("pstate")}'
            if high is not None else f'{gpu}\n{cap_label}: {cap_text}')
        if (response.get("control_available") and
                isinstance(low, (int, float)) and isinstance(high, (int, float)) and
                1 <= low < high):
            self.bounds = (int(math.ceil(low)), int(math.floor(high)))
            if self.bounds[0] > self.bounds[1]:
                self.bounds = None
            if self.bounds:
                minimum, maximum = self.bounds
                self.slider.set_range(minimum, maximum)
                self.slider.set_value(max(minimum, min(maximum, round(limit) if limit is not None else maximum)))
                self.status.set_text("Select a preset or an exact cap.")
            else:
                self.status.set_text("Hardware reports no adjustable whole-watt range.")
        else:
            self.bounds = None
            self.status.set_text("Monitoring only: GPU power control unavailable.")
        self.set_busy(False)
        return False

    def preset_clicked(self, _button, index):
        if self.bounds is None:
            return
        minimum, maximum = self.bounds
        # Conservative, deterministic profile values, constrained by GPU limits.
        choices = (35, 45, 65) if (minimum, maximum) == (20, 65) else (minimum, round(minimum + (maximum - minimum) * 0.55), maximum)
        self.work("set", choices[index])

    def apply_clicked(self, _button):
        if self.bounds is not None:
            self.work("set", int(self.slider.get_value()))


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if len(argv) not in (1, 2) or not valid_target(*argv):
        return 2
    Gtk.init([])
    from now_theme import install as install_theme
    install_theme()
    PowerWindow(*argv)
    Gtk.main()
    return 0


if __name__ == "__main__":
    sys.exit(main())

