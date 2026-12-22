"""Regression contract: Downloads page and tray must not rebuild WebKit per visit.

Physical GTK/WebKit session continuity still needs a MacBook acceptance pass.
"""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
FLOW = (ROOT / "src/downloads_flow.c").read_text(encoding="utf-8")
TRAY = (ROOT / "src/tray_actions.c").read_text(encoding="utf-8")
SHELL = (ROOT / "src/main.c").read_text(encoding="utf-8")
WIZARD = (ROOT / "src/wizard_services.c").read_text(encoding="utf-8")
WIZARD_VIEW = (ROOT / "src/ui_wizard.c").read_text(encoding="utf-8")
SETTINGS = (ROOT / "src/ui_settings.c").read_text(encoding="utf-8")

class DownloadsNavigationContract(unittest.TestCase):
    def test_view_reused_when_owner_and_override_unchanged(self):
        opening = FLOW.split("void now_downloads_open(", 1)[1].split(
            "GtkWidget *now_downloads_page(", 1)[0]
        self.assertIn("g_strcmp0(last_host,host)==0", opening)
        self.assertIn("g_strcmp0(last_user,user)==0", opening)
        self.assertIn("g_strcmp0(last_override,webui_url)==0", opening)
        self.assertIn("if(same && webview && loaded_url", opening)
        self.assertIn("show_queue(NULL,NULL);", opening)
        self.assertIn("if(!same){", opening)
        self.assertIn("gtk_container_remove(GTK_CONTAINER(view_holder),webview);", opening)
        self.assertIn("if(same && running)return;", opening)
        self.assertIn("now_downloads_refresh(host,user);", opening)

    def test_tray_navigates_to_app_downloads_page(self):
        self.assertIn("} else if (action == 2 || action == 4) {", TRAY)
        self.assertIn("handlers->show_window(context);", TRAY)
        self.assertIn("handlers->launch_service(context, action);", TRAY)
        self.assertIn("else if(n==4)launch_torrents();", SHELL)
        self.assertIn("static void launch_torrents(void){open_downloads_page();}", SHELL)
        self.assertIn('now_nav_show_page(main_pages,"downloads");', SHELL)

    def test_dashboard_is_explicitly_selected_after_pages_become_visible(self):
        # Downloads is shown during stack creation. If Dashboard is only the
        # implicit default, GTK may leave Downloads as the visible child.
        startup = SHELL.split(" reflow(initial_width);", 1)[1].split(
            " /* Initialize the tray", 1)[0]
        self.assertIn("gtk_widget_show_all(downloads_page);", SHELL)
        self.assertIn("gtk_widget_show_all(dash_scroll);", startup)
        self.assertIn("gtk_widget_show_all(software_scroll);", startup)
        self.assertIn('now_nav_show_page(main_pages,first_run?"dashboard":now_ui_state_start_page());', startup)
        self.assertLess(startup.index("gtk_widget_show_all(dash_scroll);"),
                        startup.index('now_nav_show_page(main_pages,'))
        self.assertNotIn('if(strcmp(start,"dashboard")!=0)', startup)

    def test_beta_defers_downloads_startup_without_disabling_navigation(self):
        # Earlier beta settings may contain start_page=downloads. The
        # state loader normalizes that to Dashboard and Settings does not
        # advertise an unsupported Downloads startup option.
        STATE = (ROOT / "src/ui_state.c").read_text(encoding="utf-8")
        self.assertIn('start_page="dashboard"', STATE)
        self.assertIn('!strcmp(page,"games")', STATE)
        self.assertNotIn('!strcmp(page,"downloads")', STATE)
        self.assertNotIn('gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(startup_choice),"downloads","Downloads");', SETTINGS)
        self.assertNotIn("startup_downloads_mapped", SHELL)
        self.assertIn('now_downloads_open(cfg[0],cfg[1],cfg[7]);', SHELL)
        self.assertIn('g_signal_connect(downloads_tab,"clicked",G_CALLBACK(on_downloads_tab),NULL);', SHELL)

    def test_native_queue_is_primary_and_webui_is_in_page_advanced_only(self):
        self.assertIn('gtk_button_new_with_label("REFRESH")', FLOW)
        self.assertIn('gtk_button_new_with_label("ADVANCED · VUETORRENT")', FLOW)
        self.assertIn('gtk_button_new_with_label("BACK TO QUEUE")', FLOW)
        self.assertIn('now_downloads_queue_view_new()', FLOW)
        self.assertIn('gtk_stack_add_named(GTK_STACK(downloads_subtabs),transfers,"transfers")', FLOW)
        self.assertIn('gtk_stack_add_named(GTK_STACK(downloads_subtabs),search,"search")', FLOW)
        self.assertIn('g_timeout_add_seconds(3,refresh_visible_transfers,NULL)', FLOW)
        self.assertIn('on_transfer_action', FLOW)
        self.assertIn('gtk_link_button_new_with_label(', FLOW)
        self.assertIn('now_downloads_queue_view_update(queue_view', FLOW)
        self.assertIn('"/usr/bin/python3",helper,host,user,"--native"', FLOW)
        self.assertIn('now_downloads_webview_new(approved_web_url,last_host)', FLOW)
        self.assertIn('gtk_widget_set_sensitive(advanced_button,approved_web_url!=NULL)', FLOW)
        self.assertNotIn("now_downloads_webview_new(target,job->host)", FLOW)
        self.assertIn('gtk_stack_set_visible_child_name(GTK_STACK(queue_stack),"queue")', FLOW)
        self.assertIn('gtk_stack_set_visible_child_name(GTK_STACK(queue_stack),"web")', FLOW)

    def test_projector_downloads_page_scroll_and_safe_picker_reveal(self):
        picker=(ROOT/"src/downloads_destination_view.c").read_text()
        transfers=(ROOT/"src/downloads_queue_view.c").read_text()
        self.assertIn("downloads_scroll=gtk_scrolled_window_new(NULL,NULL)",FLOW)
        self.assertIn("GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC",FLOW)
        self.assertIn("gtk_container_add(GTK_CONTAINER(downloads_scroll),downloads_content)",FLOW)
        self.assertIn('gtk_stack_add_named(GTK_STACK(queue_stack),downloads_scroll,"queue")',FLOW)
        self.assertIn('gtk_stack_add_named(GTK_STACK(queue_stack),web_page,"web")',FLOW)
        self.assertIn("gtk_stack_set_vhomogeneous(GTK_STACK(downloads_subtabs),FALSE)",FLOW)
        self.assertIn("reveal_destination",FLOW)
        self.assertIn("destination_allocated",FLOW)
        self.assertIn("gtk_widget_set_size_request(s->folder_scroll,-1,275)",picker)
        self.assertIn("gtk_search_entry_new()",picker)
        self.assertIn("filter_folder_buttons",picker)
        self.assertIn('gtk_button_new_with_label("Add Torrent")',picker)
        self.assertLess(picker.index("gtk_box_pack_start(GTK_BOX(s->browser_area),s->folder_scroll"),
                        picker.index("gtk_box_pack_end(GTK_BOX(footer),s->add"))
        self.assertIn("gtk_menu_popup_at_pointer",transfers)
        self.assertNotIn("gtk_expander_new",transfers)
        self.assertIn('"remove","remove_delete"',transfers)
        self.assertIn('"View files"',transfers)
        self.assertIn("DELETE TORRENT AND FILES",transfers)

    def test_downloads_selection_uses_verified_host_mounts_not_sftp_uri(self):
        picker=(ROOT/"src/downloads_destination_view.c").read_text()
        host=(ROOT/"server/download_destinations.py").read_text()
        ops=(ROOT/"src/download-operations-client.py").read_text()
        request=(ROOT/"server/owner_games_request.py").read_text()
        # The GTK SFTP picker rejected valid server folders when mount aliases
        # or username URI formatting differed. Reuse approved mount browser.
        self.assertNotIn("gtk_file_chooser_dialog_new(",picker)
        self.assertNotIn("native_uri_host_path(",picker)
        self.assertIn("start(s,'r');",picker)
        self.assertIn("start(s,'b');",picker)
        self.assertIn("start(s,'a');",picker)
        self.assertIn("read_response(s,job->action,out)",picker)
        self.assertIn("approved OptiPlex",picker)
        # Keep broker's existing addpath compatibility for old clients.
        self.assertIn("def add_magnet_host_path(",host)
        self.assertIn("add_magnet_host_path(request",request)
        self.assertIn('"addpath":"downloads_add_path"',ops)
        self.assertIn("now_downloads_destination_view_select(destination_view,magnet)",FLOW)
        callback=FLOW.split("static void on_search_result(",1)[1].split(
                         "static void on_download_submitted(",1)[0]
        self.assertIn('"destination"',callback)
        self.assertIn("picker_scroll_pending=TRUE",callback)

    def test_one_bounded_readonly_retry_after_transient_first_open_failure(self):
        self.assertIn("static gboolean reconnect_once(gpointer unused)", FLOW)
        self.assertIn("g_timeout_add_seconds(4,reconnect_once,NULL)", FLOW)
        self.assertIn("!reconnect_used && !reconnect_source", FLOW)
        self.assertIn("reconnect_used=TRUE;", FLOW)
        self.assertIn("if(reconnect_source){g_source_remove(reconnect_source);reconnect_source=0;}", FLOW)
        self.assertIn("gtk_widget_get_mapped(queue_stack)", FLOW)
        # Recovery must reuse the fixed read-only queue helper, not start a
        # Steam or download mutation or circumvent owner authorization.
        cb = FLOW.split("static gboolean reconnect_once(", 1)[1].split(
            "/* Downloads access is checked by the helper/host", 1)[0]
        self.assertIn("now_downloads_open(last_host,last_user,last_override);", cb)
        self.assertNotIn("ssh-copy-id", FLOW)
        self.assertNotIn("games_start", cb)

    def test_downloads_does_not_gate_own_service_on_games_key(self):
        # The OptiPlex host itself has no reason to pair as its own Wolf client.
        # Owner access is decided inside the installed broker/transport, never
        # by GTK's check for a Games key that may not exist on the host.
        first = FLOW.split("void now_downloads_refresh(", 1)[1].split(
            "static void refresh_visible_transfers(", 1)[0]
        opening = FLOW.split("void now_downloads_open(", 1)[1].split(
            "typedef struct {", 1)[0]
        self.assertNotIn("owner_device_key_exists", FLOW)
        self.assertIn("g_subprocess_newv(argv", first)
        self.assertIn("gboolean target_ready=now_valid_host(host)", opening)
        self.assertIn("search_ready=target_ready &&", opening)
        self.assertIn("picker_ready=target_ready &&", opening)
        self.assertIn("DOWNLOADS NOT AVAILABLE", FLOW)
        transport = (ROOT / "src/download_owner_transport.py").read_text(encoding="utf-8")
        self.assertIn("def is_local_owner_target(", transport)
        self.assertIn("return restricted_ssh_argv(host, user, key)", transport)
        for name in ("download-operations-client.py", "download-queue-client.py",
                     "download-search-client.py"):
            helper = (ROOT / "src" / name).read_text(encoding="utf-8")
            self.assertIn("is_local_owner_target(host,user)", helper)
            self.assertIn("downloads_transport_argv(host,user,KEY)", helper)

    def test_wizard_does_not_misrepresent_owner_access_as_game_pairing(self):
        wizard = WIZARD_VIEW.split("GtkWidget *now_wizard_view_build(", 1)[1]
        self.assertNotIn('"w_pair"', wizard)
        self.assertIn('"w_owner_approve"', wizard)
        self.assertIn("Two separate approvals: first pair Moonlight with Wolf", wizard)
        self.assertIn("Bruiser owner access for managed Games and Downloads", wizard)
        self.assertIn("Requests never authorize themselves.", wizard)
        self.assertNotIn("no-SSH client enrollment is not yet implemented.", wizard)
        self.assertIn("APPROVE THIS DEVICE (OWNER QR)", SHELL)
        self.assertIn("NEXT: VERIFY DEVICE ACCESS", WIZARD_VIEW)
        self.assertNotIn("CONNECTION SETTINGS SAVED", SHELL)
        self.assertIn("GAMES ACCESS UNVERIFIED. CHECK OWNER DEVICE APPROVAL OR HOST STATUS", SHELL)
        self.assertNotIn('add(six,label("READY","modalheading"),0);', WIZARD_VIEW)

    def test_unenrolled_games_button_opens_setup_but_no_stop_or_status_side_effect(self):
        # The normal wizard is not a privilege grant. A newly paired
        # device must get a reachable setup path from the Games tile,
        # without falling back to the direct Wolf Steam app or attempting SSH.
        guarded = SHELL.split("static void managed_games_begin(", 1)[1].split(
            "static void on_managed_games_stop(", 1)[0]
        self.assertIn('MANAGED GAMES REQUIRES RESTRICTED OWNER ACCESS', guarded)
        self.assertIn("if(!stop && !status_only)on_owner_enrollment(NULL,NULL);", guarded)
        self.assertLess(guarded.index("if(!has_key){"),
                        guarded.index("managed_games.running=TRUE"))
        self.assertIn("APPROVE THIS DEVICE (OWNER QR)", SHELL)

    def test_normal_wizard_never_offers_unrestricted_admin_ssh(self):
        wizard = WIZARD_VIEW.split("GtkWidget *now_wizard_view_build(", 1)[1]
        self.assertNotIn('"w_pair"', wizard)
        self.assertNotIn('"w_relay"', wizard)
        self.assertNotIn('"AUTHORIZE SSH KEY"', wizard)
        self.assertNotIn('"AUTHORIZE RELAY KEY"', wizard)
        self.assertNotIn('"SECURE ACCESS"', wizard)
        self.assertIn("AUTHORIZE OWNER ADMIN SSH KEY", SETTINGS)
        self.assertIn("AUTHORIZE WAKE RELAY SSH KEY", SETTINGS)
        self.assertIn("gtk_grid_attach(GTK_GRID(advanced_grid),admin_ssh,0,8,2,1);", SETTINGS)
        self.assertIn("c->staged,c->preset_loaded", SHELL)
        self.assertIn("host, user, staged[2], staged[3], staged[4]", WIZARD)
        self.assertIn("ADVANCED OWNER ADMINISTRATION ONLY.", SHELL)

    def test_normal_wizard_has_no_manual_service_url_page(self):
        wizard = WIZARD_VIEW.split("GtkWidget *now_wizard_view_build(", 1)[1]
        self.assertNotIn('"SERVICES"', wizard)
        self.assertNotIn('"VIDEOS URL"', wizard)
        self.assertNotIn('"MUSIC URL"', wizard)
        self.assertNotIn('"DOWNLOADS URL"', wizard)
        self.assertNotIn("service_inputs", wizard)
        self.assertNotIn("now_service_probe_start", SHELL)
        self.assertIn("Videos URL (override)", SETTINGS)
        self.assertIn("Music URL (optional)", SETTINGS)
        self.assertIn("Downloads URL (override)", SETTINGS)
        self.assertIn("GtkWidget*dest=i==0?gt:advanced_grid;", SETTINGS)
        # A fresh setup must never wipe old or imported service settings.
        self.assertIn("if (preset_loaded)", WIZARD)
        self.assertIn('snprintf(config[5 + i], CONFIG_VALUE_SIZE, "%s", urls[i]);', WIZARD)
        self.assertIn("now_media_open_videos();", SHELL)
        self.assertIn("now_downloads_open(cfg[0],cfg[1],cfg[7]);", SHELL)

    def test_does_not_repeat_owner_approval_or_leak_password(self):
        self.assertIn("if(same && webview && loaded_url", FLOW)
        self.assertNotIn("password=", FLOW.lower())
        self.assertNotIn("auth.cookie", FLOW.lower())

if __name__ == "__main__":
    unittest.main()
