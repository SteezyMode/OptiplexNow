"""Contract for the invisible Dashboard GPU shortcut, without live host access."""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]


class DashboardGpuShortcutTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = (ROOT / "src/main.c").read_text(encoding="utf-8")
        cls.style = (ROOT / "src/ui_theme.c").read_text(encoding="utf-8")

    def test_two_native_buttons_keep_four_live_readouts(self):
        source = self.source
        self.assertIn('metric_gpu=label("GPU   --","metric");', source)
        self.assertIn('dashboard_metric_shortcut(metric_cpu,metric_ram,"Open CPU power controls",G_CALLBACK(on_dashboard_info_pressed))', source)
        self.assertIn('dashboard_metric_shortcut(metric_gpu,metric_vram,"Open GPU power controls",G_CALLBACK(on_dashboard_gpu_pressed))', source)
        self.assertIn('gtk_grid_attach(GTK_GRID(metrics),cpu_group,0,0,1,2);', source)
        self.assertIn('gtk_grid_attach(GTK_GRID(metrics),gpu_group,1,0,1,2);', source)
        self.assertIn('GtkWidget *target=gtk_button_new();', source)
        self.assertIn('gtk_widget_set_focus_on_click(target,FALSE);', source)
        self.assertIn('g_signal_connect(target,"clicked",callback,NULL);', source)
        self.assertIn('gtk_box_pack_start(GTK_BOX(pair),top,TRUE,TRUE,0);', source)
        self.assertIn('gtk_box_pack_start(GTK_BOX(pair),bottom,TRUE,TRUE,0);', source)
        self.assertNotIn('gpu_hitbox', source)
        self.assertIn('"#metric {background:', self.style)

    def test_one_matching_orange_outline_per_pair(self):
        self.assertIn('gtk_widget_set_name(target,"metric-group")', self.source)
        self.assertIn('button#metric-group:hover,button#metric-group:focus', self.style)
        self.assertIn('border:1px solid transparent;border-radius:0', self.style)
        self.assertIn('border-color:#c47d65', self.style)
        self.assertIn('#drivecombo button:hover {border-color:#c47d65;}', self.style)
        self.assertIn('gdk_cursor_new_from_name(gdk_window_get_display(event->window),"pointer")', self.source)
        self.assertIn('gdk_window_set_cursor(event->window,cursor)', self.source)
        self.assertIn('gtk_widget_set_tooltip_text(target,tip)', self.source)

    def test_gpu_cap_label_is_explicit_and_consumption_is_not_on_dashboard(self):
        source = self.source
        self.assertIn("  ·  cap %s", source)
        self.assertIn("size='smaller'", source)
        self.assertIn("foreground='#b1b5ad'", source)
        self.assertIn("rise='700'", source)
        self.assertIn('g_markup_escape_text(val,-1)', source)
        self.assertIn('g_markup_escape_text(r->gpu_cap,-1)', source)
        self.assertIn('gtk_label_set_markup(GTK_LABEL(metric_gpu),markup)', source)
        self.assertIn('gtk_label_set_text(GTK_LABEL(metric_gpu),val)', source)
        self.assertNotIn("GPU_DRAW=", source)

    def test_click_routes_without_changing_owner_only_control_boundary(self):
        source = self.source
        callback = re.search(
            r'static void on_dashboard_gpu_pressed\(.*?\n \}\n',
            source, re.S)
        self.assertIsNotNone(callback)
        body = callback.group()
        self.assertIn('if(now_ui_state_gpu_power_enabled())', body)
        self.assertIn('on_gpu_power_settings(NULL,NULL);', body)
        self.assertIn('on_settings(NULL,NULL);', body)
        self.assertIn('"now-settings-stack"', body)
        self.assertIn('"gpu"', body)
        # No raw LACT/SSH access in the dashboard click path.
        self.assertNotIn('ssh', body.lower())
        self.assertNotIn('lactd.sock', body)


if __name__ == "__main__":
    unittest.main()
