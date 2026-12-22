"""Keep the managed Games workflow integrated with the compact main-window UI.

This only asserts structural wiring. Real client + host behavior requires the
physical acceptance checklist in issue #154. Not a claim of P0 readiness.
"""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = (ROOT / "src" / "main.c").read_text(encoding="utf-8")
MAKE = (ROOT / "Makefile").read_text(encoding="utf-8")
SETTINGS = (ROOT / "src/ui_settings.c").read_text(encoding="utf-8")
PERSISTENCE = (ROOT / "src/settings_persistence.c").read_text(encoding="utf-8")


class CombinedGamesUITests(unittest.TestCase):
    def test_one_window_navigation_and_managed_games_button(self):
        self.assertIn('GtkWidget*dashboard_tab=button("DASHBOARD","navtab");', SOURCE)
        self.assertIn('now_nav_mark_tab(dashboard_tab,"dashboard");', SOURCE)
        self.assertNotIn('GtkWidget*back=button("‹ DASHBOARD","navback");', SOURCE)
        self.assertIn('gtk_stack_add_named(GTK_STACK(main_pages),settings_view,"settings");', SETTINGS)
        self.assertIn('gtk_stack_add_named(GTK_STACK(main_pages),software_scroll,"software");', SOURCE)
        self.assertIn('GtkWidget*games_page=now_games_page_new(G_CALLBACK(on_play_steam),', SOURCE)
        self.assertIn('G_CALLBACK(open_moonlight_settings),&games_page_status,G_CALLBACK(on_kill_wolf_stream));', SOURCE)
        self.assertIn('if(!stop && !status_only)on_owner_enrollment(NULL,NULL);', SOURCE)
        self.assertIn('src/ui_games.c', MAKE)
        launch = SOURCE.split('static void launch_steam(void){', 1)[1].split('static void on_play_steam', 1)[0]
        self.assertIn('g_task_run_in_thread(task,direct_steam_check);', launch)
        self.assertNotIn('managed_games_begin(', launch)
        self.assertNotIn('steam_client_profile()', launch)
        self.assertNotIn('launch_wolf_app("Steam")', launch)
        self.assertIn('now_games_request_async(helper,action,managed_games.host,', SOURCE)
        self.assertIn('managed_games_open_wolf_ui()', SOURCE)
        self.assertIn('static void managed_games_observed(', SOURCE)
        self.assertIn('managed_games_reconcile_after_exit', SOURCE)

    def test_owner_session_recovery_is_explicit_async_and_has_no_steam_fallback(self):
        self.assertIn('button("RECOVER IDLE GAMES SESSION","setupaction")', SOURCE)
        self.assertIn('(GCallback)on_managed_games_recover', SOURCE)
        self.assertIn('now_games_request_async(helper,"reconcile",managed_games.host,', SOURCE)
        self.assertIn('managed_games_recovery_done', SOURCE)
        self.assertIn('SESSION PRESERVED', SOURCE)
        self.assertIn('PREVIOUS STEAM SESSION NOT SAFE TO RECOVER.', SOURCE)
        self.assertIn('strcmp(action,"reconcile")==0?', SOURCE)
        self.assertNotIn('launch_wolf_app("Steam")', SOURCE)

    def test_direct_steam_detects_paired_client_without_launch_profiles(self):
        launch = SOURCE.split('static void launch_steam(void){', 1)[1].split('static void on_play_steam', 1)[0]
        self.assertIn('direct_steam_checking || direct_steam_process', launch)
        candidates = SOURCE.split('static DirectSteamLaunch *direct_steam_candidates(', 1)[1].split('static void launch_steam', 1)[0]
        self.assertIn('direct_steam_candidates(cfg[0],FALSE)', launch)
        self.assertIn('g_find_program_in_path("moonlight")', candidates)
        self.assertIn('find_appimage()', candidates)
        self.assertIn('direct_steam_add(launch,flatpak,TRUE)', candidates)
        self.assertIn('direct_steam_add(launch,snap,FALSE)', candidates)
        self.assertNotIn('STEAM LAUNCH PROFILE', SOURCE)
        probe = SOURCE.split('static gboolean direct_steam_candidate_has_steam(', 1)[1].split('static void direct_steam_exited', 1)[0]
        self.assertIn('argv[n++]="list"', probe)
        self.assertIn('umask 077; exec', probe)
        self.assertIn('WORKSPACE_UNAVAILABLE', probe)
        self.assertIn('now_run(argv,output,sizeof output,12)==0', probe)
        self.assertIn('strstr(output,"Steam")', probe)
        self.assertIn('argv[n++]="--ensure-workspace"', probe)
        self.assertIn('direct_steam_candidate_has_steam(launch,selected)', probe)
        direct = SOURCE.split('static void direct_steam_ready(', 1)[1].split('static void launch_steam', 1)[0]
        self.assertIn('strcmp(launch->host,cfg[0])', direct)
        self.assertIn('g_subprocess_wait_check_async', direct)
        self.assertIn('argv[n++]="Steam"', direct)
        self.assertNotIn('"Wolf UI"', direct)
        self.assertNotIn('"pair"', direct)
        self.assertNotIn('managed_games_begin(', direct)
        self.assertIn('if(launch->projector){', direct)
        self.assertIn('"QT_QPA_PLATFORM","xcb"', direct)
        self.assertIn('"SDL_VIDEODRIVER","x11"', direct)
        for flag in ('"--resolution","1280x960"', '"--fps","60"', '"--bitrate","60000"',
                     '"--video-codec","H.264"', '"--video-decoder","hardware"',
                     '"--display-mode","borderless"'):
            self.assertIn(flag, direct)

    def test_kill_wolf_stream_reuses_paired_client_and_never_retries_quit(self):
        view = (ROOT / "src/ui_games.c").read_text(encoding="utf-8")
        self.assertIn('gtk_button_new_with_label("END STREAM")', view)
        self.assertIn('g_signal_connect(kill,"clicked",on_kill,NULL)', view)
        worker = SOURCE.split('static void direct_steam_quit(', 1)[1].split('static void direct_steam_quit_done', 1)[0]
        self.assertIn('launch->known_pair?0:direct_steam_find_paired(launch)', worker)
        self.assertIn('argv[n++]="quit";argv[n++]=launch->host', worker)
        self.assertEqual(worker.count('now_run('), 1)
        self.assertIn('now_run(argv,NULL,0,35)', worker)
        self.assertNotIn('docker', worker)
        controller = SOURCE.split('static void on_kill_wolf_stream(', 1)[1].split('static void open_games_settings', 1)[0]
        self.assertIn('direct_steam_candidates(host,TRUE)', controller)
        self.assertIn('gtk_dialog_set_default_response(GTK_DIALOG(dialog),GTK_RESPONSE_CANCEL)', controller)
        self.assertIn('g_task_run_in_thread(task,direct_steam_quit)', controller)
        done = SOURCE.split('static void direct_steam_quit_done(', 1)[1].split('static void on_kill_wolf_stream', 1)[0]
        self.assertIn('HOST STOP NOT INDEPENDENTLY VERIFIED', done)
        self.assertIn('g_subprocess_force_exit(direct_steam_process)', done)
        self.assertIn('!g_strcmp0(launch->host,direct_steam_last_host)', done)

    def test_restricted_transport_compiled_and_tested(self):
        self.assertIn('src/games_flow.c', MAKE)
        self.assertIn('check-games-flow:', MAKE)
        self.assertIn('check-games-flow', (ROOT / ".github/workflows/ci.yml").read_text())
        self.assertTrue((ROOT / "src/owner-games-client.py").exists())
        self.assertTrue((ROOT / "server/owner_games_ssh.py").exists())

    def test_login_tray_toggle_is_only_a_user_setting(self):
        self.assertIn('START MINIMIZED IN SYSTEM TRAY AT LOGIN', SETTINGS)
        self.assertIn('now_desktop_autostart_set(', PERSISTENCE)
        self.assertIn('now_desktop_autostart_get(', SETTINGS)
        self.assertIn('if(!start_in_tray || first_run)gtk_widget_show_all(win);', SOURCE)
        self.assertIn('g_timeout_add(1800,initial_tray_check,NULL);', SOURCE)
        self.assertIn('src/desktop_autostart.c', MAKE)
        self.assertIn('check-desktop-autostart:', MAKE)

    def test_streaming_setup_uses_expandable_single_column(self):
        dialog = SOURCE.split("static void on_games_setup(void*w,void*p){", 1)[1].split("/* COSMIC Files", 1)[0]
        self.assertIn("gtk_window_set_default_size(GTK_WINDOW(d),540,580)", dialog)
        self.assertIn("gtk_box_pack_start(GTK_BOX(area),scroll,TRUE,TRUE,0)", dialog)
        self.assertIn("add(col,games_install,0)", dialog)
        self.assertIn("add(col,pairbutton,0)", dialog)
        self.assertNotIn("GTK_ORIENTATION_HORIZONTAL", dialog)

    def test_no_extra_settings_dialog_on_navigation(self):
        section = SETTINGS.split("GtkWidget *now_settings_build(",1)[1]
        self.assertNotIn('gtk_dialog_new_with_buttons("Bruiser | Settings"',section)
        self.assertIn('g_signal_connect(save,"clicked",callbacks->on_save,form)',section)
        self.assertIn('.on_save=G_CALLBACK(settings_save)',SOURCE)
        self.assertIn('g_signal_connect(cancel,"clicked",callbacks->on_discard,NULL)',section)
        self.assertIn('.on_discard=G_CALLBACK(settings_discard)',SOURCE)


if __name__ == "__main__":
    unittest.main()
