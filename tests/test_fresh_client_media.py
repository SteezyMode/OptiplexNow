"""Source-level portability safeguards.

The actual config file read/write and migration behavior is covered by
tests/test_config.c, built and run in CI through make check-config.
"""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = (ROOT / "src" / "main.c").read_text(encoding="utf-8")
CONFIG = (ROOT / "src" / "config.c").read_text(encoding="utf-8")
PERSISTENCE = (ROOT / "src" / "settings_persistence.c").read_text(encoding="utf-8")
SETTINGS = (ROOT / "src" / "ui_settings.c").read_text(encoding="utf-8")
SERVICE_SAVER = (ROOT / "src" / "wizard_services.c").read_text(encoding="utf-8")
WIZARD_VIEW = (ROOT / "src" / "ui_wizard.c").read_text(encoding="utf-8")


class FreshClientMediaTests(unittest.TestCase):
    def test_new_install_does_not_embed_reference_service_domains(self):
        # One explicit household Assistant shortcut is intentional. Other
        # services must still discover their own host or use configured URLs.
        shortcut = 'browser_open("https://ai.monumentrisk.com");'
        self.assertEqual(SOURCE.count(shortcut), 1)
        self.assertNotIn("monumentrisk.com", SOURCE.replace(shortcut, ""))
        self.assertNotIn("monumentrisk.com", CONFIG)
        self.assertIn("now_config_load();", SOURCE)
        self.assertIn('extern int first_run;', (ROOT / "src" / "config.h").read_text())

    def test_services_use_configured_urls(self):
        self.assertIn('"web_gaming_url"', CONFIG)
        self.assertIn('open_web_gaming_path("/settings");', SOURCE)
        self.assertIn('open_web_gaming_path("/?launch=steam");', SOURCE)
        self.assertIn('gtk_entry_set_text(GTK_ENTRY(web_url_entry),values[16]);', SETTINGS)
        self.assertIn('now_settings_build(main_pages,win,&actions,cfg,', SOURCE)
        self.assertIn('copy_value(values[16], draft->web_gaming_url);', PERSISTENCE)
        self.assertIn('now_settings_apply(&draft, cfg);', SOURCE)
        self.assertIn('now_media_open_videos();', SOURCE)
        self.assertIn('now_media_bind(videos_status_message,browser_open,NULL);', SOURCE)
        self.assertIn('now_media_open_videos();', SOURCE)
        self.assertIn('"OPEN VIDEO LIBRARY  ↗","tile"', SOURCE)
        self.assertIn('now_nav_show_page(main_pages,"videos");', SOURCE)
        self.assertNotIn('now_media_open_videos_in_app();', SOURCE)
        self.assertNotIn('videos-tray-target', SOURCE)
        self.assertNotIn('now_tray_videos_open_in_app()', SOURCE)
        self.assertNotIn('now_media_embedded_webview_new(url,cfg[0])', SOURCE)
        self.assertIn('now_media_browser_open(now_media_fallback());', (ROOT / 'src' / 'media_flow.c').read_text())
        # Music now has a first-party browse view; the upstream management UI
        # stays available via the explicit Advanced button.
        self.assertIn('now_music_build(browser_open,on_settings,music_tray_changed)', SOURCE)
        music_ui = (ROOT / 'src' / 'ui_music.c').read_text(encoding='utf-8')
        self.assertIn('view->open_url(cfg[6])', music_ui)
        self.assertIn('g_subprocess_communicate_utf8_async', music_ui)
        # Downloads now opens the authenticated in-window queue, not the legacy URL.
        self.assertIn('now_downloads_open(cfg[0],cfg[1],cfg[7]);', SOURCE)
        self.assertIn('now_nav_show_page(main_pages,"downloads");', SOURCE)
        self.assertNotIn('browser_open(cfg[7]);', SOURCE)
        self.assertNotIn('"Legacy Downloads URL (unused)"', SOURCE)
        self.assertNotIn('snprintf(cfg[7],512,"http://%s:8085"', SOURCE)


    def test_wizard_preserves_advanced_service_overrides(self):
        # Normal onboarding does not require manual URLs and must not clear
        # established owner settings. Importing a validated preset is explicit.
        self.assertIn("if(page==c->view.finish_page)wizard_save(c);", SOURCE)
        self.assertIn("view->finish_page=six;", WIZARD_VIEW)
        self.assertIn("if (preset_loaded)", SERVICE_SAVER)
        self.assertIn('now_wizard_merge_connection(', SOURCE)
        self.assertIn("now_safe_preset_url(urls[i])", SERVICE_SAVER)
        self.assertIn('snprintf(config[5 + i], CONFIG_VALUE_SIZE, "%s", urls[i]);', SERVICE_SAVER)
        self.assertNotIn("now_wizard_store_services(cfg,urls)", SOURCE)
        self.assertNotIn("c->services_page", SOURCE)
        # Low-level URL validation/persistence helper remains independently
        # covered by make check-wizard-services.
        self.assertIn("now_safe_preset_url(urls[i])", SERVICE_SAVER)

    def test_fresh_wizard_offers_separate_owner_approval(self):
        # The existing owner-only authorization window is reachable without
        # leaving the first-run wizard or saving incomplete server settings.
        self.assertIn('wizard_button(view,four,"REQUEST OWNER APPROVAL (PHONE QR)","w_owner_approve",on_action,context);', WIZARD_VIEW)
        self.assertIn('else if(!strcmp(n,"w_owner_approve")){', SOURCE)
        self.assertIn("char *host_copy=g_strdup(host),*user_copy=g_strdup(user);", SOURCE)
        self.assertIn("open_owner_enrollment_for(host_copy,user_copy);", SOURCE)
        self.assertIn("g_free(host_copy);", SOURCE)
        self.assertIn("g_free(user_copy);", SOURCE)
        self.assertIn('gtk_entry_get_text(GTK_ENTRY(c->view.host))', SOURCE)
        self.assertIn('gtk_entry_get_text(GTK_ENTRY(c->view.user))', SOURCE)
        self.assertIn("if(!now_valid_host(host)||!now_valid_user(user))", SOURCE)
        self.assertIn('"/usr/lib/optiplex-now/owner-enroll-ui.py"', SOURCE)
        self.assertNotIn("no-SSH client enrollment is not yet implemented", SOURCE)
        self.assertIn("Requests never authorize themselves.", WIZARD_VIEW)
        self.assertIn('"Bruiser Setup: Tailscale"', WIZARD_VIEW)
        self.assertIn('"Bruiser Setup: Server"', WIZARD_VIEW)
        self.assertIn('"Bruiser Setup: Games"', WIZARD_VIEW)
        self.assertIn('"Bruiser Setup: Finish"', WIZARD_VIEW)
        # Both older Games settings users and new clients use one launcher.
        self.assertIn("open_owner_enrollment_for(cfg[0],cfg[1]);", SOURCE)
        self.assertIn('if(page==c->view.finish_page)wizard_save(c);', SOURCE)

    def test_first_run_finish_does_not_claim_host_access(self):
        self.assertIn('NEXT: VERIFY DEVICE ACCESS', WIZARD_VIEW)
        self.assertNotIn('CONNECTION SETTINGS SAVED', WIZARD_VIEW)
        self.assertIn('Saving a server address does not prove device authorization.', WIZARD_VIEW)
        self.assertIn('do not assume Games or Downloads works until the host verifies it.', WIZARD_VIEW)
        self.assertIn('SERVER LINUX ACCOUNT (OWNER ALPHA)', WIZARD_VIEW)
        self.assertIn('This does not grant ', WIZARD_VIEW)
        self.assertIn('ordinary SSH or server permissions.', WIZARD_VIEW)
        self.assertIn('REQUEST OWNER APPROVAL (PHONE QR)', WIZARD_VIEW)
        # No new credential or host operation is triggered by Finish.
        self.assertIn('if(page==c->view.finish_page)wizard_save(c);', SOURCE)
        self.assertNotIn('wizard_button(c,six,', SOURCE)

    def test_wolf_pairing_search_is_bounded_and_owner_approved(self):
        # Structural guards: full behavior still requires physical GTK tests.
        self.assertIn("state->auto_refresh_id = g_timeout_add_seconds(3,", SOURCE)
        self.assertIn("3 * 60 * G_USEC_PER_SEC", SOURCE)
        self.assertIn('wolf_ui_start(state, "pending-text", NULL);', SOURCE)
        self.assertIn("wolf_ui_start(state, \"pair\", payload);", SOURCE)
        self.assertIn("g_source_remove(state->auto_refresh_id);", SOURCE)
        self.assertIn("GTK_IS_WINDOW(toplevel)", SOURCE)
        self.assertIn('"CONNECT TO GAME HOST","setupaction"', SOURCE)



if __name__ == "__main__":
    unittest.main()
