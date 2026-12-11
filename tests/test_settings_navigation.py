"""Regression checks for compact single-window GTK main navigation.

Native GTK compilation, install smoke tests and physical low-resolution
interaction checks are separate requirements.
"""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = (ROOT / "src/main.c").read_text(encoding="utf-8")
SETTINGS = (ROOT / "src/ui_settings.c").read_text(encoding="utf-8")
SETTINGS_HEADER = (ROOT / "src/ui_settings.h").read_text(encoding="utf-8")


class SettingsNavigationTests(unittest.TestCase):
    def test_settings_reuses_main_stack_and_categories(self):
        section = SETTINGS.split("GtkWidget *now_settings_build(", 1)[1]
        self.assertNotIn('gtk_dialog_new_with_buttons("Bruiser | Settings"', section)
        self.assertIn('gtk_stack_add_named(GTK_STACK(main_pages),settings_view,"settings")', section)
        self.assertIn('GtkWidget*stack=gtk_stack_new();', section)
        for category in ("gaming", "preferences", "connection"):
            self.assertIn(f'settings_page(stack,"{category}")', section)
        self.assertIn('settings_link(pages[k],stack,"‹ BACK TO SETTINGS","home")', section)
        self.assertIn('gtk_stack_set_visible_child_name(GTK_STACK(stack),"home");', section)
        self.assertIn('gtk_widget_show_all(settings_view);', section)

    def test_compact_initial_width_and_independent_scrolling(self):
        self.assertIn('int initial_width=640;', SOURCE)
        self.assertIn('int initial_height=500;', SOURCE)
        self.assertIn('now_ui_state_window_size(&initial_width,&initial_height);', SOURCE)
        self.assertIn('initial_width=MIN(initial_width,MAX(400,workarea.width-64));', SOURCE)
        self.assertIn('initial_height=MIN(initial_height,MAX(340,workarea.height-100));', SOURCE)
        self.assertIn('g_signal_connect(win,"configure-event",G_CALLBACK(on_window_configure),NULL);', SOURCE)
        self.assertIn('gtk_window_set_resizable(GTK_WINDOW(win),TRUE);', SOURCE)
        self.assertIn('gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC)', SETTINGS)
        self.assertIn('gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(settings_view),', SETTINGS)
        self.assertIn('gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(dash_scroll),', SOURCE)

    def test_software_dashboard_info_and_settings_share_one_stack(self):
        self.assertIn('gtk_container_add(GTK_CONTAINER(win),window_root);', SOURCE)
        self.assertIn('gtk_stack_add_named(GTK_STACK(main_pages),dash_scroll,"dashboard");', SOURCE)
        self.assertIn('gtk_stack_add_named(GTK_STACK(main_pages),software_scroll,"software");', SOURCE)
        self.assertIn('gtk_stack_add_named(GTK_STACK(main_pages),info_view,"info");', SOURCE)
        self.assertIn('gtk_stack_add_named(GTK_STACK(main_pages),settings_view,"settings");', SETTINGS)
        self.assertIn('GtkWidget*dashboard_tab=button("DASHBOARD","navtab");', SOURCE)
        self.assertIn('now_nav_mark_tab(dashboard_tab,"dashboard");', SOURCE)
        self.assertNotIn('GtkWidget*back=button("‹ DASHBOARD","navback");', SOURCE)
        self.assertIn('g_signal_connect(main_pages,"notify::visible-child"', SOURCE)
        self.assertNotIn('settings_link(software,main_pages,"‹ DASHBOARD","dashboard")', SOURCE)
        self.assertIn('add(software,grid,0);', SOURCE)
        self.assertNotIn('add(software,extras,0);', SOURCE)
        self.assertIn('gtk_stack_add_named(GTK_STACK(main_pages),games_page,"games");', SOURCE)
        self.assertIn('now_nav_bind_link(other_apps,main_pages,"software");', SETTINGS)
        self.assertIn('now_nav_bind_link(games_tab,main_pages,"games");', SOURCE)
        self.assertIn('g_signal_connect(videos_tab,"clicked",G_CALLBACK(on_videos_tab),NULL);', SOURCE)
        self.assertNotIn('button("SOFTWARE","navtab")', SOURCE)

    def test_assistant_and_subhub_links(self):
        self.assertIn('now_nav_bind_link(assistant_tab,main_pages,"assistant")', SOURCE)
        self.assertLess(SOURCE.index('add(nav,assistant_tab,0)'), SOURCE.index('add(nav,settings_tab,0)'))
        self.assertIn('browser_open("https://ai.monumentrisk.com")', SOURCE)
        self.assertNotIn('gtk_menu_item_new_with_label("Assistant")', SOURCE)
        self.assertIn('if(index==NOW_TRAY_ASSISTANT){assistant_open(NULL,NULL);return;}', SOURCE)
        self.assertIn('mask|=1u<<NOW_TRAY_ASSISTANT;', SOURCE)
        self.assertIn('now_ui_state_assistant_tray_enabled()', SOURCE)
        self.assertIn('G_CALLBACK(subhub_open)', SOURCE)
        self.assertIn('127.0.0.1:17876', SOURCE)
        self.assertIn('StrictHostKeyChecking=yes', SOURCE)
        self.assertIn('gtk_expander_new("BACKUP & MAINTENANCE")', SETTINGS)

    def test_vpn_panel_uses_existing_health_probe_and_browser(self):
        self.assertIn('g_signal_connect(vpn_button,"clicked",G_CALLBACK(on_vpn_settings),NULL)', SOURCE)
        self.assertIn('callbacks->on_vpn_settings', SETTINGS)
        self.assertIn('button("VPN SETTINGS","setupaction")', SETTINGS)
        section = SOURCE.split("static void vpn_account_open(", 1)[1].split("static void on_settings(void*w,void*p){", 1)[0]
        self.assertIn('https://airvpn.org/client/', section)
        self.assertIn('https://airvpn.org/buy/', section)
        self.assertIn('begin_job(0)', section)
        self.assertIn('browser_open((const char*)url)', section)
        self.assertNotIn('docker restart', section)
        self.assertNotIn('sudo', section)
        self.assertIn('not an independent VPN egress or kill-switch test', section)

    def test_settings_save_cancel_and_pair_callbacks_have_valid_lifetimes(self):
        self.assertIn('PairContext server_context, relay_context;', SETTINGS_HEADER)
        self.assertIn('PresetExportContext export_context;', SETTINGS_HEADER)
        self.assertIn('g_object_set_data_full(G_OBJECT(settings_view),"now-settings-form",form,g_free)', SETTINGS)
        self.assertIn('g_signal_connect(save,"clicked",callbacks->on_save,form);', SETTINGS)
        self.assertIn('.on_save=G_CALLBACK(settings_save)', SOURCE)
        self.assertIn('g_signal_connect(cancel,"clicked",callbacks->on_discard,NULL);', SETTINGS)
        self.assertIn('.on_discard=G_CALLBACK(settings_discard)', SOURCE)
        self.assertIn('config_save();', SOURCE)
        self.assertIn('g_timeout_add(200,tray_rebuild_after_settings,NULL);', SOURCE)
        self.assertIn('on_web_gaming_admin', SOURCE)
        self.assertIn('on_web_gaming_settings', SOURCE)
        self.assertIn('on_games_setup_from_settings', SOURCE)
        self.assertIn('if(settings_view)settings_discard(NULL,NULL);', SOURCE)
        self.assertNotIn('gtk_dialog_run(GTK_DIALOG(d));\n if(resp==GTK_RESPONSE_OK)', SOURCE)


if __name__ == "__main__":
    unittest.main()
