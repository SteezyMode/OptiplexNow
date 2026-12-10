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

    def test_exact_existing_label_styling_and_transparent_hit_target(self):
        source = self.source
        self.assertIn('metric_gpu=label("GPU   --","metric");', source)
        self.assertIn('gtk_event_box_set_visible_window(GTK_EVENT_BOX(gpu_hitbox),FALSE)', source)
        self.assertIn('gtk_container_add(GTK_CONTAINER(gpu_hitbox),metric_gpu);', source)
        self.assertIn('gtk_grid_attach(GTK_GRID(metrics),gpu_hitbox,1,0,1,1);', source)
        self.assertIn('g_signal_connect(gpu_hitbox,"button-press-event",', source)
        self.assertNotIn('gtk_grid_attach(GTK_GRID(metrics),metric_gpu,1,0,1,1);', source)
        self.assertIn('"#metric {background:', self.style)

    def test_dashboard_metrics_are_discoverable_shortcuts(self):
        source = self.source
        self.assertIn('dashboard_metric_hover(gpu_hitbox,"Open GPU power controls")', source)
        self.assertIn('dashboard_metric_shortcut(metric_vram,"Open GPU power controls",G_CALLBACK(on_dashboard_gpu_pressed))', source)
        for metric in ("metric_cpu", "metric_ram"):
            self.assertIn(f'dashboard_metric_shortcut({metric},"Open System Info",G_CALLBACK(on_dashboard_info_pressed))', source)
        self.assertIn('gdk_cursor_new_from_name(gdk_window_get_display(event->window),"pointer")', source)
        self.assertIn('gdk_window_set_cursor(event->window,cursor)', source)
        self.assertIn('gtk_widget_set_tooltip_text(target,tip)', source)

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
            r'static gboolean on_dashboard_gpu_pressed\(.*?\n \}\n',
            source, re.S)
        self.assertIsNotNone(callback)
        body = callback.group()
        self.assertIn('event->button!=GDK_BUTTON_PRIMARY', body)
        self.assertIn('if(now_ui_state_gpu_power_enabled())', body)
        self.assertIn('on_gpu_power_settings(NULL,NULL);', body)
        self.assertIn('on_settings(NULL,NULL);', body)
        self.assertIn('"now-settings-stack"', body)
        self.assertIn('"gpu"', body)
        self.assertIn('return TRUE;', body)
        # No raw LACT/SSH access in the dashboard click path.
        self.assertNotIn('ssh', body.lower())
        self.assertNotIn('lactd.sock', body)


if __name__ == "__main__":
    unittest.main()
