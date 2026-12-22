#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <ctype.h>
#include <signal.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/file.h>
#include <sys/types.h>
#include <time.h>
#include <sys/random.h>
#include <pthread.h>
#include <limits.h>
#include <dirent.h>
#include <dlfcn.h>
#include <netdb.h>
#include <ifaddrs.h>
#include <sys/socket.h>
#include <poll.h>
#include "process.h"
#include "presets.h"
#include "config.h"
#include "wolf_pairing.h"
#include "wolf_transport.h"
#include "games_flow.h"
#include "media_flow.h"
#include "downloads_webview.h"
#include "downloads_flow.h"
#include "ui_navigation.h"
#include "ui_theme.h"
#include "ui_games.h"
#include "ui_music.h"
#include "ui_settings.h"
#include "ui_wizard.h"
#include "ui_state.h"
#include "desktop_autostart.h"
#include "tailscale_async.h"
#include "wizard_network.h"
#include "wizard_services.h"
#include "tailscale_install.h"
#include "ssh_authorize.h"
#include "host_metrics.h"
#include "host_job_target.h"
#include "backup_async.h"
#include "tray_prefs.h"
#include "tray_actions.h"
#include "tray_menu_lifetime.h"
#include "moonlight_install.h"
#include "instance_lock.h"
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <fontconfig/fontconfig.h>

/* Use StatusNotifierItem via Ayatana AppIndicator when the desktop exposes
 * a watcher. Fall back to the XEmbed-compatible GTK3 status icon otherwise.
 * The pinned XFCE panel launcher is separate from the notification area. */

extern const unsigned char _binary_inter_ttf_start[], _binary_inter_ttf_end[];
extern const unsigned char _binary_limelight_ttf_start[], _binary_limelight_ttf_end[];

#define BASE ""

static void *tray_icon = NULL;
static void *indicator_library = NULL, *app_indicator = NULL;
static void (*app_indicator_set_status_fn)(void*,int) = NULL;
static void (*app_indicator_set_menu_fn)(void*,void*) = NULL;
static int using_status_notifier = 0;
static int tray_available = 0;

/* Gio is used only to detect whether a desktop is hosting a
 * StatusNotifierWatcher, avoiding a hidden process with no usable tray. */
static int status_notifier_watcher_present(void){
 GError *error=NULL;
 GDBusConnection *bus=g_bus_get_sync(G_BUS_TYPE_SESSION,NULL,&error);
 if(error){g_error_free(error);error=NULL;}
 if(!bus)return 0;
 GVariant *res=g_dbus_connection_call_sync(bus,"org.freedesktop.DBus","/org/freedesktop/DBus",
   "org.freedesktop.DBus","NameHasOwner",g_variant_new("(s)","org.kde.StatusNotifierWatcher"),
   NULL,0,1500,NULL,&error);
 int found=0;
 if(res){g_variant_get(res,"(b)",&found);g_variant_unref(res);}
 if(error)g_error_free(error);
 g_object_unref(bus);
 return found;
}

static GtkWidget *tray_menu = NULL;
/* One main GTK window: the dashboard, Software, Settings, and Info pages. */
static GtkWidget *main_pages = NULL, *settings_view = NULL, *info_view = NULL;
static GtkWidget *games_page_status = NULL;
static GtkWidget *videos_status=NULL;
static int tray_restoring = 0;
static guint geometry_save_timer=0;
static GtkWidget *win,*indicator,*status_detail,*footer,*grid,*power_grid,*tailscale_label,*games_notice,*games_state,*games_install;
static GtkWidget *model_heading=NULL;
static GtkWidget *metric_cpu,*metric_gpu,*metric_ram,*metric_vram,*metric_network,*metric_vpn,*metric_wolf,*metric_wolf_sessions,*metric_free,*drive_combo;
static GtkWidget *spec_values[8]={0},*spec_status=NULL;
static GtkWidget *vpn_details=NULL;
static int specs_inflight=0, wolf_inflight=0;
static GtkWidget *wizard_wolf_label=NULL;
static GtkWidget *active_setup_wizard=NULL;
static char wolf_probe_host[512];
#define MAX_DRIVES NOW_HOST_MAX_DRIVES
/* Mount points reported by the server, not client-side disks. */
typedef NowHostDrive Drive;
static Drive visible_drives[MAX_DRIVES];
static int visible_drive_count=0,drive_combo_updating=0;
static void on_drive_changed(void*,void*);
static char appimage_found[PATH_MAX];
static void tray_build_menu(void);
/* Defer menu replacement until the Settings activation has unwound. */
static gboolean tray_rebuild_after_settings(gpointer unused){(void)unused;tray_build_menu();return G_SOURCE_REMOVE;}
static void say(const char *s);
static int flatpak_has(const char *id);
static void on_games_setup(void*w,void*p);
static void on_owner_enrollment(GtkWidget*w,gpointer data);
static void on_wizard(void*w,void*p);
static gboolean first_setup(void *unused);
static void open_downloads_page(void);
static void on_settings(void*w,void*p);
static void open_games_settings(GtkWidget*w,gpointer data);
static void on_videos_tab(GtkWidget*w,gpointer data);
static void on_music_tab(GtkWidget*w,gpointer data);
static void tray_show_window(void);
static void videos_status_message(const char *message);
static void on_system_info(void*w,void*p);
static void settings_discard(GtkWidget*w,gpointer unused);
static GtkWidget *tiles[9],*powers[3];
static int last_columns=0, last_power_columns=0, status_inflight=0, power_inflight=0;
#define ALL_SERVICES_MASK 255u
#define NEW_INSTALL_FEATURED_MASK 207u
static const char *current_model(void){
 return *cfg[12] && !strcmp(cfg[11],cfg[0]) ? cfg[12] : "Server";
}
static void update_model_heading(void){
 if(model_heading)gtk_label_set_text(GTK_LABEL(model_heading),current_model());
}

static void safe_copy(char *dest, size_t cap, const char *src) { snprintf(dest,cap,"%s",src?src:""); }
static void mkdir_safe(const char *p) { mkdir(p,0700); }
/* Tray and featured selection are independent bitmasks. */
static unsigned tray_button_mask(void)
{
    return now_tray_parse_mask(cfg[TRAY_MASK_SETTING]);
}
static unsigned featured_mask(void){
 char *end=NULL;errno=0;
 unsigned long value=strtoul(cfg[FEATURED_MASK_SETTING],&end,10);
 if(errno||end==cfg[FEATURED_MASK_SETTING]||*end||value>ALL_SERVICES_MASK)
   return EXISTING_INSTALL_FEATURED_MASK;
 return (unsigned)value;
}
static int config_save(void)
{
    update_model_heading();
    if (!now_config_save()) {
        fprintf(stderr, "Unable to save Bruiser configuration\n");
        return 0;
    }
    return 1;
}
static void preset_alert(void*parent,const char*title,const char*msg){
 GtkWidget*d=gtk_dialog_new_with_buttons(title,GTK_WINDOW(parent),1,"OK",GTK_RESPONSE_OK,NULL);
 GtkWidget*area=gtk_dialog_get_content_area(GTK_DIALOG(d));GtkWidget*b=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);
 gtk_container_set_border_width(GTK_CONTAINER(b),16);gtk_container_add(GTK_CONTAINER(area),b);
 GtkWidget*l=gtk_label_new(msg);gtk_label_set_line_wrap(GTK_LABEL(l),1);gtk_container_add(GTK_CONTAINER(b),l);
 gtk_widget_show_all(d);gtk_dialog_run(GTK_DIALOG(d));gtk_widget_destroy(d);
}
static int preset_pick(char*out,size_t n,void*parent,int save){
 GtkWidget*d=gtk_file_chooser_dialog_new(save?"Export My Bruiser":"Import My Bruiser",GTK_WINDOW(parent),save?1:0,
      "CANCEL",GTK_RESPONSE_CANCEL,save?"SAVE":"OPEN",GTK_RESPONSE_OK,NULL);
 const char*home=getenv("HOME"); if(home&&*home)gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(d),home);
 if(save){
   gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(d),"My-Bruiser.onp");
   gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(d),1);
 }
 int ok=0; if(gtk_dialog_run(GTK_DIALOG(d))==GTK_RESPONSE_OK){
  char*path=gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d));
  if(path){safe_copy(out,n,path);ok=1;g_free(path);}
 }
 gtk_widget_destroy(d);return ok;
}
/* Prefer a user's existing Moonlight AppImage. No installation is needed. */
static const char *find_appimage(void) {
 if(*cfg[9] && access(cfg[9],X_OK)==0) return cfg[9];
 if(*appimage_found && access(appimage_found,X_OK)==0) return appimage_found;
 const char *home=getenv("HOME");if(!home)return NULL;
 const char *dirs[]={"Applications","AppImages","Downloads","Desktop",".local/bin","bin","",NULL};
 for(int i=0;dirs[i];i++){
  char dir[PATH_MAX];snprintf(dir,sizeof dir,"%s/%s",home,dirs[i]);
  DIR *d=opendir(dir);if(!d)continue;
  struct dirent *e;
  while((e=readdir(d))){
   const char *n=e->d_name;size_t len=strlen(n);
   if(!strcasestr(n,"moonlight") || len<9 || strcasecmp(n+len-9,".AppImage"))continue;
   char path[PATH_MAX];if(snprintf(path,sizeof path,"%s/%s",dir,n)>=(int)sizeof path)continue;
   struct stat st;
   if(stat(path,&st)==0 && S_ISREG(st.st_mode) && access(path,X_OK)==0){
    safe_copy(appimage_found,sizeof appimage_found,path);closedir(d);return appimage_found;
   }
  }
  closedir(d);
 }
 return NULL;
}
static int moonlight_mode(void) {
 if(find_appimage())return 1;
 if(now_program_exists("moonlight"))return 2;
 if(flatpak_has("com.moonlight_stream.Moonlight"))return 3;
 return 0;
}
static const char* moonlight_mode_name(void) {
 const char *names[]={"MOONLIGHT NOT FOUND","MOONLIGHT APPIMAGE READY","MOONLIGHT INSTALLED","MOONLIGHT FLATPAK READY"};
 return names[moonlight_mode()];
}
static void choose_appimage(void) {
 GtkWidget*d=gtk_file_chooser_dialog_new("Choose Moonlight AppImage",GTK_WINDOW(win),0,"CANCEL",GTK_RESPONSE_CANCEL,"USE THIS FILE",GTK_RESPONSE_OK,NULL);
 if(gtk_dialog_run(GTK_DIALOG(d))==GTK_RESPONSE_OK){
  char *path=gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d));
  if(path){
   if(access(path,X_OK)==0){safe_copy(cfg[9],512,path);appimage_found[0]=0;config_save();say("MOONLIGHT APPIMAGE SELECTED");}
   else say("APPIMAGE NOT EXECUTABLE. ENABLE EXECUTE PERMISSION FIRST");
   g_free(path);
  }
 }
 gtk_widget_destroy(d);
}
static int flatpak_has(const char *id) {
 if(!now_program_exists("flatpak"))return 0;
 char out[128];char*args[]={"flatpak","info","--show-ref",(char*)id,NULL};return now_run(args,out,sizeof(out),3)==0;
}
/* Always use the user's default browser, unless they explicitly selected Chrome.
 * A native GTK URI open works across XFCE, KDE and COSMIC when a browser
 * is registered. Try conventional browser commands if no default exists. */
static void browser_open(const char *url) {
 if(strncmp(url,"http://",7)&&strncmp(url,"https://",8))return;
 if(!strcmp(cfg[8],"chrome-flatpak") && flatpak_has("com.google.Chrome")){
   char*args[]={"flatpak","run","com.google.Chrome",(char*)url,NULL};now_launch(args);return;
 }
 if(!strcmp(cfg[8],"chrome") && (now_program_exists("google-chrome-stable")||now_program_exists("google-chrome"))){
   const char *cmd=now_program_exists("google-chrome-stable")?"google-chrome-stable":"google-chrome";
   char*args[]={(char*)cmd,(char*)url,NULL};now_launch(args);return;
 }
 GError *err=NULL;
 if(gtk_show_uri_on_window(GTK_WINDOW(win),url,0,&err))return;
 if(err){g_error_free(err);err=NULL;}
 const char *browsers[]={"brave-browser-nightly","brave-browser","firefox","google-chrome-stable","google-chrome","chromium","chromium-browser"};
 for(unsigned i=0;i<sizeof browsers/sizeof browsers[0];i++){
   if(now_program_exists(browsers[i])){char*args[]={(char*)browsers[i],(char*)url,NULL};now_launch(args);return;}
 }
 const char *flatpak_browsers[]={"com.brave.Browser","org.mozilla.firefox","com.google.Chrome","org.chromium.Chromium"};
 for(unsigned i=0;i<sizeof flatpak_browsers/sizeof flatpak_browsers[0];i++){
   if(flatpak_has(flatpak_browsers[i])){
     char*args[]={"flatpak","run",(char*)flatpak_browsers[i],(char*)url,NULL};now_launch(args);return;
   }
 }
 say("NO WEB BROWSER FOUND. SET A DEFAULT BROWSER IN YOUR DESKTOP SETTINGS");
}

static void set_footer(const char *text) {gtk_label_set_text(GTK_LABEL(footer),text);}
static GtkWidget* label(const char *text,const char *id) {
 GtkWidget*l=gtk_label_new(text);gtk_label_set_xalign(GTK_LABEL(l),0);if(id)gtk_widget_set_name(l,id);return l;
}
static GtkWidget* button(const char *text,const char *id) {
 GtkWidget*b=gtk_button_new_with_label(text);if(id)gtk_widget_set_name(b,id);return b;
}
static void add(GtkWidget*box,GtkWidget*child,int expand) {gtk_box_pack_start(GTK_BOX(box),child,expand,expand,0);}
static void say(const char *s) {if(footer)set_footer(s);}

/* Browser-only household assistant. No model or auth changes on the client. */
static void assistant_open(GtkWidget *unused,gpointer data){
 (void)unused;(void)data;browser_open("https://ai.monumentrisk.com");
}

/* SubHub stays on the server's loopback interface. Remote clients use only
 * their already trusted ordinary SSH credentials, never Games credentials. */
static GSubprocess *subhub_tunnel=NULL;
static guint16 subhub_port=0;
static gboolean subhub_checking=FALSE;
static NowHostJobTarget subhub_target;
static void subhub_close(void){
 if(subhub_tunnel){g_subprocess_force_exit(subhub_tunnel);g_clear_object(&subhub_tunnel);}
 subhub_port=0;
}
static gboolean subhub_local(const char *host){
 if(!g_ascii_strcasecmp(host,g_get_host_name()) ||
   !strcmp(host,"localhost") || !strcmp(host,"127.0.0.1") || !strcmp(host,"::1"))return TRUE;
 /* The configured host is normally its Tailscale IPv4, including on
  * the server itself. Match local interface addresses without DNS or SSH. */
 struct ifaddrs *interfaces=NULL;
 if(getifaddrs(&interfaces)!=0)return FALSE;
 gboolean local=FALSE;
 for(struct ifaddrs *p=interfaces;p && !local;p=p->ifa_next){
  if(!p->ifa_addr || p->ifa_addr->sa_family!=AF_INET)continue;
  char address[NI_MAXHOST];
  if(getnameinfo(p->ifa_addr,sizeof(struct sockaddr_in),address,sizeof address,NULL,0,NI_NUMERICHOST)==0 &&
     !strcmp(host,address))local=TRUE;
 }
 freeifaddrs(interfaces);
 return local;
}
static void subhub_probe(GTask *task,gpointer source,gpointer data,GCancellable *cancel){
 (void)source;
 guint16 port=(guint16)GPOINTER_TO_UINT(data);
 for(int i=0;i<7;i++){
  GSocketClient *client=g_socket_client_new();
  g_socket_client_set_timeout(client,1);
  g_socket_client_set_enable_proxy(client,FALSE);
  GSocketConnection *connection=g_socket_client_connect_to_host(client,"127.0.0.1",port,cancel,NULL);
  g_object_unref(client);
  if(connection){
   const char request[]="GET /healthz HTTP/1.0\r\nHost: localhost\r\nConnection: close\r\n\r\n";
   GOutputStream *output=g_io_stream_get_output_stream(G_IO_STREAM(connection));
   GInputStream *input=g_io_stream_get_input_stream(G_IO_STREAM(connection));
   char response[64]={0};gsize got=0;
   gboolean ok=g_output_stream_write_all(output,request,sizeof request-1,NULL,cancel,NULL)
      && g_input_stream_read_all(input,response,12,&got,cancel,NULL)
      && got==12 && (!strncmp(response,"HTTP/1.0 200",12)||!strncmp(response,"HTTP/1.1 200",12));
   g_io_stream_close(G_IO_STREAM(connection),NULL,NULL);
   g_object_unref(connection);
   if(ok){g_task_return_boolean(task,TRUE);return;}
  }
  g_usleep(250000);
 }
 g_task_return_boolean(task,FALSE);
}
static void subhub_ready(GObject *source,GAsyncResult *result,gpointer data){
 (void)source;(void)data;subhub_checking=FALSE;
 gboolean ok=g_task_propagate_boolean(G_TASK(result),NULL);
 if(!ok || !now_host_job_target_matches(&subhub_target,cfg[0],cfg[1],"")){
  subhub_close();say("SUBHUB UNAVAILABLE. CHECK SERVER AND TRUSTED SSH ACCESS.");return;
 }
 char url[80];snprintf(url,sizeof url,"http://127.0.0.1:%u/",(unsigned)subhub_port);
 browser_open(url);
 say("SUBHUB OPENED");
}
static void subhub_open(GtkWidget *unused,gpointer data){
 (void)unused;(void)data;
 if(subhub_checking)return;
 if(!now_valid_host(cfg[0]) || !now_valid_user(cfg[1])){
  say("SET SERVER ADDRESS AND SSH USER FIRST");return;
 }
 if(subhub_port && !now_host_job_target_matches(&subhub_target,cfg[0],cfg[1],""))subhub_close();
 if(!subhub_port){
  if(!now_host_job_target_capture(&subhub_target,cfg[0],cfg[1],""))return;
  if(subhub_local(cfg[0]))subhub_port=17876;
  else{
   GSocketListener *listener=g_socket_listener_new();
   GInetAddress *loop=g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
   GSocketAddress *address=g_inet_socket_address_new(loop,0),*bound=NULL;
   gboolean ok=g_socket_listener_add_address(listener,address,G_SOCKET_TYPE_STREAM,G_SOCKET_PROTOCOL_TCP,NULL,&bound,NULL);
   if(ok)subhub_port=g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(bound));
   g_clear_object(&bound);g_object_unref(address);g_object_unref(loop);g_object_unref(listener);
   if(!ok){say("COULD NOT ALLOCATE SUBHUB LOCAL PORT");return;}
   char forward[100];snprintf(forward,sizeof forward,"127.0.0.1:%u:127.0.0.1:17876",(unsigned)subhub_port);
   const gchar *args[]={"ssh","-N","-o","BatchMode=yes","-o","StrictHostKeyChecking=yes","-o","ExitOnForwardFailure=yes","-o","ConnectTimeout=5","-o","ServerAliveInterval=15","-o","ServerAliveCountMax=2","-L",forward,"-l",cfg[1],"--",cfg[0],NULL};
   subhub_tunnel=g_subprocess_newv(args,G_SUBPROCESS_FLAGS_STDOUT_SILENCE|G_SUBPROCESS_FLAGS_STDERR_SILENCE,NULL);
   if(!subhub_tunnel){subhub_close();say("COULD NOT START SUBHUB SSH TUNNEL");return;}
  }
 }
 subhub_checking=TRUE;say("CONNECTING TO SUBHUB...");
 GTask *task=g_task_new(NULL,NULL,subhub_ready,NULL);
 g_task_set_task_data(task,GUINT_TO_POINTER((guint)subhub_port),NULL);
 g_task_run_in_thread(task,subhub_probe);g_object_unref(task);
}

static int terminal_launch(char *const args[]) {
 if(now_program_exists("xfce4-terminal")){char *argv[24];int i=0;argv[i++]="xfce4-terminal";argv[i++]="--disable-server";argv[i++]="-x";
    for(int j=0;args[j]&&i<23;j++)argv[i++]=args[j];argv[i]=NULL;now_launch(argv);return 1;}
 if(now_program_exists("mate-terminal")){char *argv[24];int i=0;argv[i++]="mate-terminal";argv[i++]="--";
    for(int j=0;args[j]&&i<23;j++)argv[i++]=args[j];argv[i]=NULL;now_launch(argv);return 1;}
 if(now_program_exists("gnome-terminal")){char *argv[24];int i=0;argv[i++]="gnome-terminal";argv[i++]="--";
    for(int j=0;args[j]&&i<23;j++)argv[i++]=args[j];argv[i]=NULL;now_launch(argv);return 1;}
 if(now_program_exists("xterm")){char *argv[24];int i=0;argv[i++]="xterm";argv[i++]="-e";
    for(int j=0;args[j]&&i<23;j++)argv[i++]=args[j];argv[i]=NULL;now_launch(argv);return 1;}
 say("No terminal found");return 0;
}
static void launch_ssh(int relay) {
 int h=relay?2:0,u=relay?3:1;
 if(!now_valid_host(cfg[h])||!now_valid_user(cfg[u])){say("Check Settings");return;}
 char *args[]={"ssh","-l",cfg[u],cfg[h],NULL};terminal_launch(args);
}
typedef struct {
    GtkWidget *dialog;
    GtkWidget *message;
    GtkWidget *cancel_button;
    GCancellable *cancel;
    gboolean pending;
} SSHAuthorization;

static SSHAuthorization *ssh_authorization = NULL;

static void ssh_authorization_release(SSHAuthorization *state)
{
    if (ssh_authorization == state) {
        ssh_authorization = NULL;
    }
    g_clear_object(&state->cancel);
    g_free(state);
}

static void ssh_authorization_closed(GtkWidget *widget, gpointer data)
{
    (void)widget;
    SSHAuthorization *state = data;
    state->dialog = NULL;
    if (state->cancel) {
        g_cancellable_cancel(state->cancel);
    }
    if (!state->pending) {
        ssh_authorization_release(state);
    }
}

static void ssh_authorization_response(GtkDialog *dialog, gint response, gpointer data)
{
    (void)response;
    (void)data;
    gtk_widget_destroy(GTK_WIDGET(dialog));
}

static void ssh_authorization_done(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    SSHAuthorization *state = data;
    GError *error = NULL;
    gboolean success = now_ssh_authorize_finish(result, &error);
    state->pending = FALSE;

    if (state->dialog) {
        gtk_label_set_text(GTK_LABEL(state->message), success
            ? "ORDINARY SSH AUTHORIZED. Bruiser-MANAGED GAMES/DOWNLOADS REQUIRE A SEPARATE DEVICE GRANT. WOLF PAIRING IS INDEPENDENT."
            : g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)
                ? "SSH AUTHORIZATION CANCELLED."
                : "COULD NOT AUTHORIZE SSH ACCESS. CHECK YOUR SERVER PASSWORD "
                  "OR CONTACT THE SERVER OWNER.");
        gtk_button_set_label(GTK_BUTTON(state->cancel_button), "Close");
    } else {
        ssh_authorization_release(state);
    }
    if (success) {
        say("SERVER ACCESS AUTHORIZED.");
    } else {
        say("SERVER ACCESS NOT AUTHORIZED. RETRY FROM SETUP.");
    }
    g_clear_error(&error);
}

static void pair(int relay)
{
    int host_index = relay ? 2 : 0;
    int user_index = relay ? 3 : 1;
    if (!now_valid_host(cfg[host_index]) || !now_valid_user(cfg[user_index])) {
        say("ENTER THE SERVER ADDRESS AND SSH USER IN SETTINGS.");
        return;
    }
    if (ssh_authorization) {
        say("SSH AUTHORIZATION IS ALREADY IN PROGRESS.");
        return;
    }
    SSHAuthorization *state = g_new0(SSHAuthorization, 1);
    state->cancel = g_cancellable_new();
    state->pending = TRUE;
    ssh_authorization = state;

    GtkWindow *parent = GTK_WINDOW(active_setup_wizard ?
                                   active_setup_wizard : win);
    state->dialog = gtk_dialog_new_with_buttons(
        relay ? "Authorize Wake Relay" : "Authorize Server",
        parent, GTK_DIALOG_MODAL, "Cancel", GTK_RESPONSE_CANCEL, NULL);
    state->cancel_button =
        gtk_dialog_get_widget_for_response(GTK_DIALOG(state->dialog),
                                           GTK_RESPONSE_CANCEL);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(state->dialog));
    gtk_container_set_border_width(GTK_CONTAINER(area), 20);
    GtkWidget *instructions = gtk_label_new(
        "ADVANCED OWNER ADMINISTRATION ONLY. This installs an ordinary SSH "
        "public key into the selected server account, granting that account's "
        "normal shell and file permissions. This is NOT the restricted Bruiser "
        "Games/Downloads device approval. Confirm the server fingerprint, "
        "then enter the server account password. The private key stays local.");
    gtk_label_set_line_wrap(GTK_LABEL(instructions), TRUE);
    gtk_box_pack_start(GTK_BOX(area), instructions, FALSE, FALSE, 8);

    state->message = gtk_label_new("CONTACTING SERVER. WAIT FOR THE PASSWORD PROMPT...");
    gtk_label_set_line_wrap(GTK_LABEL(state->message), TRUE);
    gtk_box_pack_start(GTK_BOX(area), state->message, FALSE, FALSE, 8);

    g_signal_connect(state->dialog, "response",
                     G_CALLBACK(ssh_authorization_response), state);
    g_signal_connect(state->dialog, "destroy",
                     G_CALLBACK(ssh_authorization_closed), state);
    gtk_widget_show_all(state->dialog);

    now_ssh_authorize_async(cfg[host_index], cfg[user_index], state->cancel,
                             ssh_authorization_done, state);
}

static gboolean tailscale_install_inflight = FALSE;

static void tailscale_install_done(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    (void)data;
    GError *error = NULL;
    gboolean installed = now_tailscale_install_finish(result, &error);
    tailscale_install_inflight = FALSE;
    if (installed) {
        say("TAILSCALE INSTALLED. SIGN IN THROUGH THE BROWSER.");
        browser_open("http://100.100.100.100/");
    } else {
        say("TAILSCALE INSTALLATION WAS NOT COMPLETED.");
        GtkWidget *notice = gtk_message_dialog_new(
            GTK_WINDOW(active_setup_wizard ? active_setup_wizard : win),
            GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE,
            "Tailscale was not installed");
        gtk_message_dialog_format_secondary_text(
            GTK_MESSAGE_DIALOG(notice),
            "The installation was cancelled or could not finish. "
            "Check that an administrator account and internet access are available. "
            "You can retry from Bruiser or open Tailscale's official setup guide.");
        gtk_dialog_add_buttons(GTK_DIALOG(notice), "Close", GTK_RESPONSE_CLOSE,
                               "Open setup guide", GTK_RESPONSE_HELP, NULL);
        int action = gtk_dialog_run(GTK_DIALOG(notice));
        gtk_widget_destroy(notice);
        if (action == GTK_RESPONSE_HELP) {
            browser_open("https://tailscale.com/docs/install/linux");
        }
        if (error) {
            g_warning("Tailscale graphical installer failed: %s", error->message);
        }
    }
    g_clear_error(&error);
}

static void setup_tailscale(void)
{
    if (now_program_exists("tailscale")) {
        say("TAILSCALE SETUP OPENS IN YOUR BROWSER.");
        browser_open("http://100.100.100.100/");
        return;
    }
    if (tailscale_install_inflight) {
        say("TAILSCALE INSTALLATION IS ALREADY RUNNING.");
        return;
    }
    if (!now_program_exists("pkexec")) {
        say("GRAPHICAL ADMIN AUTHORIZATION IS MISSING; OPENING TAILSCALE HELP.");
        browser_open("https://tailscale.com/docs/install/linux");
        return;
    }

    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(active_setup_wizard ? active_setup_wizard : win), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
        "Install Tailscale on this computer?");
    gtk_message_dialog_format_secondary_text(
        GTK_MESSAGE_DIALOG(dialog),
        "Bruiser will request your administrator password through the desktop "
        "authorization dialog, add Tailscale's official signed package repository "
        "on supported Debian/Ubuntu systems, and install its service. "
        "Existing Tailscale installations are not changed.");
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "Cancel", GTK_RESPONSE_CANCEL,
                           "Install Tailscale", GTK_RESPONSE_OK, NULL);
    int answer = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    if (answer != GTK_RESPONSE_OK) {
        return;
    }
    tailscale_install_inflight = TRUE;
    say("INSTALLING TAILSCALE — CONFIRM THE SYSTEM PASSWORD PROMPT.");
    now_tailscale_install_async(tailscale_install_done, NULL);
}

typedef struct { int type; int success; int tail; char message[300]; char cpu[40],gpu[40],cpu_load[40],gpu_load[40],gpu_cap[40],cpu_power[40],ram_used[40],vram_used[40],vpn_state[80],wolf_state[80],wolf_sessions[80],free_space[40]; int drive_count; Drive drives[MAX_DRIVES]; char model[160]; NowHostJobTarget target; int gpu_power_opt_in; char specs[7][160]; } Result;
static void set_drive_readout(void){
  if(!metric_free)return;
  int n=gtk_combo_box_get_active(GTK_COMBO_BOX(drive_combo));
  if(n<0||n>=visible_drive_count){gtk_label_set_text(GTK_LABEL(metric_free),"FREE  --");return;}
  Drive*d=&visible_drives[n];char buf[160];
  if(*d->free_space)snprintf(buf,sizeof buf,"FREE  %s   /   %s",d->free_space,d->size);
  else snprintf(buf,sizeof buf,"NOT MOUNTED");
  gtk_label_set_text(GTK_LABEL(metric_free),buf);
  GtkStyleContext *sty=gtk_widget_get_style_context(metric_free);
  gtk_style_context_remove_class(GTK_STYLE_CONTEXT(sty),"warn");
  if(atoi(d->used_percent)>=90)gtk_style_context_add_class(GTK_STYLE_CONTEXT(sty),"warn");
}
static void on_drive_changed(void*w,void*arg){
  (void)w;(void)arg;
  if(drive_combo_updating)return;
  int n=gtk_combo_box_get_active(GTK_COMBO_BOX(drive_combo));
  if(n<0||n>=visible_drive_count)return;
  safe_copy(cfg[10],512,visible_drives[n].path);
  config_save();set_drive_readout();
}
static void update_drives(Result*r){
  if(!drive_combo)return;
  if(r->success!=1){gtk_label_set_text(GTK_LABEL(metric_free),"FREE  --");return;}
  /* Do not reset the selection if only disk space values change. */
  int changed=(visible_drive_count!=r->drive_count);
  if(!changed)for(int i=0;i<visible_drive_count;i++){
    if(strcmp(visible_drives[i].path,r->drives[i].path)||strcmp(visible_drives[i].size,r->drives[i].size)){changed=1;break;}
  }
  int selected=0;size_t best=0;
  for(int i=0;i<r->drive_count;i++){
    const char*m=r->drives[i].path;size_t n=strlen(m);
    if(n>best && !strncmp(cfg[10],m,n) && (n==1||cfg[10][n]=='/'||cfg[10][n]==0)){
      selected=i;best=n;
    }
  }
  visible_drive_count=r->drive_count;
  memcpy(visible_drives,r->drives,sizeof visible_drives);
  if(changed){
    drive_combo_updating=1;
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(drive_combo));
    for(int i=0;i<visible_drive_count;i++){
      Drive*d=&visible_drives[i];char choice[256];
      const char*name=!strcmp(d->path,"/")?"SYSTEM":strrchr(d->path,'/');
      name=!strcmp(d->path,"/")?name:(name?name+1:d->path);
      snprintf(choice,sizeof choice,"%s   %s",name,d->size);
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(drive_combo),choice);
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(drive_combo),visible_drive_count?selected:-1);
    drive_combo_updating=0;
  }
  set_drive_readout();
}

static gboolean finish_on_main(void *arg) {
 Result*r=arg;
 /* Ignore results from a host that is no longer selected. The worker used
  * the original immutable target, not values subsequently saved in Settings. */
 if(r->type!=8){
   int relay=r->type==1;
   if(!now_host_job_target_matches(&r->target,
                                   relay?cfg[2]:cfg[0],
                                   relay?cfg[3]:cfg[1],
                                   relay?cfg[4]:"")){
     if(r->type==0)status_inflight=0;
     else if(r->type==6)specs_inflight=0;
     else power_inflight=0;
     free(r);return G_SOURCE_REMOVE;
   }
 }else if(strcmp(r->message,*wolf_probe_host?wolf_probe_host:cfg[0])){
   wolf_inflight=0;free(r);return G_SOURCE_REMOVE;
 }
 if(r->type==0){
   if(strcmp(r->target.host,cfg[0])||strcmp(r->target.user,cfg[1])){
     status_inflight=0;free(r);return 0;
   }
   if(r->success==1 && *r->model &&
      (strcmp(cfg[11],r->target.host)||strcmp(cfg[12],r->model))){
     safe_copy(cfg[11],512,r->target.host);safe_copy(cfg[12],512,r->model);config_save();
   }
   update_model_heading();
   const char *s=r->success==1?"● ONLINE":r->success==2?"● PAIR SSH":r->success==3?"● TAILSCALE OFF":"● OFFLINE";
   gtk_label_set_text(GTK_LABEL(indicator),s);
   if(tray_icon){char tip[100];snprintf(tip,sizeof tip,"Bruiser | %s",s+2);gtk_status_icon_set_tooltip_text(GTK_STATUS_ICON(tray_icon),tip);}
   GtkStyleContext*sty=gtk_widget_get_style_context(indicator);
   /* Old classes harmless; remove is available but style is reset below. */
   gtk_style_context_remove_class(GTK_STYLE_CONTEXT(sty),"online");gtk_style_context_remove_class(GTK_STYLE_CONTEXT(sty),"offline");gtk_style_context_remove_class(GTK_STYLE_CONTEXT(sty),"pair");
   gtk_style_context_add_class(GTK_STYLE_CONTEXT(sty),r->success==1?"online":r->success==2?"pair":"offline");
   gtk_label_set_text(GTK_LABEL(status_detail),r->success==1?"":r->message);
   if(metric_cpu){
     char val[110];snprintf(val,sizeof val,"CPU   %s  %s",*r->cpu_load?r->cpu_load:"--",*r->cpu?r->cpu:"");
     if(*r->cpu_power){
       gchar *base=g_markup_escape_text(val,-1);
       gchar *power=g_markup_escape_text(r->cpu_power,-1);
       gchar *markup=g_strdup_printf("%s<span size='smaller' foreground='#b1b5ad' rise='700'>  ·  cap %s</span>",base,power);
       gtk_label_set_markup(GTK_LABEL(metric_cpu),markup);
       g_free(markup);g_free(power);g_free(base);
     }else gtk_label_set_text(GTK_LABEL(metric_cpu),val);
   }
   if(metric_gpu){
     char val[110];
     snprintf(val,sizeof val,"GPU   %s  %s",
              *r->gpu_load?r->gpu_load:"--",*r->gpu?r->gpu:"");
     if(r->gpu_power_opt_in && now_ui_state_gpu_power_enabled() && *r->gpu_cap){
       /* The cap is secondary metadata, not instantaneous wattage.
        * Escape host-supplied strings before applying Pango markup. */
       gchar *base=g_markup_escape_text(val,-1);
       gchar *cap=g_markup_escape_text(r->gpu_cap,-1);
       gchar *markup=g_strdup_printf(
         "%s<span size='smaller' foreground='#b1b5ad' rise='700'>  ·  cap %s</span>",
         base,cap);
       gtk_label_set_markup(GTK_LABEL(metric_gpu),markup);
       g_free(markup);g_free(cap);g_free(base);
     }else{
       gtk_label_set_text(GTK_LABEL(metric_gpu),val);
     }
   }
   if(metric_ram){char val[110];snprintf(val,sizeof val,"RAM   %s",*r->ram_used?r->ram_used:"--");gtk_label_set_text(GTK_LABEL(metric_ram),val);}
   if(metric_vram){char val[110];snprintf(val,sizeof val,"VRAM   %s",*r->vram_used?r->vram_used:"--");gtk_label_set_text(GTK_LABEL(metric_vram),val);}
   if(metric_network){gtk_label_set_text(GTK_LABEL(metric_network),r->tail?"TAILSCALE  connected":"TAILSCALE  disconnected");
    GtkStyleContext*cs=gtk_widget_get_style_context(metric_network);gtk_style_context_remove_class(cs,"good");gtk_style_context_remove_class(cs,"bad");
    gtk_style_context_add_class(cs,r->tail?"good":"bad");}
   if(metric_vpn){
    const char *vpn_state=r->success==1?r->vpn_state:"";
    if(vpn_details)gtk_label_set_text(GTK_LABEL(vpn_details),
       *vpn_state?vpn_state:"No verified container status. Check server access.");
    const gboolean vpn_ok=strstr(vpn_state,"VPN  HEALTHY")!=NULL;
    const gboolean vpn_bad=strstr(vpn_state,"VPN  UNHEALTHY")!=NULL;
    const gboolean vpn_check=strstr(vpn_state,"VPN  CHECKING")!=NULL;
    const gboolean vpn_running=strstr(vpn_state,"VPN  RUNNING")!=NULL;
    gtk_label_set_text(GTK_LABEL(metric_vpn),
      vpn_ok?"VPN: HEALTHY":
      vpn_bad?"VPN: UNVERIFIED":
      (vpn_check||vpn_running)?"VPN: UNVERIFIED":
      "VPN: UNKNOWN");
    GtkStyleContext*cs=gtk_widget_get_style_context(metric_vpn);
    gtk_style_context_remove_class(cs,"vpn-ok");
    gtk_style_context_remove_class(cs,"vpn-warn");
    if(vpn_ok)gtk_style_context_add_class(cs,"vpn-ok");
    else if(vpn_bad||vpn_check||vpn_running)gtk_style_context_add_class(cs,"vpn-warn");
   }
   if(metric_wolf){gtk_label_set_text(GTK_LABEL(metric_wolf),r->success==1?(*r->wolf_state?r->wolf_state:"WOLF SERVICE  UNKNOWN"):"WOLF SERVICE  --");
    GtkStyleContext*cs=gtk_widget_get_style_context(metric_wolf);gtk_style_context_remove_class(cs,"good");
    if(r->success==1 && strstr(r->wolf_state,"WOLF SERVICE  running"))gtk_style_context_add_class(cs,"good");}
   if(metric_wolf_sessions){gtk_label_set_text(GTK_LABEL(metric_wolf_sessions),r->success==1?(*r->wolf_sessions?r->wolf_sessions:"WOLF DESKTOPS  unknown"):"WOLF DESKTOPS  --");
    GtkStyleContext*cs=gtk_widget_get_style_context(metric_wolf_sessions);gtk_style_context_remove_class(cs,"good");
    if(r->success==1 && strstr(r->wolf_sessions,"WOLF DESKTOPS  ")==r->wolf_sessions && atoi(r->wolf_sessions+strlen("WOLF DESKTOPS  "))>0)gtk_style_context_add_class(cs,"good");}
   update_drives(r);
   if(tailscale_label)gtk_label_set_text(GTK_LABEL(tailscale_label),r->tail?"TAILSCALE CONNECTED":"TAILSCALE NOT CONNECTED");
   status_inflight=0;
 }else if(r->type==8){
    if(wizard_wolf_label)gtk_label_set_text(GTK_LABEL(wizard_wolf_label),r->success?"WOLF REACHABLE":"WOLF NOT DETECTED. YOU CAN STILL CONTINUE");
    wolf_inflight=0;
 }else if(r->type==6){
    if(spec_status)gtk_label_set_text(GTK_LABEL(spec_status),r->success?"LIVE HARDWARE INVENTORY":"SERVER UNAVAILABLE. CHECK SSH / TAILSCALE");
    if(r->success){
      for(int i=0;i<8;i++)if(spec_values[i])gtk_label_set_text(GTK_LABEL(spec_values[i]),*r->specs[i]?r->specs[i]:"NOT AVAILABLE");
    }
    specs_inflight=0;
 }else if(r->type==5){
    if(r->success==1 && !strncmp(r->message,"http://",7)){
      if(games_notice)gtk_label_set_text(GTK_LABEL(games_notice),"OPENING WOLF PIN PAGE");
      browser_open(r->message);
    }else{
      if(games_notice)gtk_label_set_text(GTK_LABEL(games_notice),r->message);
      say(r->message);
    }
    power_inflight=0;
 }else {say(r->message);power_inflight=0;}
 free(r);return 0;
}
static int tcp_reachable(const char *host,const char *port){
 if(!now_valid_host(host))return 0;
 struct addrinfo hints={.ai_family=AF_UNSPEC,.ai_socktype=SOCK_STREAM};
 struct addrinfo *addresses=NULL;
 if(getaddrinfo(host,port,&hints,&addresses))return 0;
 int success=0;
 for(struct addrinfo *a=addresses;a&&!success;a=a->ai_next){
   int fd=socket(a->ai_family,a->ai_socktype,a->ai_protocol);
   if(fd<0)continue;
   int flags=fcntl(fd,F_GETFL,0);
   if(flags<0){close(fd);continue;}
   fcntl(fd,F_SETFL,flags|O_NONBLOCK);
   if(connect(fd,a->ai_addr,a->ai_addrlen)==0)success=1;
   else if(errno==EINPROGRESS){
     struct pollfd pfd={.fd=fd,.events=POLLOUT};
     if(poll(&pfd,1,1800)>0){int e=0;socklen_t len=sizeof e;
       if(getsockopt(fd,SOL_SOCKET,SO_ERROR,&e,&len)==0 && e==0)success=1;}
   }
   close(fd);
 }
 freeaddrinfo(addresses);return success;
}
static void *worker(void*arg){
 Result*r=arg;char out[512]={0};
 if(r->type==0){
   int tailscale_ok=0;
   if (now_program_exists("tailscale")) {
       char *argv[] = {"/usr/bin/python3",
                       "/usr/lib/optiplex-now/tailscale-status.py", NULL};
       tailscale_ok = now_run(argv, out, sizeof out, 6) == 0 &&
                      g_str_has_prefix(out, "CONNECTED");
   }
   r->tail=tailscale_ok;
   if(!now_valid_host(r->target.host)||!now_valid_user(r->target.user)){r->success=0;strcpy(r->message,"CHECK SETTINGS");}
   else {
     /* Fixed, read-only remote telemetry. Mounted physical file systems. */
     const char*cmd=
      "printf 'READY\nMODEL='; cat /sys/class/dmi/id/product_name 2>/dev/null | head -1; "
      "printf 'CPU='; "
      "sensors 2>/dev/null | awk '/Package id 0:/ {print $4; exit}' | tr -d '+\r'; "
      "printf 'GPU='; nvidia-smi --query-gpu=temperature.gpu --format=csv,noheader,nounits 2>/dev/null | head -1; "
      "printf 'CPU_LOAD='; awk 'NR==1 {total=0; for(i=2;i<=NF;i++)total+=$i; idle=$5+$6; print total,idle}' /proc/stat | "
      "awk '{a=$1;b=$2; system(\"sleep 0.2\"); getline < \"/proc/stat\"; total=0; for(i=2;i<=NF;i++)total+=$i; idle=$5+$6; if(total>a)printf \"%.0f%%\\n\",100*(1-(idle-b)/(total-a)); else print \"--\"}' ; "
      "printf 'RAM_USED='; awk '/MemTotal:/ {t=$2} /MemAvailable:/ {a=$2} END {if(t>0)printf \"%.1f / %.1f GiB\\n\",(t-a)/1048576,t/1048576}' /proc/meminfo; "
      "printf 'CPU_POWER='; if [ -x /usr/local/sbin/bruiser-cpu-power ]; then sudo -n /usr/local/sbin/bruiser-cpu-power dashboard 2>/dev/null; else printf '\\n'; fi; printf '\\n'; "
      "printf 'GPU_LOAD='; nvidia-smi --query-gpu=utilization.gpu --format=csv,noheader,nounits 2>/dev/null | head -1 | awk 'NF {print $1\"%\"}'; "
      "printf 'VRAM_USED='; nvidia-smi --query-gpu=memory.used,memory.total --format=csv,noheader,nounits 2>/dev/null | head -1 | awk -F, 'NF>=2 {printf \"%.1f / %.1f GiB\\n\",$1/1024,$2/1024}'; "
       "printf 'GPU_CAP='; if [ \"$NOW_GPU_POWER\" = 1 ] && [ -S /run/lactd.sock ] && python3 -c 'import socket; s=socket.socket(socket.AF_UNIX); s.settimeout(0.4); s.connect(\"/run/lactd.sock\"); s.close()' 2>/dev/null; then nvidia-smi --query-gpu=power.limit,power.max_limit --format=csv,noheader,nounits 2>/dev/null | head -1 | "
       "awk -F, 'NF>=2 {a=$1+0;b=$2+0;if(a>0 && b>=a)printf \"%.0f/%.0f W\",a,b}'; fi; printf '\\n'; "
      "printf 'VPN_STATUS='; if command -v docker >/dev/null 2>&1; then "
      "vpn_id=$(docker ps -a --format '{{.ID}}|{{.Image}}' 2>/dev/null | awk -F'|' '$2 ~ /(^|\\/)gluetun(:|@|$)/ {print $1; exit}'); "
      "if [ -n \"$vpn_id\" ]; then docker inspect \"$vpn_id\" --format '{{.State.Status}}|{{if .State.Health}}{{.State.Health.Status}}{{else}}no-healthcheck{{end}}' 2>/dev/null; else echo 'missing|no-healthcheck'; fi | "
      "awk -F'|' '{if($1==\"missing\")print \"VPN  unavailable\"; else if($1!=\"running\")print \"VPN  \" $1; else if($2==\"healthy\")print \"VPN  HEALTHY\"; else if($2==\"unhealthy\")print \"VPN  UNHEALTHY\"; else if($2==\"starting\")print \"VPN  CHECKING\"; else print \"VPN  RUNNING (UNVERIFIED)\"}'; "
      "else echo 'DOCKER UNAVAILABLE'; fi; "
      "printf 'WOLF_STATUS='; if command -v docker >/dev/null 2>&1; then docker inspect wolf --format '{{.State.Status}}' 2>/dev/null | awk 'NF {printf \"WOLF SERVICE  %s\\n\",$1}'; else echo 'DOCKER UNAVAILABLE'; fi; "
      "printf 'WOLF_DESKTOPS='; if command -v docker >/dev/null 2>&1; then "
      "n=$(docker ps --format '{{.Names}}' 2>/dev/null | grep -c '^Wolf.*Desktop_'); "
      "printf 'WOLF DESKTOPS  %s running (not client count)\\n' \"$n\"; "
      "else echo 'DOCKER UNAVAILABLE'; fi; "
      "printf 'DRIVES_BEGIN\n'; "
      "df -hPT -x tmpfs -x devtmpfs -x overlay -x squashfs -x zramfs 2>/dev/null "
      "| awk 'NR>1 && index($1,\"/dev/\")==1 && $7 !~ \"^/(boot|efi|snap)(/|$)\" {print \"DRIVE=\" $7 \"|\" $3 \"|\" $5 \"|\" $6}' ; "
      "printf 'DRIVES_END\n'";
     char stats[8192]={0};
     /* Disabled clients never probe LACT; original telemetry stays intact. */
     char remote_cmd[8192];
     if(snprintf(remote_cmd,sizeof remote_cmd,"NOW_GPU_POWER=%d; %s",
                 r->gpu_power_opt_in,cmd)>=(int)sizeof remote_cmd){
       r->success=0;strcpy(r->message,"SERVER QUERY TOO LARGE");goto done;
     }
     char *argv[]={"ssh","-o","BatchMode=yes","-o","StrictHostKeyChecking=yes","-o","ConnectTimeout=4","-o","ConnectionAttempts=1","-l",r->target.user,r->target.host,remote_cmd,NULL};
     int code=now_run(argv,stats,sizeof stats,9);
     if(code==0&&strstr(stats,"READY")){
       r->success=1;strcpy(r->message,"SERVER REACHABLE");
       now_host_get_metric(r->model,sizeof r->model,stats,"MODEL=");
       now_host_get_metric(r->cpu,sizeof r->cpu,stats,"CPU=");
       now_host_get_metric(r->gpu,sizeof r->gpu,stats,"GPU=");
       now_host_get_metric(r->cpu_load,sizeof r->cpu_load,stats,"CPU_LOAD=");
       now_host_get_metric(r->gpu_load,sizeof r->gpu_load,stats,"GPU_LOAD=");
        now_host_get_metric(r->gpu_cap,sizeof r->gpu_cap,stats,"GPU_CAP=");
        now_host_get_metric(r->cpu_power,sizeof r->cpu_power,stats,"CPU_POWER=");
       now_host_get_metric(r->ram_used,sizeof r->ram_used,stats,"RAM_USED=");
       now_host_get_metric(r->vram_used,sizeof r->vram_used,stats,"VRAM_USED=");
       now_host_get_metric(r->vpn_state,sizeof r->vpn_state,stats,"VPN_STATUS=");
       now_host_get_metric(r->wolf_state,sizeof r->wolf_state,stats,"WOLF_STATUS=");
       now_host_get_metric(r->wolf_sessions,sizeof r->wolf_sessions,stats,"WOLF_DESKTOPS=");
       if(*r->gpu){strncat(r->gpu,"°C",sizeof r->gpu-strlen(r->gpu)-1);}
       r->drive_count = now_host_parse_drives(stats, r->drives, MAX_DRIVES);
     }
     else if(strstr(stats,"Permission denied")||strstr(stats,"Host key verification")) {r->success=2;strcpy(r->message,"AUTHORIZE SSH IN SETTINGS");}
     else if(!tailscale_ok){r->success=3;strcpy(r->message,"CHECK TAILSCALE");}
     else{r->success=0;strcpy(r->message,"SERVER UNREACHABLE");}
   }
 }else if(r->type==8){
   r->success=tcp_reachable(r->message,"47989") || tcp_reachable(r->message,"47984");
 }else if(r->type==6){
   if(now_valid_host(r->target.host)&&now_valid_user(r->target.user)){
     /* Read-only hardware inventory. No root privileges and no hardcoded specifications. */
     const char*cmd=
      "printf 'MODEL='; cat /sys/class/dmi/id/product_name 2>/dev/null | head -1; "
      "printf 'CPU_MODEL='; sed -n 's/^[[:space:]]*model name[[:space:]]*:[[:space:]]*//p' /proc/cpuinfo | head -1; "
      "printf 'GPU_MODEL='; gpu=$(nvidia-smi --query-gpu=name --format=csv,noheader 2>/dev/null | head -1); "
      "if [ -z \"$gpu\" ]; then gpu=$(nvidia-smi -L 2>/dev/null | head -1 | sed 's/^GPU [0-9][0-9]*: //;s/ (UUID:.*$//'); fi; printf '%s\\n' \"$gpu\"; "
      "printf 'VRAM='; nvidia-smi --query-gpu=memory.total --format=csv,noheader 2>/dev/null | head -1; "
      "printf 'RAM='; awk '/MemTotal:/ {printf \"%.1f GiB\\n\",$2/1048576}' /proc/meminfo; "
      "printf 'OS='; . /etc/os-release; printf '%s\\n' \"$PRETTY_NAME\"; "
      "printf 'DRIVER='; nvidia-smi --query-gpu=driver_version --format=csv,noheader 2>/dev/null | head -1";
     char stats[8192]={0};
     char *argv[]={"ssh","-o","BatchMode=yes","-o","StrictHostKeyChecking=yes","-o","ConnectTimeout=4","-o","ConnectionAttempts=1","-l",r->target.user,r->target.host,(char*)cmd,NULL};
     if(now_run(argv,stats,sizeof stats,10)==0 && strstr(stats,"MODEL=")){
       const char *keys[]={"MODEL=","CPU_MODEL=","GPU_MODEL=","VRAM=","RAM=","OS=","DRIVER="};
       for(int i=0;i<7;i++)now_host_get_metric(r->specs[i],sizeof r->specs[i],stats,keys[i]);
       r->success=1;
     }
   }
 }else if(r->type==5){
   if(!now_valid_host(r->target.host)||!now_valid_user(r->target.user)) {strcpy(r->message,"CHECK SERVER SETTINGS");}
   else {
     char *args[]={"ssh","-o","BatchMode=yes","-o","ConnectTimeout=5","-o","StrictHostKeyChecking=yes",
         "-l",r->target.user,r->target.host,
         "docker logs --since 10m wolf 2>&1 | grep -oE 'http[^[:space:]]+/pin/#[0-9A-Fa-f]+' | tail -1",NULL};
     char logline[4096]={0};int c=now_run(args,logline,sizeof(logline),9);
     char *hash=strstr(logline,"/pin/#");
     if(c==0&&hash){
       hash+=6;char token[90];int i=0;
       while(isxdigit((unsigned char)hash[i])&&i<80){token[i]=hash[i];i++;}
       token[i]=0;
       if(i>=6){snprintf(r->message,sizeof r->message,"http://%s:47989/pin/#%s",r->target.host,token);r->success=1;}
       else strcpy(r->message,"INVALID WOLF PIN LINK");
     }else strcpy(r->message,"START PAIR WOLF FIRST, THEN RETRY");
   }
 }else {
   int kind=r->type-1; int relay=kind==0;
   if(!now_valid_host(r->target.host)||!now_valid_user(r->target.user)){strcpy(r->message,"Invalid host or user. Check Settings.");}
   else {
     char*arg[]={"ssh","-o","BatchMode=yes","-o","StrictHostKeyChecking=yes","-o","ConnectTimeout=4","-o","ConnectionAttempts=1","-l",r->target.user,r->target.host,NULL,NULL};
     char command[1024];
     if(relay) {
       if(!*r->target.wake_path||!now_safe_wake_path(r->target.wake_path)){strcpy(r->message,"Set a valid relay wake script in Settings");goto done;}
       snprintf(command,sizeof command,"%s",r->target.wake_path);
     }else{
       const char*actions[]={"suspend","reboot","poweroff"};
       snprintf(command,sizeof command,"sudo -n /usr/bin/systemctl %s",actions[kind-1]);
     }
     arg[12]=command;
     int code=now_run(arg,out,sizeof out,14);
     if(code==0){r->success=1;strcpy(r->message,relay?"WAKE SENT":"POWER COMMAND SENT");}
     else if ((kind==1||kind==2||kind==3) && (strstr(out,"Connection to")||strstr(out,"closed"))) {r->success=1;strcpy(r->message,"POWER COMMAND SENT");}
     else {r->success=0;snprintf(r->message,sizeof r->message,"%s",*out?out:"COMMAND FAILED. CHECK SSH / SUDO");
       r->message[strcspn(r->message,"\r\n")]=0;}
   }
 }
 done:g_idle_add(finish_on_main,r);return NULL;
}
static void begin_job(int type) {
 if(type==0&&status_inflight)return;
 if(type==6&&specs_inflight)return;
 if(type==8&&wolf_inflight)return;
 if(type!=0&&type!=6&&type!=8&&power_inflight)return;
 if(type==0)status_inflight=1;else if(type==6)specs_inflight=1;else if(type==8)wolf_inflight=1;else power_inflight=1;
 Result*r=calloc(1,sizeof* r);
 int relay=type==1;
 if(r)r->type=type;
 if(!r || !now_host_job_target_capture(&r->target,
                relay?cfg[2]:cfg[0],relay?cfg[3]:cfg[1],
                relay?cfg[4]:"")){
   free(r);
   if(type==0)status_inflight=0;else if(type==6)specs_inflight=0;
   else if(type==8)wolf_inflight=0;else power_inflight=0;
   return;
 }
 if(type==0)r->gpu_power_opt_in=now_ui_state_gpu_power_enabled();
 if(type==8)safe_copy(r->message,sizeof r->message,*wolf_probe_host?wolf_probe_host:cfg[0]);
 pthread_t t; if(pthread_create(&t,NULL,worker,r)==0)pthread_detach(t);else{free(r);if(type==0)status_inflight=0;else if(type==6)specs_inflight=0;else if(type==8)wolf_inflight=0;else power_inflight=0;}
}
static gboolean periodic(void*unused){(void)unused;if(!*cfg[0])first_setup(NULL);begin_job(0);return 1;}
static void refresh(void){gtk_label_set_text(GTK_LABEL(indicator),"● CHECKING");begin_job(0);}
static void on_power(void*widget,void*data){(void)widget;int n=(int)(long)data;
 if(n>0){const char*names[]={"","Sleep","Restart","Shut down"};
   GtkWidget*d=gtk_dialog_new_with_buttons("Confirm",GTK_WINDOW(win),1,"CANCEL",GTK_RESPONSE_CANCEL,"CONFIRM",GTK_RESPONSE_OK,NULL);
   GtkWidget*area=gtk_dialog_get_content_area(GTK_DIALOG(d));char msg[128];snprintf(msg,sizeof msg,"%s server?",names[n]);
   GtkWidget*l=label(msg,"modalheading");gtk_widget_set_margin_start(l,22);gtk_widget_set_margin_end(l,22);
   gtk_widget_set_margin_top(l,16);gtk_widget_set_margin_bottom(l,12);add(area,l,0);gtk_widget_show_all(d);
   int resp=gtk_dialog_run(GTK_DIALOG(d));gtk_widget_destroy(d);if(resp!=GTK_RESPONSE_OK)return;
 }
 say("SENDING POWER COMMAND");begin_job(n+1);
}
static int has_moonlight(void) {return moonlight_mode()!=0;}
static void open_moonlight(void){
 int mode=moonlight_mode();
 if(mode==1){char*args[]={(char*)find_appimage(),NULL};now_launch(args);say("MOONLIGHT APPIMAGE OPENED");}
 else if(mode==2){char*args[]={"moonlight",NULL};now_launch(args);say("MOONLIGHT OPENED");}
 else if(mode==3){char*args[]={"flatpak","run","com.moonlight_stream.Moonlight",NULL};now_launch(args);say("MOONLIGHT OPENED");}
 else say("CHOOSE AN APPIMAGE OR INSTALL MOONLIGHT IN GAMES SETUP");
}
/* Directly connect the selected Moonlight client to the Steam application on Wolf.
 * Moonlight Qt supports: moonlight stream HOST APP. Preferences and pairing
 * are read from its own existing profile, preserving hardware decoding. */
static void launch_wolf_app(const char *app){
 if(!has_moonlight()){on_games_setup(NULL,NULL);return;}
 if(!now_valid_host(cfg[0])){say("SET SERVER IN SETTINGS");open_moonlight();return;}
 int mode=moonlight_mode();
 if(mode==1){char *args[]={(char*)find_appimage(),"stream",cfg[0],(char*)app,NULL};now_launch(args);}
 else if(mode==2){char *args[]={"moonlight","stream",cfg[0],(char*)app,NULL};now_launch(args);}
 else {char *args[]={"flatpak","run","com.moonlight_stream.Moonlight","stream",cfg[0],(char*)app,NULL};now_launch(args);}
 say("MOONLIGHT LAUNCHED — STREAM STATUS NOT VERIFIED");
}
/*
 * Games P0: the managed Bruiser path uses the restricted owner-device key,
 * not direct Wolf Steam or ordinary administrator SSH as a fallback.
 * This protects Bruiser's host-managed Games operations; it cannot veto direct
 * apps offered to a client independently paired to Wolf (issue #192).
 */
/* Rootless .deb extraction is supported for MacBook beta testing when
 * the current Linux user cannot apt-install packages. The helper must
 * come from the same extracted .deb, never another local installation. */
static char *managed_games_helper(void){
 char *exe=g_file_read_link("/proc/self/exe",NULL);
 char *path=now_games_helper_for_executable(exe);
 g_free(exe);
 return path;
}
typedef struct {
 gboolean running;
 gboolean opening_ui;
 gboolean stopping;
 gboolean status_only;
 gboolean reconciled_once;
 gboolean playing;
 gboolean observing;
 gboolean stream_exited;
 gboolean finished_observed;
 guint poll_id;
 guint observe_id;
 guint reconcile_id;
 gint64 deadline;
 gint64 moonlight_started_at;
 GCancellable *cancel;
 GSubprocess *stream_process;
 char host[512];
 char user[512];
} ManagedGamesFlow;
static ManagedGamesFlow managed_games={0};
static void managed_games_send(const char *action);
static void managed_games_observe(void);
static gboolean managed_games_reconcile_after_exit(gpointer data);

static void managed_games_stream_exited(GObject *source,GAsyncResult *result,gpointer unused){
 (void)unused;
 GError *error=NULL;
 (void)g_subprocess_wait_finish(G_SUBPROCESS(source),result,&error);
 g_clear_error(&error);
 managed_games.stream_exited=TRUE;
 g_clear_object(&managed_games.stream_process);
 if(managed_games.finished_observed){
  /* Let Wolf register the session disconnect before reconciling. */
  managed_games.reconcile_id=g_timeout_add_seconds(3,
   managed_games_reconcile_after_exit,NULL);
 }
}
/* Own only the Moonlight process created by THIS Bruiser Games click. */
static gboolean managed_games_open_wolf_ui(void){
 int mode=moonlight_mode();
 const gchar*exe=find_appimage();
 const gchar*portable[]={exe,"stream",managed_games.host,"Wolf UI",NULL};
 const gchar*native[]={"moonlight","stream",managed_games.host,"Wolf UI",NULL};
 const gchar*flat[]={"flatpak","run","com.moonlight_stream.Moonlight",
                     "stream",managed_games.host,"Wolf UI",NULL};
 const gchar*const*argv=mode==1?portable:mode==2?native:flat;
 GError *error=NULL;
 managed_games.stream_process=g_subprocess_newv(argv,
  G_SUBPROCESS_FLAGS_STDOUT_SILENCE|G_SUBPROCESS_FLAGS_STDERR_SILENCE,&error);
 if(!managed_games.stream_process){
  g_clear_error(&error);
  return FALSE;
 }
 managed_games.stream_exited=FALSE;
 managed_games.moonlight_started_at=g_get_monotonic_time();
 g_subprocess_wait_async(managed_games.stream_process,NULL,
  managed_games_stream_exited,NULL);
 return TRUE;
}

static void managed_games_message(const char *message){
 say(message);
 if(games_notice)gtk_label_set_text(GTK_LABEL(games_notice),message);
 if(games_page_status)gtk_label_set_text(GTK_LABEL(games_page_status),message);
}
/* Do not strand an owner in selectable Wolf UI when Bruiser refused the
 * managed launch. Close only the subprocess opened by THIS click. A Steam
 * Create with uncertain result is never retried or forcibly stopped. */
static void managed_games_abort_owned_stream(void){
 if(managed_games.stream_process && !managed_games.playing)
  g_subprocess_send_signal(managed_games.stream_process,SIGTERM);
}
static void managed_games_finish(const char *message){
 if(managed_games.poll_id){
  g_source_remove(managed_games.poll_id);
  managed_games.poll_id=0;
 }
 g_clear_object(&managed_games.cancel);
 managed_games.running=FALSE;
 managed_games_message(message);
}
static gboolean managed_games_poll(gpointer data){
 (void)data;
 managed_games.poll_id=0;
 if(managed_games.running)managed_games_send("status");
 return G_SOURCE_REMOVE;
}
static gboolean managed_games_observe_timer(gpointer unused){
 (void)unused;
 managed_games.observe_id=0;
 managed_games_observe();
 return G_SOURCE_REMOVE;
}
static void managed_games_observed(GObject *source,GAsyncResult *result,gpointer unused){
 (void)source;(void)unused;
 NowGamesReply answer=NOW_GAMES_BUSY;
 GError *error=NULL;
 gboolean ok=now_games_request_finish(result,&answer,&error);
 g_clear_error(&error);
 managed_games.observing=FALSE;
 if(!managed_games.playing)return;
 if(!ok || (answer!=NOW_GAMES_RUNNING && answer!=NOW_GAMES_FINISHED)){
  managed_games.playing=FALSE;
  managed_games_message("STEAM EXIT UNKNOWN. MOONLIGHT WAS NOT CLOSED");
  return;
 }
 if(answer==NOW_GAMES_RUNNING){
  managed_games.observe_id=g_timeout_add_seconds(5,
   managed_games_observe_timer,NULL);
  return;
 }
 managed_games.playing=FALSE;
 managed_games.finished_observed=TRUE;
 if(!managed_games.stream_process && !managed_games.stream_exited){
  /* The user opened this Wolf UI outside Bruiser, so we cannot close it.
   * Do not strand the state machine: next Games click may invoke the
   * existing authenticated idle-only reconcile after the user closes it. */
  managed_games.finished_observed=FALSE;
  managed_games_message("STEAM FINISHED. CLOSE EXISTING MOONLIGHT, THEN GAMES");
  return;
 }
 managed_games_message("STEAM EXIT VERIFIED. CLOSING MOONLIGHT...");
 if(managed_games.stream_process)
  g_subprocess_send_signal(managed_games.stream_process,SIGTERM);
 else if(managed_games.stream_exited)
  managed_games.reconcile_id=g_timeout_add_seconds(3,
   managed_games_reconcile_after_exit,NULL);
}
static void managed_games_observe(void){
 if(!managed_games.playing||managed_games.observing)return;
 managed_games.observing=TRUE;
 char *helper=managed_games_helper();
 now_games_request_async(helper,"observe",managed_games.host,
  managed_games.user,NULL,managed_games_observed,NULL);
 g_free(helper);
}
static void managed_games_reconciled(GObject *source,GAsyncResult *result,gpointer unused){
 (void)source;(void)unused;
 NowGamesReply answer=NOW_GAMES_BUSY;
 GError *error=NULL;
 gboolean ok=now_games_request_finish(result,&answer,&error);
 g_clear_error(&error);
 if(ok && answer==NOW_GAMES_IDLE)
  managed_games_message("STEAM CLOSED. READY FOR NEXT GAME");
 else
  managed_games_message("STEAM CLOSED; LEASE REVIEW NEEDED BEFORE NEXT GAME");
 managed_games.finished_observed=FALSE;
}
static gboolean managed_games_reconcile_after_exit(gpointer unused){
 (void)unused;
 managed_games.reconcile_id=0;
 if(!managed_games.finished_observed||managed_games.stream_process)
  return G_SOURCE_REMOVE;
 char *helper=managed_games_helper();
 now_games_request_async(helper,"reconcile",managed_games.host,
  managed_games.user,NULL,managed_games_reconciled,NULL);
 g_free(helper);
 return G_SOURCE_REMOVE;
}
static void managed_games_reply(GObject *source,GAsyncResult *result,gpointer data){
 (void)source;
 const char *action=data;
 NowGamesReply answer=NOW_GAMES_BUSY;
 GError *error=NULL;
 gboolean ok=now_games_request_finish(result,&answer,&error);
 if(error)g_error_free(error);
 if(!managed_games.running)return;
 if(!ok){
  if(!managed_games.stopping && !managed_games.status_only)
   managed_games_abort_owned_stream();
  managed_games_finish(managed_games.stopping?
    "STEAM STOP UNCONFIRMED. CHECK HOST STATUS BEFORE RETRY":
    strcmp(action,"reconcile")==0?
    "PREVIOUS STEAM SESSION NOT SAFE TO RECOVER. REVIEW GAMES SETTINGS":
    "GAMES ACCESS UNVERIFIED. CHECK OWNER DEVICE APPROVAL OR HOST STATUS; NO STEAM FALLBACK");
  return;
 }
 if(managed_games.stopping){
  if(answer==NOW_GAMES_IDLE){
   /* The owner explicitly confirmed Stop; close only our stream,
    * leaving any separately opened Moonlight clients untouched. */
   managed_games_abort_owned_stream();
  }
  managed_games_finish(answer==NOW_GAMES_IDLE?
    "STEAM LOBBY STOP CONFIRMED":
    "STEAM STOP NOT CONFIRMED. CHECK HOST STATUS");
  return;
 }
 if(managed_games.status_only){
  if(answer==NOW_GAMES_WOLF_UI_CONNECTED)
   managed_games_finish("AUTHORIZED OWNER DEVICE. WOLF UI CONNECTED");
  else if(answer==NOW_GAMES_NEEDS_WOLF_UI)
   managed_games_finish("OWNER DEVICE APPROVED. CONNECT WOLF UI TO PLAY");
  else if(answer==NOW_GAMES_IN_USE)
   managed_games_finish("OWNER STEAM SESSION ALREADY ACTIVE");
  else if(answer==NOW_GAMES_BUSY)
   managed_games_finish("WOLF CURRENTLY BUSY");
  else
   managed_games_finish("GAMES STATUS UNEXPECTED. NOTHING LAUNCHED");
  return;
 }
 if(strcmp(action,"start")==0){
  if(answer==NOW_GAMES_JOINED){
   managed_games.playing=TRUE;
   managed_games_finish("STEAM JOINED. MONITORING NATURAL EXIT...");
   managed_games.observe_id=g_timeout_add_seconds(5,
    managed_games_observe_timer,NULL);
  }else{
   managed_games_abort_owned_stream();
   managed_games_finish("STEAM LAUNCH UNCONFIRMED. NO AUTOMATIC RETRY");
  }
  return;
 }
 if(strcmp(action,"reconcile")==0){
  if(answer!=NOW_GAMES_IDLE){
   managed_games_finish("STEAM EXIT NOT VERIFIED. OWNER LEASE RETAINED");
   return;
  }
  /* Only after the host confirms *zero sessions/lobbies/writers* and
   * archives our own joined lease may we request fresh status. */
  managed_games_message("PREVIOUS STEAM SESSION FINISHED. RECONNECTING...");
  managed_games_send("status");
  return;
 }
 /* A delayed status must not trigger a new Start after the deadline.
  * A Start already sent above is never automatically repeated. */
 if(g_get_monotonic_time()>=managed_games.deadline){
  managed_games_abort_owned_stream();
  managed_games_finish("GAMES CONNECT TIMEOUT. NO STEAM LAUNCH ATTEMPTED");
  return;
 }
 if(answer==NOW_GAMES_WOLF_UI_CONNECTED){
  /* Wolf can retain a registered session after the local Moonlight process
   * exits. Never interpret that server record as proof of a visible stream.
   * Bruiser must launch and still own the local client before creating Steam. */
  if(managed_games.stream_exited){
   managed_games_finish("MOONLIGHT EXITED. STEAM NOT LAUNCHED");
   return;
  }
  if(!managed_games.stream_process){
   managed_games.opening_ui=TRUE;
   managed_games_message("RECONNECTING MOONLIGHT BEFORE STEAM...");
   if(!managed_games_open_wolf_ui()){
    managed_games_finish("MOONLIGHT COULD NOT OPEN WOLF UI");
    return;
   }
  }
  /* Give a newly started client time to establish its stream, even if
   * Wolf already advertises a stale matching session. */
  if(g_get_monotonic_time()-managed_games.moonlight_started_at<4*G_USEC_PER_SEC){
   managed_games_message("WAITING FOR MOONLIGHT STREAM...");
   managed_games.poll_id=g_timeout_add_seconds(2,managed_games_poll,NULL);
   return;
  }
  if(managed_games.stream_exited || !managed_games.stream_process){
   managed_games_finish("MOONLIGHT EXITED. STEAM NOT LAUNCHED");
   return;
  }
  managed_games_message("MOONLIGHT ACTIVE. REQUESTING STEAM...");
  managed_games_send("start");
  return;
 }
 if(answer==NOW_GAMES_NEEDS_WOLF_UI){
  if(managed_games.stream_exited){
   managed_games_finish("MOONLIGHT EXITED. STEAM NOT LAUNCHED");
   return;
  }
  if(g_get_monotonic_time()>=managed_games.deadline){
   managed_games_abort_owned_stream();
   managed_games_finish("WOLF UI DID NOT CONNECT. NO STEAM LAUNCH ATTEMPTED");
   return;
  }
  if(!managed_games.opening_ui){
   managed_games.opening_ui=TRUE;
   managed_games_message("OPENING MOONLIGHT WOLF UI");
   if(!managed_games_open_wolf_ui()){
    managed_games_finish("MOONLIGHT COULD NOT OPEN WOLF UI");
    return;
   }
  }
  managed_games_message("WAITING FOR AUTHENTICATED WOLF UI STREAM");
  managed_games.poll_id=g_timeout_add_seconds(3,managed_games_poll,NULL);
  return;
 }
 if(answer==NOW_GAMES_IN_USE){
  if(!managed_games.reconciled_once){
   managed_games.reconciled_once=TRUE;
   managed_games_message("CHECKING WHETHER PREVIOUS STEAM SESSION FINISHED...");
   /* Exactly one checked reconciliation attempt. No Wolf stop and no
    * automatic second Create after an ambiguous Start. */
   managed_games_send("reconcile");
   return;
  }
  managed_games_abort_owned_stream();
  managed_games_finish("OWNER STEAM ALREADY IN USE. CHECK SESSION BEFORE RETRY");
 }else if(answer==NOW_GAMES_BUSY){
  managed_games_abort_owned_stream();
  managed_games_finish("WOLF BUSY WITH ANOTHER SESSION. NO STEAM LAUNCH");
 }else{
  managed_games_abort_owned_stream();
  managed_games_finish("UNEXPECTED GAMES STATUS. NO STEAM LAUNCH");
 }
}
static void managed_games_send(const char *action){
 if(!managed_games.running || !managed_games.cancel)return;
 char *helper=managed_games_helper();
 now_games_request_async(helper,action,managed_games.host,
                         managed_games.user,managed_games.cancel,
                         managed_games_reply,(gpointer)action);
 g_free(helper);
}
static void managed_games_begin(gboolean stop,gboolean status_only){
 if(managed_games.running||managed_games.observing||
    managed_games.reconcile_id||
    (!stop && (managed_games.playing||
               managed_games.finished_observed||
               managed_games.stream_process))){
  managed_games_message("GAMES SESSION OR EXIT CHECK ALREADY IN PROGRESS");
  return;
 }
 if(stop && managed_games.playing){
  /* An explicit owner-confirmed Stop is the recovery path. Suspend only
   * our observer; never synthesize Steam exit or archive the lease. */
  if(managed_games.observe_id){
   g_source_remove(managed_games.observe_id);
   managed_games.observe_id=0;
  }
  managed_games.playing=FALSE;
 }
 if(!now_valid_host(cfg[0])||!now_valid_user(cfg[1])){
  managed_games_message("SET SERVER AND SSH USER IN SETTINGS");
  return;
 }
 char *helper=managed_games_helper();
 gboolean helper_ready=g_file_test(helper,G_FILE_TEST_IS_REGULAR);
 g_free(helper);
 if(!helper_ready){
  managed_games_message("MANAGED GAMES HELPER MISSING FROM THIS PACKAGE");
  return;
 }
 char *key=g_build_filename(g_get_home_dir(),".local","share",
   "optiplex-now","games-client","id_ed25519",NULL);
 gboolean has_key=g_file_test(key,G_FILE_TEST_IS_REGULAR);
 g_free(key);
 if(!has_key){
  managed_games_message("MANAGED GAMES REQUIRES RESTRICTED OWNER ACCESS");
  /* Only a real Games launch opens the guided path. Status checks and
   * guarded Stop must remain non-interactive and fail without side effects.
   * This does not grant access or fall back to unrestricted Wolf Steam. */
  if(!stop && !status_only)on_owner_enrollment(NULL,NULL);
  return;
 }
 if(!stop && !status_only && !has_moonlight()){
  on_games_setup(NULL,NULL);return;
 }
 if(!stop){
  /* No existing owned Moonlight process is active for a new Start. */
  memset(&managed_games,0,sizeof managed_games);
 }else{
  /* Preserve the child process handle so a confirmed Stop can close it.
   * No new Steam launch is attempted by this path. */
  managed_games.opening_ui=FALSE;
  managed_games.reconciled_once=FALSE;
  managed_games.finished_observed=FALSE;
 }
 managed_games.running=TRUE;
 managed_games.stopping=stop;
 managed_games.status_only=status_only;
 managed_games.cancel=g_cancellable_new();
 managed_games.deadline=g_get_monotonic_time()+90*G_USEC_PER_SEC;
 g_strlcpy(managed_games.host,cfg[0],sizeof managed_games.host);
 g_strlcpy(managed_games.user,cfg[1],sizeof managed_games.user);
 managed_games_message(stop?"REQUESTING GUARDED OWNER STEAM STOP":
  status_only?"CHECKING OWNER GAMES AUTHORIZATION":
  "CHECKING APPROVED GAMES CONNECTION...");
 managed_games_send(stop?"stop":"status");
}
static void on_managed_games_stop(void *widget,void *data){
 (void)widget;(void)data;
 if(managed_games.running){
  managed_games_message("GAMES REQUEST IN PROGRESS. RETRY WHEN FINISHED");
  return;
 }
 GtkWidget *dialog=gtk_message_dialog_new(GTK_WINDOW(win),GTK_DIALOG_MODAL,
  GTK_MESSAGE_WARNING,GTK_BUTTONS_NONE,
  "Stop the owner's current Steam session?");
 gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
  "This may close a running game. Stop only the session you own.");
 gtk_dialog_add_buttons(GTK_DIALOG(dialog),"Cancel",GTK_RESPONSE_CANCEL,
                        "Stop Steam",GTK_RESPONSE_OK,NULL);
 int response=gtk_dialog_run(GTK_DIALOG(dialog));
 gtk_widget_destroy(dialog);
 if(response==GTK_RESPONSE_OK)managed_games_begin(TRUE,FALSE);
}
static void on_managed_games_check(void *widget,void *data){
 (void)widget;(void)data;
 managed_games_begin(FALSE,TRUE);
}
/* Explicit owner recovery for an interrupted Steam transaction. The host
 * archives an old lease ONLY after zero runtime sessions/lobbies or verified
 * joined-session exit, plus an independent Steam-writer census. No Stop POST. */
static void managed_games_recovery_done(GObject *source,GAsyncResult *result,gpointer unused){
 (void)source;(void)unused;
 NowGamesReply answer=NOW_GAMES_BUSY;
 GError *error=NULL;
 gboolean ok=now_games_request_finish(result,&answer,&error);
 g_clear_error(&error);
 if(!managed_games.running)return;
 if(ok && answer==NOW_GAMES_IDLE){
  managed_games.finished_observed=FALSE;
  managed_games.reconciled_once=FALSE;
  managed_games_finish("IDLE GAMES SESSION RECOVERED. YOU CAN PLAY AGAIN");
 }else
  managed_games_finish("RECOVERY NOT SAFE OR UNAVAILABLE. SESSION PRESERVED");
}
static void on_managed_games_recover(void *widget,void *data){
 (void)widget;(void)data;
 if(managed_games.running||managed_games.observing||managed_games.playing||
    managed_games.stream_process||managed_games.reconcile_id){
  managed_games_message("CLOSE YOUR ACTIVE STREAM BEFORE GAMES RECOVERY");
  return;
 }
 if(!now_valid_host(cfg[0])||!now_valid_user(cfg[1])){
  managed_games_message("SET SERVER AND SSH USER IN SETTINGS");
  return;
 }
 char *helper=managed_games_helper();
 if(!g_file_test(helper,G_FILE_TEST_IS_REGULAR)){
  managed_games_message("MANAGED GAMES HELPER MISSING FROM THIS PACKAGE");
  g_free(helper);
  return;
 }
 char *key=g_build_filename(g_get_home_dir(),".local","share",
   "optiplex-now","games-client","id_ed25519",NULL);
 gboolean has_key=g_file_test(key,G_FILE_TEST_IS_REGULAR);
 g_free(key);
 if(!has_key){
  managed_games_message("RESTRICTED OWNER GAMES ACCESS REQUIRED");
  g_free(helper);
  return;
 }
 managed_games.running=TRUE;
 managed_games.stopping=FALSE;
 managed_games.status_only=TRUE;
 managed_games.cancel=g_cancellable_new();
 g_strlcpy(managed_games.host,cfg[0],sizeof managed_games.host);
 g_strlcpy(managed_games.user,cfg[1],sizeof managed_games.user);
 managed_games_message("CHECKING WOLF AND STEAM BEFORE IDLE SESSION RECOVERY...");
 now_games_request_async(helper,"reconcile",managed_games.host,
  managed_games.user,managed_games.cancel,managed_games_recovery_done,NULL);
 g_free(helper);
}
/* The paired Moonlight identity is the Games authorization for direct
 * streaming on the household host. Restricted host operations remain separate.
 * No launch-mode setting, Wolf UI handoff, or managed SSH fallback. */
static GSubprocess *direct_steam_process=NULL;
static gboolean direct_steam_checking=FALSE;
static gboolean direct_steam_quitting=FALSE;
static const char *direct_steam_quit_result=NULL;
/* Remember the actual paired executable/host, even after Moonlight exits. */
static char *direct_steam_last_host=NULL;
static char *direct_steam_last_command=NULL;
static gboolean direct_steam_last_flatpak=FALSE;
static gboolean direct_steam_last_projector=FALSE;

typedef struct {
 char *host;
 char *commands[4];
 gboolean flatpak[4];
 int count;
 gboolean projector;
 gboolean known_pair;
} DirectSteamLaunch;

static void direct_steam_launch_free(gpointer data){
 DirectSteamLaunch *launch=data;
 for(int i=0;i<launch->count;i++)g_free(launch->commands[i]);
 g_free(launch->host);g_free(launch);
}

static void direct_steam_add(DirectSteamLaunch *launch,const char *command,gboolean flatpak){
 if(!command || !*command || launch->count>=4)return;
 for(int i=0;i<launch->count;i++)
  if(!strcmp(launch->commands[i],command))return;
 int i=launch->count++;
 launch->commands[i]=g_strdup(command);
 launch->flatpak[i]=flatpak;
}

/* Detect the actual 1024x768 display; the older preview's local projector
 * preference is accepted for migration only, not exposed in the UI. */
static gboolean direct_steam_projector(void){
 GdkDisplay *display=gdk_display_get_default();
 if(display){
  GdkMonitor *monitor=gdk_display_get_primary_monitor(display);
  if(!monitor && gdk_display_get_n_monitors(display)==1)
   monitor=gdk_display_get_monitor(display,0);
  if(monitor){
   GdkRectangle geometry;
   gdk_monitor_get_geometry(monitor,&geometry);
   if(geometry.width==1024 && geometry.height==768)return TRUE;
  }
 }
 GKeyFile *file=g_key_file_new();
 char *path=g_build_filename(g_get_user_config_dir(),"optiplex-desk","steam-client.ini",NULL);
 gboolean projector=FALSE;
 if(g_key_file_load_from_file(file,path,G_KEY_FILE_NONE,NULL)){
  char *host=g_key_file_get_string(file,"Steam","host",NULL);
  char *mode=g_key_file_get_string(file,"Steam","profile",NULL);
  projector=host && !strcmp(host,cfg[0]) && !g_strcmp0(mode,"projector");
  g_free(host);g_free(mode);
 }
 g_free(path);g_key_file_unref(file);
 return projector;
}

/* Check installed candidates off the GTK thread. Read-only listing must
 * succeed with the intended host before a stream is started. Never pair,
 * change host data, or retry a potentially successful stream launch here. */
static int direct_steam_find_paired(DirectSteamLaunch *launch){
 for(int i=0;i<launch->count;i++){
  char *argv[10];
  int n=0;
  if(launch->projector){
   argv[n++]="env";argv[n++]="QT_QPA_PLATFORM=xcb";argv[n++]="SDL_VIDEODRIVER=x11";
  }
  argv[n++]=launch->commands[i];
  if(launch->flatpak[i]){
   argv[n++]="run";argv[n++]="com.moonlight_stream.Moonlight";
  }
  argv[n++]="list";argv[n++]=launch->host;argv[n]=NULL;
  char output[16384];
  if(now_run(argv,output,sizeof output,12)==0 && strstr(output,"Steam")){
   return i;
  }
 }
 return -1;
}
static void direct_steam_check(GTask *task,gpointer source,gpointer data,GCancellable *cancel){
 (void)source;(void)cancel;
 DirectSteamLaunch *launch=data;
 int i=direct_steam_find_paired(launch);
 if(i<0 && launch->count){
  /* No PIN dialog: the host verifies this Tailnet owner and approves
   * Moonlight's protocol handshake internally. Try only one preferred
   * client; an unknown result must not trigger another pairing attempt. */
  char *argv[12];
  int n=0;
  if(launch->projector){
   argv[n++]="env";argv[n++]="QT_QPA_PLATFORM=xcb";argv[n++]="SDL_VIDEODRIVER=x11";
  }
  argv[n++]="/usr/bin/python3";
  argv[n++]="/usr/lib/optiplex-now/moonlight-auto-pair.py";
  argv[n++]=launch->host;
  if(launch->flatpak[0]){
   argv[n++]="--mode";argv[n++]="flatpak";
  }else{
   argv[n++]="--executable";argv[n++]=launch->commands[0];
  }
  argv[n]=NULL;
  if(now_run(argv,NULL,0,100)==0)
   i=direct_steam_find_paired(launch);
 }
 g_task_return_int(task,i);
}

static void direct_steam_exited(GObject *source,GAsyncResult *result,gpointer unused){
 (void)unused;
 GError *error=NULL;
 gboolean ok=g_subprocess_wait_check_finish(G_SUBPROCESS(source),result,&error);
 g_clear_error(&error);
 g_clear_object(&direct_steam_process);
 if(direct_steam_quitting){
  /* The quit request may still be in flight; never announce ready early. */
  if(direct_steam_quit_result){
   managed_games_message(direct_steam_quit_result);
   direct_steam_quit_result=NULL;
   direct_steam_quitting=FALSE;
   direct_steam_checking=FALSE;
  }
  return;
 }
 managed_games_message(ok?"MOONLIGHT CLOSED. READY TO PLAY":
  "MOONLIGHT EXITED WITH AN ERROR. CHECK HOST AND CLIENT");
}

static void direct_steam_ready(GObject *source,GAsyncResult *result,gpointer unused){
 (void)source;(void)unused;
 GTask *task=G_TASK(result);
 DirectSteamLaunch *launch=g_task_get_task_data(task);
 int i=g_task_propagate_int(task,NULL);
 direct_steam_checking=FALSE;
 if(strcmp(launch->host,cfg[0])){
  managed_games_message("SERVER CHANGED. CLICK PLAY STEAM AGAIN");return;
 }
 if(i<0 || i>=launch->count){
  managed_games_message("COULD NOT CONNECT STEAM THROUGH TAILSCALE. CHECK SERVER");return;
 }
 if(direct_steam_process || managed_games.running || managed_games.playing ||
    managed_games.observing || managed_games.reconcile_id ||
    managed_games.finished_observed || managed_games.stream_process){
  managed_games_message("GAMES SESSION ALREADY IN PROGRESS");return;
 }
 const gchar *argv[32];
 int n=0;
 argv[n++]=launch->commands[i];
 if(launch->flatpak[i]){
  argv[n++]="run";argv[n++]="com.moonlight_stream.Moonlight";
 }
 argv[n++]="stream";argv[n++]=launch->host;argv[n++]="Steam";
 if(launch->projector){
  /* A plain CLI launch used 1024x768 despite saved custom resolution.
   * Use the physically verified supersampled projector configuration. */
  const gchar *options[]={"--display-mode","borderless","--resolution","1280x960",
   "--fps","60","--bitrate","60000","--video-codec","H.264",
   "--video-decoder","hardware","--no-vsync","--no-frame-pacing",
   "--no-performance-overlay",NULL};
  for(int j=0;options[j];j++)argv[n++]=options[j];
 }
 argv[n]=NULL;
 GSubprocessLauncher *launcher=g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
 if(launch->projector){
  g_subprocess_launcher_setenv(launcher,"QT_QPA_PLATFORM","xcb",TRUE);
  g_subprocess_launcher_setenv(launcher,"SDL_VIDEODRIVER","x11",TRUE);
 }
 GError *error=NULL;
 direct_steam_process=g_subprocess_launcher_spawnv(launcher,argv,&error);
 g_object_unref(launcher);g_clear_error(&error);
 if(!direct_steam_process){
  managed_games_message("COULD NOT START MOONLIGHT");return;
 }
 g_free(direct_steam_last_host);
 direct_steam_last_host=g_strdup(launch->host);
 g_free(direct_steam_last_command);
 direct_steam_last_command=g_strdup(launch->commands[i]);
 direct_steam_last_flatpak=launch->flatpak[i];
 direct_steam_last_projector=launch->projector;
 managed_games_message("OPENING STEAM IN MOONLIGHT...");
 g_subprocess_wait_check_async(direct_steam_process,NULL,direct_steam_exited,NULL);
}

static DirectSteamLaunch *direct_steam_candidates(const char *host,gboolean prefer_previous){
 DirectSteamLaunch *launch=g_new0(DirectSteamLaunch,1);
 launch->host=g_strdup(host);
 launch->projector=direct_steam_projector();
 if(prefer_previous && direct_steam_last_command &&
    !g_strcmp0(host,direct_steam_last_host)){
  launch->projector=direct_steam_last_projector;
  direct_steam_add(launch,direct_steam_last_command,direct_steam_last_flatpak);
  launch->known_pair=TRUE;
  return launch;
 }
 char *native=g_find_program_in_path("moonlight");
 const char *snap=access("/snap/bin/moonlight",X_OK)==0?"/snap/bin/moonlight":NULL;
 const char *portable=find_appimage();
 char *flatpak=g_find_program_in_path("flatpak");
 if(launch->projector)direct_steam_add(launch,snap,FALSE);
 if(!launch->projector && *cfg[9])direct_steam_add(launch,portable,FALSE);
 direct_steam_add(launch,native,FALSE);
 direct_steam_add(launch,snap,FALSE);
 direct_steam_add(launch,portable,FALSE);
 if(flatpak && flatpak_has("com.moonlight_stream.Moonlight"))
  direct_steam_add(launch,flatpak,TRUE);
 g_free(native);g_free(flatpak);
 return launch;
}

static void launch_steam(void){
 if(!now_valid_host(cfg[0])){
  managed_games_message("SET SERVER IN SETTINGS");return;
 }
 if(direct_steam_checking || direct_steam_process || managed_games.running ||
    managed_games.playing || managed_games.observing || managed_games.reconcile_id ||
    managed_games.finished_observed || managed_games.stream_process){
  managed_games_message("GAMES SESSION ALREADY IN PROGRESS");return;
 }
 DirectSteamLaunch *launch=direct_steam_candidates(cfg[0],FALSE);
 if(!launch->count){
  direct_steam_launch_free(launch);
  on_games_setup(NULL,NULL);return;
 }
 direct_steam_checking=TRUE;
 managed_games_message("CONNECTING TO STEAM...");
 GTask *task=g_task_new(NULL,NULL,direct_steam_ready,NULL);
 g_task_set_task_data(task,launch,direct_steam_launch_free);
 g_task_run_in_thread(task,direct_steam_check);
 g_object_unref(task);
}
static void on_play_steam(GtkWidget*w,gpointer data){(void)w;(void)data;launch_steam();}

/* A GameStream quit is a host-app cancellation, not merely closing the
 * video client. Reuse the exact paired client when known; after restart,
 * probe installed clients read-only and make at most ONE quit request.
 * Do not assume a zero exit status proves host shutdown: some Moonlight
 * releases also exit zero when the user dismisses an error dialog. */
static void direct_steam_quit(GTask *task,gpointer source,gpointer data,GCancellable *cancel){
 (void)source;(void)cancel;
 DirectSteamLaunch *launch=data;
 int i=launch->known_pair?0:direct_steam_find_paired(launch);
 if(i<0 || i>=launch->count){g_task_return_int(task,-2);return;}
 char *argv[10];
 int n=0;
 if(launch->projector){
  argv[n++]="env";argv[n++]="QT_QPA_PLATFORM=xcb";argv[n++]="SDL_VIDEODRIVER=x11";
 }
 argv[n++]=launch->commands[i];
 if(launch->flatpak[i]){
  argv[n++]="run";argv[n++]="com.moonlight_stream.Moonlight";
 }
 argv[n++]="quit";argv[n++]=launch->host;argv[n]=NULL;
 /* Bounded wait outside GTK. No second mutating request after timeout. */
 int rc=now_run(argv,NULL,0,35);
 g_task_return_int(task,rc==0?0:-1);
}
static void direct_steam_quit_done(GObject *source,GAsyncResult *result,gpointer unused){
 (void)source;(void)unused;
 DirectSteamLaunch *launch=g_task_get_task_data(G_TASK(result));
 int rc=g_task_propagate_int(G_TASK(result),NULL);
 const char *message=rc==0?
  "QUIT COMMAND FINISHED. TRY PLAY STEAM; HOST STOP NOT INDEPENDENTLY VERIFIED":
  rc==-2?"NO PAIRED MOONLIGHT CLIENT FOUND. NO QUIT SENT":
  "HOST QUIT UNCONFIRMED. CHECK GAMES SETTINGS BEFORE RETRY";
 /* A frozen client can remain alive after Wolf accepts cancellation.
  * Kill ONLY the process owned by this Bruiser instance, never a broad
  * process-name match. Keep Play blocked until its wait callback runs. */
 if(rc!=-2 && direct_steam_process &&
    !g_strcmp0(launch->host,direct_steam_last_host)){
  direct_steam_quit_result=message;
  g_subprocess_force_exit(direct_steam_process);
  return;
 }
 direct_steam_quitting=FALSE;
 direct_steam_checking=FALSE;
 managed_games_message(message);
}
static void on_kill_wolf_stream(GtkWidget *widget,gpointer data){
 (void)widget;(void)data;
 if(direct_steam_checking || managed_games.running){
  managed_games_message("GAMES REQUEST IN PROGRESS. RETRY WHEN FINISHED");
  return;
 }
 if(managed_games.playing || managed_games.stream_process){
  on_managed_games_stop(NULL,NULL);
  return;
 }
 const char *host=direct_steam_process && direct_steam_last_host?
  direct_steam_last_host:cfg[0];
 if(!now_valid_host(host)){
  managed_games_message("SET SERVER IN SETTINGS");return;
 }
 DirectSteamLaunch *launch=direct_steam_candidates(host,TRUE);
 if(!launch->count){
  direct_steam_launch_free(launch);
  managed_games_message("INSTALL OR CONNECT MOONLIGHT FIRST");return;
 }
 direct_steam_checking=TRUE;
 GtkWidget *dialog=gtk_message_dialog_new(GTK_WINDOW(win),GTK_DIALOG_MODAL,
  GTK_MESSAGE_WARNING,GTK_BUTTONS_NONE,"Kill Wolf stream?");
 gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
  "Quit the running app for this paired Moonlight device on %s. "
  "Unsaved game progress may be lost. Other server services will stay on.",launch->host);
 gtk_dialog_add_buttons(GTK_DIALOG(dialog),"Cancel",GTK_RESPONSE_CANCEL,
                        "Kill Wolf Stream",GTK_RESPONSE_OK,NULL);
 gtk_dialog_set_default_response(GTK_DIALOG(dialog),GTK_RESPONSE_CANCEL);
 int response=gtk_dialog_run(GTK_DIALOG(dialog));
 gtk_widget_destroy(dialog);
 if(response!=GTK_RESPONSE_OK){
  direct_steam_checking=FALSE;direct_steam_launch_free(launch);return;
 }
 direct_steam_quitting=TRUE;
 managed_games_message("STOPPING WOLF STREAM...");
 GTask *task=g_task_new(NULL,NULL,direct_steam_quit_done,NULL);
 g_task_set_task_data(task,launch,direct_steam_launch_free);
 g_task_run_in_thread(task,direct_steam_quit);
 g_object_unref(task);
}
static void open_games_settings(GtkWidget*w,gpointer data){
 (void)w;(void)data;
 on_settings(NULL,NULL);
 if(settings_view){
  GtkWidget*stack=g_object_get_data(G_OBJECT(settings_view),"now-settings-stack");
  if(stack)gtk_stack_set_visible_child_name(GTK_STACK(stack),"gaming");
 }
}
static void videos_status_message(const char *message){
 say(message);
 if(videos_status)gtk_label_set_text(GTK_LABEL(videos_status),message);
}
/* The primary Videos action is a verified handoff to Jellyfin in the
 * default browser, just as Games hands off to Moonlight. */
static void videos_open_browser(GtkWidget *unused,gpointer data){
 (void)unused;(void)data;
 now_media_open_videos();
}
static void on_videos_tab(GtkWidget*w,gpointer data){
 (void)w;(void)data;
 now_nav_show_page(main_pages,"videos");
}
/* Music is an optional, browser-authenticated service. Never pass its
 * credentials through Bruiser or assume that it exists on a fresh alpha host. */
static void on_music_tab(GtkWidget*w,gpointer data){
 (void)w;(void)data;
 now_nav_show_page(main_pages,"music");
}

static void launch_desktop(void){launch_wolf_app("OptiPlex Studio Desktop");}
static void launch_torrents(void){open_downloads_page();}
typedef struct {
    GtkWidget *dialog;
    GtkWidget *status;
    GCancellable *cancel;
    guint timeout_id;
    gboolean finished;
} MoonlightInstallUI;

static MoonlightInstallUI *moonlight_install_ui = NULL;

static gboolean moonlight_install_timeout(gpointer data)
{
    MoonlightInstallUI *state = data;
    state->timeout_id = 0;
    g_cancellable_cancel(state->cancel);
    if (state->dialog) {
        gtk_label_set_text(GTK_LABEL(state->status),
                           "INSTALLATION TIMED OUT. STOPPING...");
    }
    return G_SOURCE_REMOVE;
}

static void moonlight_install_destroy(GtkWidget *widget, gpointer data)
{
    (void)widget;
    MoonlightInstallUI *state = data;
    state->dialog = NULL;
    state->status = NULL;
    if (!state->finished) {
        g_cancellable_cancel(state->cancel);
    }
}

static void moonlight_install_response(GtkDialog *dialog, gint response,
                                        gpointer data)
{
    (void)response;
    MoonlightInstallUI *state = data;
    if (state->finished) {
        gtk_widget_destroy(GTK_WIDGET(dialog));
        return;
    }
    gtk_widget_destroy(GTK_WIDGET(dialog)); /* also cancels the active worker */
}

static void moonlight_install_done(GObject *source, GAsyncResult *result,
                                    gpointer data)
{
    (void)source;
    MoonlightInstallUI *state = data;
    GError *error = NULL;
    gboolean installed = now_moonlight_install_finish(result, &error);
    state->finished = TRUE;
    if (state->timeout_id) {
        g_source_remove(state->timeout_id);
        state->timeout_id = 0;
    }

    const char *message = "MOONLIGHT INSTALLED. OPEN IT TO PAIR WITH WOLF.";
    if (!installed) {
        message = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)
            ? "MOONLIGHT INSTALLATION CANCELLED."
            : "MOONLIGHT COULD NOT BE INSTALLED. CHECK YOUR CONNECTION AND FLATPAK.";
    }
    say(message);
    if (games_notice) {
        gtk_label_set_text(GTK_LABEL(games_notice), message);
    }
    if (games_install) {
        gtk_widget_set_sensitive(games_install, TRUE);
        gtk_button_set_label(GTK_BUTTON(games_install),
                             installed ? "OPEN MOONLIGHT" : "INSTALL MOONLIGHT");
    }
    if (state->dialog) {
        gtk_label_set_text(GTK_LABEL(state->status), message);
        GtkWidget *button = gtk_dialog_get_widget_for_response(
            GTK_DIALOG(state->dialog), GTK_RESPONSE_CANCEL);
        if (button) {
            gtk_button_set_label(GTK_BUTTON(button), "Close");
        }
    }
    g_clear_error(&error);
    g_clear_object(&state->cancel);
    moonlight_install_ui = NULL;
    if (!state->dialog) {
        g_free(state);
    }
}

static void moonlight_install_dialog_destroy(GtkWidget *widget, gpointer data)
{
    MoonlightInstallUI *state = data;
    moonlight_install_destroy(widget, data);
    if (state->finished) {
        g_free(state);
    }
}

static void install_moonlight(void)
{
    if (moonlight_install_ui) {
        say("MOONLIGHT INSTALLATION IS ALREADY IN PROGRESS.");
        return;
    }
    if (!now_program_exists("flatpak")) {
        say("FLATPAK IS REQUIRED. INSTALL FLATPAK OR USE A MOONLIGHT APPIMAGE.");
        if (games_notice) {
            gtk_label_set_text(GTK_LABEL(games_notice),
                               "INSTALL FLATPAK OR CHOOSE A MOONLIGHT APPIMAGE.");
        }
        return;
    }
    GtkWidget *parent = games_install ? gtk_widget_get_toplevel(games_install)
                                     : active_setup_wizard;
    if (!parent || !GTK_IS_WINDOW(parent)) {
        parent = win;
    }
    GtkWidget *confirmation = gtk_message_dialog_new(
        GTK_WINDOW(parent), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
        GTK_BUTTONS_NONE, "Install Moonlight on this computer?");
    gtk_message_dialog_format_secondary_text(
        GTK_MESSAGE_DIALOG(confirmation),
        "Bruiser will add the official Flathub remote if needed and "
        "install Moonlight for your Linux account. It may download "
        "Moonlight and runtime dependencies. No administrator password "
        "or terminal is required.");
    gtk_dialog_add_buttons(GTK_DIALOG(confirmation), "Cancel",
                           GTK_RESPONSE_CANCEL, "Install Moonlight",
                           GTK_RESPONSE_OK, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(confirmation), GTK_RESPONSE_CANCEL);
    int response = gtk_dialog_run(GTK_DIALOG(confirmation));
    gtk_widget_destroy(confirmation);
    if (response != GTK_RESPONSE_OK) {
        return;
    }

    MoonlightInstallUI *state = g_new0(MoonlightInstallUI, 1);
    state->cancel = g_cancellable_new();
    moonlight_install_ui = state;
    state->dialog = gtk_dialog_new_with_buttons(
        "Installing Moonlight", GTK_WINDOW(parent), GTK_DIALOG_MODAL,
        "Cancel installation", GTK_RESPONSE_CANCEL, NULL);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(state->dialog));
    gtk_container_set_border_width(GTK_CONTAINER(area), 20);
    state->status = gtk_label_new(
        "INSTALLING MOONLIGHT FROM FLATHUB. THIS MAY TAKE SEVERAL MINUTES.");
    gtk_label_set_line_wrap(GTK_LABEL(state->status), TRUE);
    gtk_box_pack_start(GTK_BOX(area), state->status, FALSE, FALSE, 12);
    g_signal_connect(state->dialog, "response",
                     G_CALLBACK(moonlight_install_response), state);
    g_signal_connect(state->dialog, "destroy",
                     G_CALLBACK(moonlight_install_dialog_destroy), state);
    gtk_widget_show_all(state->dialog);
    if (games_install) {
        gtk_widget_set_sensitive(games_install, FALSE);
    }
    say("INSTALLING MOONLIGHT...");
    state->timeout_id = g_timeout_add_seconds(900, moonlight_install_timeout, state);
    now_moonlight_install_async(state->cancel, moonlight_install_done, state);
}
/* The bridge is host-local behind trusted SSH. Never block GTK while querying it. */
typedef struct {
    GtkWidget *dialog;
    GtkWidget *clients;
    GtkWidget *pin_entry;
    GtkWidget *status;
    GtkWidget *refresh_button;
    GtkWidget *authorize_button;
    GCancellable *cancellable;
    guint timeout_id;
    guint auto_refresh_id;
    gint64 auto_refresh_deadline;
    gboolean busy;
    gboolean closed;
    gboolean pairing;
    char host[512];
    char user[512];
    NowWolfPending pending[NOW_WOLF_MAX_PENDING];
    int count;
} WolfPairUI;

static void wolf_ui_free(WolfPairUI *state)
{
    if (state->timeout_id) {
        g_source_remove(state->timeout_id);
    }
    if (state->auto_refresh_id) {
        g_source_remove(state->auto_refresh_id);
    }
    g_clear_object(&state->cancellable);
    g_free(state);
}

static void wolf_ui_close(WolfPairUI *state)
{
    if (state->closed) {
        return;
    }
    state->closed = TRUE;
    if (state->auto_refresh_id) {
        g_source_remove(state->auto_refresh_id);
        state->auto_refresh_id = 0;
    }
    if (state->cancellable) {
        g_cancellable_cancel(state->cancellable);
    }
    gtk_widget_destroy(state->dialog);

    /* An outstanding GTask still owns a pointer to this state. */
    if (!state->busy) {
        wolf_ui_free(state);
    }
}

static gboolean wolf_ui_timeout(gpointer data)
{
    WolfPairUI *state = data;
    state->timeout_id = 0;
    if (!state->closed && state->cancellable) {
        g_cancellable_cancel(state->cancellable);
    }
    return G_SOURCE_REMOVE;
}

static void wolf_ui_finished(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    WolfPairUI *state = data;
    GError *error = NULL;
    char *reply = now_wolf_request_finish(result, &error);
    gboolean pairing = state->pairing;

    state->busy = FALSE;
    if (state->timeout_id) {
        g_source_remove(state->timeout_id);
        state->timeout_id = 0;
    }
    g_clear_object(&state->cancellable);

    if (state->closed) {
        g_free(reply);
        g_clear_error(&error);
        wolf_ui_free(state);
        return;
    }

    gtk_widget_set_sensitive(state->refresh_button, TRUE);
    gtk_widget_set_sensitive(state->authorize_button, TRUE);

    if (!reply) {
        gtk_label_set_text(GTK_LABEL(state->status),
            g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)
            ? "Pairing request timed out or was cancelled. Refresh and retry."
            : "Cannot reach pairing helper. Check the owner's Tailscale pairing service (or Advanced SSH fallback).");
        if (pairing) {
            state->count = 0;
            gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(state->clients));
        }
        g_clear_error(&error);
        return;
    }

    if (!pairing) {
        state->count = now_wolf_parse_pending(reply, state->pending,
                                               NOW_WOLF_MAX_PENDING);
        if (state->count < 0) {
            state->count = 0;
            gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(state->clients));
            gtk_label_set_text(GTK_LABEL(state->status),
                "Invalid or ambiguous pending clients. Refresh to retry.");
        } else {
            /* A refreshed index can refer to a different client. Clear old
             * selection and require approval of the current candidate list. */
            GtkComboBox *combo = GTK_COMBO_BOX(state->clients);
            gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(state->clients));
            for (int i = 0; i < state->count; i++) {
                gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(state->clients),
                                                state->pending[i].client_ip);
            }
            if (state->count == 1) {
                gtk_combo_box_set_active(combo, 0);
            } else {
                gtk_combo_box_set_active(combo, -1);
            }
            if (state->count && state->auto_refresh_id) {
                g_source_remove(state->auto_refresh_id);
                state->auto_refresh_id = 0;
            }
            gtk_label_set_text(GTK_LABEL(state->status), state->count
                ? "Select the intended Moonlight device, then authorize."
                : "Waiting for Moonlight device. Searching automatically...");
        }
    } else {
        /* The Python SSH bridge validates the host's success response and
         * exits nonzero if authorization failed. Do not parse JSON by substring. */
        gtk_entry_set_text(GTK_ENTRY(state->pin_entry), "");
        g_free(reply);
        say("MOONLIGHT PAIRED");
        wolf_ui_close(state);
        return;
    }
    g_free(reply);
}

static void wolf_ui_start(WolfPairUI *state, const char *action, const char *payload)
{
    if (state->closed || state->busy) {
        return;
    }
    state->busy = TRUE;
    state->pairing = strcmp(action, "pair") == 0;
    state->cancellable = g_cancellable_new();
    gtk_widget_set_sensitive(state->refresh_button, FALSE);
    gtk_widget_set_sensitive(state->authorize_button, FALSE);
    gtk_label_set_text(GTK_LABEL(state->status),
        state->pairing ? "Authorizing selected client..." : "Finding pending Moonlight clients...");

    state->timeout_id = g_timeout_add_seconds(20, wolf_ui_timeout, state);
    now_wolf_request_async("/usr/lib/optiplex-now/wolf-pair-client.py",
                           action, state->host, state->user, payload,
                           state->cancellable, wolf_ui_finished, state);
}

/* Poll only while awaiting a candidate, for at most three minutes. Requests
 * are serialized by wolf_ui_start and approval always requires the owner. */
static gboolean wolf_ui_auto_refresh(gpointer data)
{
    WolfPairUI *state = data;
    if (state->closed) {
        state->auto_refresh_id = 0;
        return G_SOURCE_REMOVE;
    }
    if (g_get_monotonic_time() >= state->auto_refresh_deadline) {
        state->auto_refresh_id = 0;
        if (!state->busy && state->count == 0) {
            gtk_label_set_text(GTK_LABEL(state->status),
                "No client found. Use Refresh Now to search again.");
        }
        return G_SOURCE_REMOVE;
    }
    if (!state->busy && state->count == 0) {
        wolf_ui_start(state, "pending-text", NULL);
    }
    return G_SOURCE_CONTINUE;
}

static void wolf_ui_response(GtkDialog *dialog, gint response, gpointer data)
{
    (void)dialog;
    WolfPairUI *state = data;
    if (response != 1 && response != GTK_RESPONSE_OK) {
        wolf_ui_close(state);
        return;
    }
    if (state->busy || state->closed) {
        return;
    }

    if (response == 1) {
        state->count = 0;
        gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(state->clients));
        wolf_ui_start(state, "pending-text", NULL);
        return;
    }

    int selected = gtk_combo_box_get_active(GTK_COMBO_BOX(state->clients));
    const char *pin = gtk_entry_get_text(GTK_ENTRY(state->pin_entry));
    char payload[256] = {0};
    if (selected < 0 || selected >= state->count ||
        !now_wolf_make_pair_payload(&state->pending[selected], pin,
                                    payload, sizeof payload)) {
        gtk_label_set_text(GTK_LABEL(state->status),
                           "Select a valid pending Moonlight device.");
        return;
    }

    wolf_ui_start(state, "pair", payload);
    memset(payload, 0, sizeof payload);
}

static void wolf_pair_dialog(const char *generated_pin, GtkWindow *parent)
{
    WolfPairUI *state = g_new0(WolfPairUI, 1);
    g_strlcpy(state->host, cfg[0], sizeof state->host);
    g_strlcpy(state->user, cfg[1], sizeof state->user);

    GtkWidget *dialog = gtk_dialog_new_with_buttons(
        "Connect to Game Host", parent ? parent : GTK_WINDOW(win), GTK_DIALOG_MODAL,
        "Cancel", GTK_RESPONSE_CANCEL, "Refresh Now", 1,
        "Authorize Device", GTK_RESPONSE_OK, NULL);
    state->dialog = dialog;
    state->refresh_button = gtk_dialog_get_widget_for_response(GTK_DIALOG(dialog), 1);
    state->authorize_button =
        gtk_dialog_get_widget_for_response(GTK_DIALOG(dialog), GTK_RESPONSE_OK);

    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    GtkWidget *hint = gtk_label_new(
        "Bruiser is searching for this device. Select it when it appears and "
        "approve it here. Refresh Now is available if needed.");
    gtk_label_set_line_wrap(GTK_LABEL(hint), TRUE);
    gtk_box_pack_start(GTK_BOX(content), hint, FALSE, FALSE, 8);

    state->clients = gtk_combo_box_text_new();
    gtk_box_pack_start(GTK_BOX(content), state->clients, FALSE, FALSE, 6);
    state->pin_entry = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(state->pin_entry), generated_pin);
    gtk_editable_set_editable(GTK_EDITABLE(state->pin_entry), FALSE);
    gtk_box_pack_start(GTK_BOX(content), state->pin_entry, FALSE, FALSE, 6);
    state->status = gtk_label_new("Waiting for pairing request.");
    gtk_label_set_line_wrap(GTK_LABEL(state->status), TRUE);
    gtk_box_pack_start(GTK_BOX(content), state->status, FALSE, FALSE, 6);

    g_signal_connect(dialog, "response", G_CALLBACK(wolf_ui_response), state);
    /* Temporary pairing dialog only: avoid being buried behind Moonlight's
     * PIN window. The hint ends as soon as pairing is approved or cancelled. */
    gtk_window_set_keep_above(GTK_WINDOW(dialog), TRUE);
    gtk_widget_show_all(dialog);
    gtk_window_present(GTK_WINDOW(dialog));
    state->auto_refresh_deadline = g_get_monotonic_time() + 3 * 60 * G_USEC_PER_SEC;
    state->auto_refresh_id = g_timeout_add_seconds(3, wolf_ui_auto_refresh, state);
    wolf_ui_start(state, "pending-text", NULL);
}
/* Enrollment stays an explicit user action. This helper accepts the wizard's
 * staged host/user directly, so a fresh install need not prematurely save
 * connection settings or grant ordinary SSH access just to request approval. */
static void open_owner_enrollment_for(const char *host,const char *user){
 if(!now_valid_host(host)||!now_valid_user(user)){
  say("ENTER A VALID SERVER ADDRESS AND SSH USER TO REQUEST APPROVAL");
  return;
 }
 gchar *argv[]={"/usr/bin/python3",
  "/usr/lib/optiplex-now/owner-enroll-ui.py",(gchar *)host,(gchar *)user,NULL};
 GError *error=NULL;
 if(!g_spawn_async(NULL,argv,NULL,G_SPAWN_DEFAULT,NULL,NULL,NULL,&error)){
  say("OWNER ENROLLMENT WINDOW UNAVAILABLE; CHECK INSTALLATION");
  g_clear_error(&error);
 }
}
static void on_owner_enrollment(GtkWidget*w,gpointer data){
 (void)w;(void)data;
 if(!now_valid_host(cfg[0])||!now_valid_user(cfg[1])){
  say("SET AN APPROVED OWNER SERVER IN SETTINGS FIRST");
  open_games_settings(NULL,NULL);
  return;
 }
 open_owner_enrollment_for(cfg[0],cfg[1]);
}
static void pair_wolf(GtkWidget *origin){
 if(!has_moonlight()){say("INSTALL MOONLIGHT FIRST");return;}
 if(!now_valid_host(cfg[0])){say("SET SERVER IN SETTINGS");return;}
 unsigned int random_value=0;
 if(getrandom(&random_value,sizeof random_value,0)!=(ssize_t)sizeof random_value){say("CANNOT GENERATE PAIRING PIN");return;}
 char pin[5];snprintf(pin,sizeof pin,"%04u",random_value%10000);
 const char*appimage=find_appimage();
 const gchar*native[]={"moonlight","pair",cfg[0],"--pin",pin,NULL};
 const gchar*portable[]={appimage,"pair",cfg[0],"--pin",pin,NULL};
 const gchar*flat[]={"flatpak","run","com.moonlight_stream.Moonlight","pair",cfg[0],"--pin",pin,NULL};
 int mode=moonlight_mode();
 const gchar*const*args=mode==1?portable:mode==2?native:flat;
 GError*error=NULL;
 GSubprocess*process=g_subprocess_newv(args,G_SUBPROCESS_FLAGS_STDOUT_SILENCE|G_SUBPROCESS_FLAGS_STDERR_SILENCE,&error);
 if(!process){g_clear_error(&error);say("MOONLIGHT PAIRING COULD NOT START");memset(pin,0,sizeof pin);return;}
 say("MOONLIGHT PAIRING STARTED");
 GtkWidget *toplevel = origin ? gtk_widget_get_toplevel(origin) : win;
 wolf_pair_dialog(pin, GTK_IS_WINDOW(toplevel) ? GTK_WINDOW(toplevel) : GTK_WINDOW(win));
 memset(pin,0,sizeof pin);
 /* Leave Moonlight alive long enough to finish the certificate exchange after Wolf approves. */
 g_object_unref(process);
}
static void on_games_action(void*w,void*arg){
 int resp=(int)(long)arg;
 if(resp==101){if(has_moonlight())open_moonlight();else install_moonlight();}
 else if(resp==102)open_moonlight();
 else if(resp==105)choose_appimage();
 else if(resp==106)on_owner_enrollment(NULL,NULL);
 else if(resp==103)pair_wolf(w);
 else if(resp==104){
   if(!now_valid_host(cfg[0])||!now_valid_user(cfg[1])){
     if(games_notice)gtk_label_set_text(GTK_LABEL(games_notice),"CHECK SERVER SETTINGS");
   }else{
     if(games_notice)gtk_label_set_text(GTK_LABEL(games_notice),"LOOKING FOR WOLF PAIRING PAGE");
     begin_job(5);
   }
 }
 if(games_state)gtk_label_set_text(GTK_LABEL(games_state),moonlight_mode_name());
 if(games_install){gtk_button_set_label(GTK_BUTTON(games_install),has_moonlight()?"OPEN MOONLIGHT":"INSTALL MOONLIGHT");}
}
/* Only reached after an explicit confirmation. SSH/sudo authenticate in a
 * terminal; credentials never enter launcher configuration or shell arguments. */
static void on_restart_streaming(void *w, void *parent) {
 (void)w;
 void *owner=parent?parent:win;
 if(!now_valid_host(cfg[0])||!now_valid_user(cfg[1])){
   preset_alert(owner,"Server settings needed","Set the host and SSH user in Settings first.");return;
 }
 GtkWidget*d=gtk_dialog_new_with_buttons("Restart streaming service?",GTK_WINDOW(owner),1,
   "Cancel",GTK_RESPONSE_CANCEL,"Restart streaming",GTK_RESPONSE_OK,NULL);
 gtk_dialog_set_default_response(GTK_DIALOG(d),GTK_RESPONSE_CANCEL);
 GtkWidget*area=gtk_dialog_get_content_area(GTK_DIALOG(d));
 GtkWidget*msg=gtk_label_new("This will disconnect active streaming sessions.\nSave your game first. The server itself will stay on.");
 gtk_container_set_border_width(GTK_CONTAINER(area),20);gtk_label_set_line_wrap(GTK_LABEL(msg),1);gtk_container_add(GTK_CONTAINER(area),msg);
 gtk_widget_show_all(d);int response=gtk_dialog_run(GTK_DIALOG(d));gtk_widget_destroy(d);
 if(response!=GTK_RESPONSE_OK)return;
 char *args[]={"/usr/lib/optiplex-now/restart-streaming",cfg[0],cfg[1],NULL};
 if(terminal_launch(args))say("Streaming restart opened in terminal. Check its result before reconnecting.");
 else preset_alert(owner,"Terminal unavailable","Install a supported terminal to authenticate the streaming restart.");
}

static void on_games_setup(void*w,void*p){(void)w;
 GtkWidget*d=gtk_dialog_new_with_buttons("Bruiser | Streaming Settings",GTK_WINDOW(p?p:win),1,"CLOSE",GTK_RESPONSE_CANCEL,NULL);
 gtk_window_set_default_size(GTK_WINDOW(d),540,580);
 gtk_window_set_resizable(GTK_WINDOW(d),TRUE);
 GtkWidget*area=gtk_dialog_get_content_area(GTK_DIALOG(d));
 GtkWidget*col=gtk_box_new(GTK_ORIENTATION_VERTICAL,11);
 GtkWidget*scroll=gtk_scrolled_window_new(NULL,NULL);
 gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
 gtk_widget_set_hexpand(scroll,TRUE);
 gtk_widget_set_vexpand(scroll,TRUE);
 gtk_box_pack_start(GTK_BOX(area),scroll,TRUE,TRUE,0);
 gtk_container_set_border_width(GTK_CONTAINER(col),14);gtk_container_add(GTK_CONTAINER(scroll),col);
 add(col,label("MOONLIGHT + WOLF","modalheading"),0);
 games_state=label(moonlight_mode_name(),"gameshint");add(col,games_state,0);
 GtkWidget*address=label("","helper");char text[600];snprintf(text,sizeof text,"WOLF HOST   %s",*cfg[0]?cfg[0]:"SET SERVER IP IN SETTINGS");gtk_label_set_text(GTK_LABEL(address),text);gtk_label_set_line_wrap(GTK_LABEL(address),TRUE);add(col,address,0);
 GtkWidget*explanation=label("Moonlight pairing and managed owner Games access are separate. Direct Steam streaming requires Moonlight pairing. Managed host controls and private Downloads require separate owner approval. Remote owner pairing requires the opt-in Tailscale host service; the legacy path needs preapproved owner SSH.","helper");
 gtk_label_set_line_wrap(GTK_LABEL(explanation),TRUE);
 gtk_label_set_max_width_chars(GTK_LABEL(explanation),56);
 add(col,explanation,0);
 games_install=button(has_moonlight()?"OPEN MOONLIGHT":"INSTALL MOONLIGHT","setupaction");
 g_signal_connect_data(games_install,"clicked",(GCallback)on_games_action,(void*)(long)101,NULL,0);add(col,games_install,0);
 GtkWidget*choose=button("USE APPIMAGE","setupaction");
 g_signal_connect_data(choose,"clicked",(GCallback)on_games_action,(void*)(long)105,NULL,0);add(col,choose,0);
 GtkWidget*pairbutton=button("CONNECT TO GAME HOST","setupaction");
 g_signal_connect_data(pairbutton,"clicked",(GCallback)on_games_action,(void*)(long)103,NULL,0);add(col,pairbutton,0);
 GtkWidget*request_owner=button("APPROVE THIS DEVICE (OWNER QR)","setupaction");
 g_signal_connect_data(request_owner,"clicked",(GCallback)on_games_action,
   (void*)(long)106,NULL,0);add(col,request_owner,0);
 GtkWidget*pin=button("OPEN WOLF PIN","setupaction");
 g_signal_connect_data(pin,"clicked",(GCallback)on_games_action,(void*)(long)104,NULL,0);add(col,pin,0);
 GtkWidget*restart=button("Restart streaming service…","setupaction");
 g_signal_connect_data(restart,"clicked",(GCallback)on_restart_streaming,d,NULL,0);add(col,restart,0);
 GtkWidget*check=button("CHECK OWNER GAMES ACCESS","setupaction");
 g_signal_connect_data(check,"clicked",(GCallback)on_managed_games_check,NULL,NULL,0);add(col,check,0);
 GtkWidget*recover=button("RECOVER IDLE GAMES SESSION","setupaction");
 g_signal_connect_data(recover,"clicked",(GCallback)on_managed_games_recover,NULL,NULL,0);add(col,recover,0);
 GtkWidget*recover_hint=label("If a failed launch is stuck, verify Wolf and Steam are idle and safely archive its session record. Refuses while a game or unknown stream is active.","helper");
 gtk_label_set_line_wrap(GTK_LABEL(recover_hint),TRUE);add(col,recover_hint,0);
 GtkWidget*stop=button("STOP OWNER STEAM (CONFIRM)","setupaction");
 g_signal_connect_data(stop,"clicked",(GCallback)on_managed_games_stop,NULL,NULL,0);add(col,stop,0);
 games_notice=label("","gameshint");gtk_label_set_line_wrap(GTK_LABEL(games_notice),TRUE);add(col,games_notice,0);
 gtk_widget_show_all(d);gtk_dialog_run(GTK_DIALOG(d));
 games_notice=NULL;games_state=NULL;games_install=NULL;gtk_widget_destroy(d);
}
/* COSMIC Files may launch in Home when supplied a remote SFTP URI.
 * Mount it through GVFS first, then hand COSMIC an actual local FUSE path.
 * Traditional GTK and KDE file managers can still accept their SFTP URIs. */
static void open_remote_files(void){
 if(!now_valid_host(cfg[0])||!now_valid_user(cfg[1])){say("SET SERVER AND SSH USER IN SETTINGS");return;}
 if(now_program_exists("cosmic-files")){
   const char*helper="/usr/lib/optiplex-now/open-remote-files";
   if(access(helper,X_OK)!=0){
      say("FILES HELPER MISSING. REINSTALL Bruiser");return;
   }
   char*args[]={(char*)helper,cfg[0],cfg[1],NULL};
   now_launch(args);say("CONNECTING TO SERVER FILES");return;
 }
 char url[640];snprintf(url,sizeof url,"sftp://%s@%s/",cfg[1],cfg[0]);
 const char*managers[]={"thunar","nemo","nautilus","dolphin","caja","pcmanfm"};
 for(unsigned i=0;i<sizeof managers/sizeof managers[0];i++){
   if(now_program_exists(managers[i])){
      char*args[]={(char*)managers[i],url,NULL};now_launch(args);say("OPENING SERVER FILES");return;
   }
 }
 if(now_program_exists("gio")){char*args[]={"gio","open",url,NULL};now_launch(args);say("OPENING SFTP LOCATION");return;}
 say("NO SFTP-CAPABLE FILE MANAGER FOUND");
}
static void open_web_gaming_path(const char*suffix){
  if(!*cfg[16] || !now_safe_preset_url(cfg[16])){say("SET WEB GAMING URL IN SETTINGS");return;}
  size_t n=strlen(cfg[16]);while(n>0 && cfg[16][n-1]=='/')n--;
  char url[768];
  if(snprintf(url,sizeof url,"%.*s%s",(int)n,cfg[16],suffix)>=(int)sizeof url){say("WEB GAMING URL TOO LONG");return;}
  browser_open(url);
}
static void on_web_gaming_settings(void*w,void*p){(void)w;(void)p;open_web_gaming_path("/settings");}
/* Opens a deliberately interactive, SSH-backed server maintenance menu.
 * The client has no Docker privileges and does not manage Wolf itself. */
static void on_web_gaming_maintenance(void*w,void*p){
 (void)w;(void)p;
 if(!now_valid_host(cfg[0])||!now_valid_user(cfg[1])){say("SET SERVER AND SSH USER IN SETTINGS");return;}
 const char*helper="/usr/lib/optiplex-now/web-gaming-maintenance";
 if(access(helper,X_OK)!=0){say("WEB MAINTENANCE HELPER MISSING. REINSTALL Bruiser");return;}
 char*args[]={(char*)helper,cfg[0],cfg[1],NULL};
 if(terminal_launch(args))say("WEB MAINTENANCE OPENED IN TERMINAL. SERVER HELPER REQUIRED.");
 else preset_alert(win,"Maintenance unavailable","No terminal emulator found. Install a terminal and retry.");
}
static void on_web_gaming_admin(void*w,void*p){
 (void)w;(void)p;
 if(!now_valid_host(cfg[0])||!now_valid_user(cfg[1])){say("SET SERVER AND SSH USER IN SETTINGS");return;}
 const char*helper="/usr/lib/optiplex-now/open-web-gaming-admin";
 if(access(helper,X_OK)!=0){say("WEB ADMIN HELPER MISSING. REINSTALL Bruiser");return;}
 char*args[]={(char*)helper,cfg[0],cfg[1],NULL};
 now_launch(args);
 say("OPENING WEB GAMING ADMIN VIA SSH");
}
/* Open WebUI is the Bruiser front end; Ollama and SearXNG remain separate.
 * Default to the user's configured host, not a machine-specific fixed IP. */
static int bruiser_url(char *out,size_t cap,int admin){
 char base[640];
 if(*cfg[14]){
   if(!now_safe_preset_url(cfg[14]))return 0;
   safe_copy(base,sizeof base,cfg[14]);
 }else{
   if(!now_valid_host(cfg[0]))return 0;
   snprintf(base,sizeof base,"http://%s:3000",cfg[0]);
 }
 size_t n=strlen(base);
 while(n>0&&base[n-1]=='/')base[--n]=0;
 if(admin)snprintf(out,cap,"%s/admin/settings",base);
 else safe_copy(out,cap,base);
 return 1;
}
static void on_bruiser_ai(void*w,void*p){
 (void)w;(void)p;
 char url[720];
 if(!bruiser_url(url,sizeof url,0)){say("SET SERVER OR BRUISER URL IN SETTINGS");return;}
 browser_open(url);
}
static void on_bruiser_admin(void*w,void*p){
 (void)w;(void)p;
 char url[720];
 if(!bruiser_url(url,sizeof url,1)){say("SET SERVER OR BRUISER URL IN SETTINGS");return;}
 browser_open(url);
 say("BRUISER ADMIN REQUIRES OPEN WEBUI ADMIN ACCOUNT");
}
static void open_downloads_page(void){
 now_nav_show_page(main_pages,"downloads");
 now_downloads_open(cfg[0],cfg[1],cfg[7]);
 /* New nested Downloads stacks must be allocated before their first paint. */
 now_nav_relayout_page(gtk_stack_get_child_by_name(GTK_STACK(main_pages),"downloads"));
}
static void on_downloads_tab(GtkWidget *widget,gpointer unused){
 (void)widget;(void)unused;
 open_downloads_page();
}
static void on_tile(void*widget,void*data){(void)widget;int n=(int)(long)data;
 if(n==0){
   launch_steam();
 }else if(n==1)on_videos_tab(NULL,NULL);
 else if(n==2)on_music_tab(NULL,NULL);
 else if(n==4)launch_torrents();
 else if(n==3)open_remote_files();
 else if(n==5)launch_ssh(0);
 else if(n==6)launch_desktop();
 else if(n==7)open_web_gaming_path("/?launch=steam");
 else if(n==8)on_bruiser_ai(NULL,NULL);
 
}
static void reflow(int width) {
 static int last_metric_columns=0;
 int cols=width>=600?4:2;
 int pcols=width>=560?3:2;
 /* Two core-metric columns and full-width storage below 720px. The
  * three power controls use at most two columns below 560px. */
 int metric_cols=width>=720?3:2;
 if(cols==last_columns && pcols==last_power_columns &&
    metric_cols==last_metric_columns)return;
 if(metric_cols!=last_metric_columns && main_pages){
   GtkWidget *metrics=g_object_get_data(G_OBJECT(main_pages),"now-dashboard-metrics");
   GtkWidget *storage=g_object_get_data(G_OBJECT(main_pages),"now-dashboard-storage");
   if(GTK_IS_GRID(metrics) && GTK_IS_WIDGET(storage)){
     g_object_ref(storage);
     if(gtk_widget_get_parent(storage))
       gtk_container_remove(GTK_CONTAINER(metrics),storage);
     if(metric_cols==3)
       gtk_grid_attach(GTK_GRID(metrics),storage,2,0,1,2);
     else
       gtk_grid_attach(GTK_GRID(metrics),storage,0,2,2,1);
     g_object_unref(storage);
     gtk_widget_show_all(metrics);
     last_metric_columns=metric_cols;
   }
 }
 if(cols!=last_columns){
   last_columns=cols;
   /* Move each action to exactly one section without destroying its widget. */
   for(int i=0;i<8;i++){
     if(i==0 || i==1 || i==4)continue; /* direct tabs */
     g_object_ref(tiles[i]);
     void*parent=gtk_widget_get_parent(tiles[i]);
     if(parent)gtk_container_remove(GTK_CONTAINER(parent),tiles[i]);
   }
   int primary=0;
   for(int i=0;i<8;i++){
     if(i==0 || i==1 || i==4)continue;
     int pos=primary++;
     gtk_grid_attach(GTK_GRID(grid),tiles[i],pos%cols,pos/cols,1,1);
     g_object_unref(tiles[i]);
   }
   gtk_widget_show_all(grid);
 }
 if(pcols!=last_power_columns){
   last_power_columns=pcols;
   for(int i=0;i<3;i++){g_object_ref(powers[i]);if(gtk_widget_get_parent(powers[i]))gtk_container_remove(GTK_CONTAINER(power_grid),powers[i]);}
   for(int i=0;i<3;i++){gtk_grid_attach(GTK_GRID(power_grid),powers[i],i%pcols,i/pcols,1,1);g_object_unref(powers[i]);}
   gtk_widget_show_all(power_grid);
 }
}
static gboolean save_window_geometry(gpointer unused){
 (void)unused;
 geometry_save_timer=0;
 now_ui_state_save();
 return G_SOURCE_REMOVE;
}
static gboolean on_window_configure(GtkWidget*widget,GdkEventConfigure*event,gpointer unused){
 (void)unused;
 if(!gtk_widget_get_mapped(widget))return FALSE;
 GdkWindow *surface=gtk_widget_get_window(widget);
 if(!surface)return FALSE;
 GdkWindowState state=gdk_window_get_state(surface);
 if(state&(GDK_WINDOW_STATE_MAXIMIZED|GDK_WINDOW_STATE_FULLSCREEN))return FALSE;
 if(event->width>=480 && event->height>=360){
  now_ui_state_remember_size(event->width,event->height);
  if(geometry_save_timer)g_source_remove(geometry_save_timer);
  geometry_save_timer=g_timeout_add(650,save_window_geometry,NULL);
 }
 return FALSE;
}
static void on_size(void*widget,void*allocation,void*unused) {
 (void)widget;(void)unused;
 /* GtkAllocation layout: x,y,width,height */
 const int *bounds=(const int*)allocation;int w=bounds[2];
 if(w>0)reflow(w);
}
/* Single instance: selecting the normal app launcher while running in the
 * tray brings the existing window back, rather than adding a second icon. */
static gboolean tray_finish_restore(void *unused){
 (void)unused;
 if(win){
   gtk_window_deiconify(GTK_WINDOW(win));
   gtk_widget_show_all(win);
   gtk_window_present(GTK_WINDOW(win));
 }
 tray_restoring=0;
 return 0;
}
static void tray_show_window(void){
 if(!win)return;
 tray_restoring=1;
 /* On XFCE, hidden maximized/fullscreen windows can reopen as an unresizable
  * screen-filling surface. The tray is a normal-window restore action. */
 gtk_window_unfullscreen(GTK_WINDOW(win));
 gtk_window_unmaximize(GTK_WINDOW(win));
 gtk_window_set_resizable(GTK_WINDOW(win),TRUE);
 gtk_window_deiconify(GTK_WINDOW(win));gtk_widget_show_all(win);gtk_window_present(GTK_WINDOW(win));
 /* Some XFCE window managers send the iconified-state event after restore.
  * Present a second time once that event has been processed. */
 g_timeout_add(140,tray_finish_restore,NULL);
}
static gboolean reopen_check(void *unused){
 (void)unused;if(now_instance_reopen_pending())tray_show_window();return 1;
}
/* Don't leave an invisible process behind if the desktop has no tray. */
static gboolean can_minimize_to_tray(void){return using_status_notifier ? tray_available : (tray_icon && gtk_status_icon_is_embedded(GTK_STATUS_ICON(tray_icon)));}
static gboolean close_to_tray(void *widget,void*event,void*unused){
 (void)widget;(void)event;(void)unused;
 if(can_minimize_to_tray()){gtk_widget_hide(win);return 1;}
 return 0;
}
/* This matches GdkEventWindowState on GTK3. */
typedef struct {int type;void*window;signed char send_event;int changed_mask;int new_window_state;} TrayWindowStateEvent;
static gboolean minimize_to_tray(void *widget,void*event,void*unused){
 (void)widget;(void)unused;
 const TrayWindowStateEvent *e=event;
 if(e && !tray_restoring && (e->changed_mask & 2) && (e->new_window_state & 2) && can_minimize_to_tray()){
   gtk_widget_hide(win);
 }
 return 0;
}
static void on_window_destroy(void*widget,void*unused){
 (void)widget;(void)unused;
 if(geometry_save_timer){g_source_remove(geometry_save_timer);geometry_save_timer=0;}
 now_ui_state_save();
 gtk_main_quit();
}

static void on_pair_click(void*w,void*p){
 (void)w; PairContext*c=p;
 for(int i=0;i<5;i++){
   const char*v=gtk_entry_get_text(GTK_ENTRY(c->inputs[i]));
   if(strchr(v,'\n')||strchr(v,'\r'))return;
   safe_copy(cfg[i],512,v);
 }
 config_save();pair(c->relay);
}
static void on_games_setup_from_settings(void*w,void*p){
 PairContext*c=p;
 for(int i=0;i<5;i++){
   const char*v=gtk_entry_get_text(GTK_ENTRY(c->inputs[i]));
   if(strchr(v,'\n')||strchr(v,'\r'))return;
   safe_copy(cfg[i],512,v);
 }
 config_save();on_games_setup(w,c->parent);
}
static void on_tail(void*w,void*p){(void)w;(void)p;setup_tailscale();}
/* Host review runs in its own small GTK process; no changes to client state. */
static void on_server_readiness(void *w,void *p)
{
 (void)w;(void)p;
 gchar *argv[]={"/usr/lib/optiplex-now/now-host-setup",NULL};
 GError *error=NULL;
 if(!g_spawn_async(NULL,argv,NULL,G_SPAWN_DEFAULT,NULL,NULL,NULL,&error)){
   if(error)g_error_free(error);
   preset_alert(win,"Server setup unavailable",
       "Read-only host setup is not installed. Install the latest Bruiser test package.");
 }
}

/* Hardware details stay in the same GTK window. Refresh on each visit. */
static void on_system_info(void*w,void*p){
 (void)w;(void)p;
 if(!main_pages)return;
 if(!info_view){
  info_view=gtk_scrolled_window_new(NULL,NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(info_view),
   GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
  GtkWidget*box=gtk_box_new(GTK_ORIENTATION_VERTICAL,12);
  gtk_container_set_border_width(GTK_CONTAINER(box),18);
  gtk_container_add(GTK_CONTAINER(info_view),box);
  add(box,label("SYSTEM INFO","modalheading"),0);
  spec_status=label("READING HARDWARE...","helper");add(box,spec_status,0);
  GtkWidget*rows=gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(rows),13);
  gtk_grid_set_column_spacing(GTK_GRID(rows),14);
  add(box,rows,0);
  const char*names[]={"MODEL","PROCESSOR","GRAPHICS","VIDEO MEMORY",
                      "SYSTEM RAM","OPERATING SYSTEM","NVIDIA DRIVER"};
  for(int i=0;i<7;i++){
   GtkWidget*name=label(names[i],"specname");
   gtk_widget_set_size_request(name,120,-1);
   gtk_grid_attach(GTK_GRID(rows),name,0,i,1,1);
   spec_values[i]=label("...","specvalue");
   gtk_label_set_ellipsize(GTK_LABEL(spec_values[i]),PANGO_ELLIPSIZE_END);
   gtk_widget_set_hexpand(spec_values[i],TRUE);
   gtk_grid_attach(GTK_GRID(rows),spec_values[i],1,i,1,1);
  }
  gtk_stack_add_named(GTK_STACK(main_pages),info_view,"info");
  gtk_widget_show_all(info_view);
 }
 gtk_stack_set_visible_child_name(GTK_STACK(main_pages),"info");
 if(!gtk_widget_get_visible(win))tray_show_window();
 begin_job(6);
}

static void export_preset(void*w,void*p){
 (void)w;PresetExportContext*c=p;char v[CONFIG_COUNT][512];
 for(int i=0;i<CONFIG_COUNT;i++)safe_copy(v[i],512,cfg[i]);
 for(int i=0;i<8;i++)safe_copy(v[i],512,gtk_entry_get_text(GTK_ENTRY(c->fields[i])));
 safe_copy(v[10],512,gtk_entry_get_text(GTK_ENTRY(c->disk)));
 if(!now_preset_values_valid(v)){
  preset_alert(c->parent,"Preset not saved","Check server, relay, URL, and wake script fields. Presets cannot contain URL passwords or tokens.");return;
 }
 char path[PATH_MAX];if(!preset_pick(path,sizeof path,c->parent,1))return;
 if(now_preset_write(path,v,keys))preset_alert(c->parent,"Preset saved","Share this file only with devices you trust. Pair each device separately.");
 else preset_alert(c->parent,"Preset not saved","Could not write preset file.");
}
/* Full trusted-device backup. Passphrase never appears in process arguments. */
#define BACKUP_BINARY "/usr/lib/optiplex-now/optiplex-now-backup"
static int backup_pick(char*out,size_t n,void*parent,int save){
 GtkWidget*d=gtk_file_chooser_dialog_new(save?"Export Full Backup":"Restore Full Backup",GTK_WINDOW(parent),save?1:0,
  "CANCEL",GTK_RESPONSE_CANCEL,save?"SAVE":"OPEN",GTK_RESPONSE_OK,NULL);
 const char*home=getenv("HOME");
 if(home&&*home)gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(d),home);
 if(save){
  gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(d),"My-OptiPlex-full.onb");
  gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(d),1);
 }
 int ok=0;
 if(gtk_dialog_run(GTK_DIALOG(d))==GTK_RESPONSE_OK){char*path=gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d));if(path){safe_copy(out,n,path);ok=1;g_free(path);}}
 gtk_widget_destroy(d);return ok;
}
static int backup_password(void*parent,int restore,char*out,size_t n){
 GtkWidget*d=gtk_dialog_new_with_buttons(restore?"Unlock Backup":"Encrypt Backup",GTK_WINDOW(parent),1,
                                      "CANCEL",GTK_RESPONSE_CANCEL,restore?"RESTORE":"ENCRYPT",GTK_RESPONSE_OK,NULL);
 GtkWidget*box=gtk_dialog_get_content_area(GTK_DIALOG(d));GtkWidget*col=gtk_box_new(GTK_ORIENTATION_VERTICAL,10);
 gtk_container_set_border_width(GTK_CONTAINER(col),18);add(box,col,0);
 GtkWidget*note=label(restore?"Your SSH key and Moonlight pairing may be replaced. Use only on a trusted PC.":
   "Contains SSH credentials and Moonlight pairing. Keep this file private.","helper");
 gtk_label_set_line_wrap(GTK_LABEL(note),1);add(col,note,0);
 GtkWidget*password=gtk_entry_new();gtk_entry_set_visibility(GTK_ENTRY(password),0);
 gtk_entry_set_placeholder_text(GTK_ENTRY(password),"Backup password (12+ characters)");add(col,password,0);
 GtkWidget*again=NULL;
 if(!restore){again=gtk_entry_new();gtk_entry_set_visibility(GTK_ENTRY(again),0);
  gtk_entry_set_placeholder_text(GTK_ENTRY(again),"Confirm password");add(col,again,0);}
 gtk_widget_show_all(d);int ok=0;
 if(gtk_dialog_run(GTK_DIALOG(d))==GTK_RESPONSE_OK){
  const char*pass=gtk_entry_get_text(GTK_ENTRY(password));
  const char*confirm=again?gtk_entry_get_text(GTK_ENTRY(again)):pass;
  size_t z=strlen(pass);
  if(z>=12&&z<n&&!strcmp(pass,confirm)){memcpy(out,pass,z+1);ok=1;}
  else preset_alert(d,"Invalid password","Use at least 12 characters. Both passwords must match.");
 }
 gtk_widget_destroy(d);return ok;
}
/* Restore must finish without interruption. The existing archive helper replaces
 * identity files individually, so forced cancellation could leave partial state.
 * Run it asynchronously under an uncloseable modal progress dialog instead. */
typedef struct {
    GtkWidget *dialog;
    gboolean completed;
    gboolean success;
    GError *error;
} BackupProgress;

static gboolean backup_progress_ignore_close(GtkWidget *widget,
                                               GdkEvent *event, gpointer data)
{
    (void)widget;
    (void)event;
    (void)data;
    return TRUE;
}

static void backup_progress_finished(GObject *source, GAsyncResult *result,
                                      gpointer data)
{
    (void)source;
    BackupProgress *progress = data;
    progress->success = now_backup_run_finish(result, &progress->error);
    progress->completed = TRUE;
    if (progress->dialog) {
        gtk_dialog_response(GTK_DIALOG(progress->dialog), GTK_RESPONSE_ACCEPT);
    } else {
        g_clear_error(&progress->error);
        g_free(progress);
    }
}

static int backup_progress_run(void *parent, int restore, const char *path,
                               const char *password)
{
    GtkWidget *dialog = gtk_dialog_new_with_buttons(
        restore ? "Restoring encrypted backup" : "Saving encrypted backup",
        GTK_WINDOW(parent), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        NULL);
    gtk_window_set_deletable(GTK_WINDOW(dialog), FALSE);
    g_signal_connect(dialog, "delete-event",
                     G_CALLBACK(backup_progress_ignore_close), NULL);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    GtkWidget *col = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(col), 18);
    GtkWidget *spinner = gtk_spinner_new();
    GtkWidget *message = gtk_label_new(
        restore ? "Restoring settings and device identity. Do not close Bruiser." :
                  "Encrypting device settings and pairing identity. Do not close Bruiser.");
    gtk_label_set_line_wrap(GTK_LABEL(message), TRUE);
    gtk_container_add(GTK_CONTAINER(area), col);
    add(col, spinner, 0);
    add(col, message, 1);

    BackupProgress *progress = g_new0(BackupProgress, 1);
    progress->dialog = dialog;
    gtk_widget_show_all(dialog);
    gtk_spinner_start(GTK_SPINNER(spinner));
    now_backup_run_async(BACKUP_BINARY, restore, path, password,
                         backup_progress_finished, progress);
    gtk_dialog_run(GTK_DIALOG(dialog));
    /* Parent destruction can dismiss the dialog without completing the job.
     * Keep the state alive for its completion callback in that unusual case. */
    progress->dialog = NULL;
    gtk_widget_destroy(dialog);
    if (!progress->completed)
        return -1;
    int rc = progress->success ? 0 :
        (g_error_matches(progress->error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND) ?
         -2 : -1);
    g_clear_error(&progress->error);
    g_free(progress);
    return rc;
}

static int full_backup_ui(void*parent,int restore){
 if(restore){
  GtkWidget*d=gtk_dialog_new_with_buttons("Confirm Restore",GTK_WINDOW(parent),1,"CANCEL",GTK_RESPONSE_CANCEL,"CONTINUE",GTK_RESPONSE_OK,NULL);
  GtkWidget*area=gtk_dialog_get_content_area(GTK_DIALOG(d));
  GtkWidget*n=label("Restore may replace SSH keys, Moonlight settings and Bruiser preferences.\nOnly restore on a computer you own and trust.","helper");
  gtk_label_set_line_wrap(GTK_LABEL(n),1);gtk_container_set_border_width(GTK_CONTAINER(area),16);add(area,n,0);
  gtk_widget_show_all(d);int result=gtk_dialog_run(GTK_DIALOG(d));gtk_widget_destroy(d);if(result!=GTK_RESPONSE_OK)return 0;
 }
 char path[PATH_MAX];if(!backup_pick(path,sizeof path,parent,!restore))return 0;
 char pw[2048]={0};if(!backup_password(parent,restore,pw,sizeof pw))return 0;
 /* Passphrase is duplicated only for the subprocess stdin and wiped here. */
 int rc=backup_progress_run(parent,restore,path,pw);explicit_bzero(pw,sizeof pw);
 if(rc==0){
  if(restore){now_config_load();last_columns=-1;GtkAllocation dimensions={0};gtk_widget_get_allocation(win,&dimensions);reflow(dimensions.width>0?dimensions.width:660);tray_build_menu();refresh();preset_alert(parent,"Backup restored","Settings restored. Restart Moonlight to load its pairing data. Tailscale still requires sign-in on this device.");}
  else preset_alert(parent,"Backup saved","Encrypted backup saved. Keep your password safe and only restore on a trusted computer.");
 }else preset_alert(parent,"Backup failed",rc==-2?"Backup helper is missing. Reinstall Bruiser.":
       "Backup failed. Check file, password, and permissions. No settings were intentionally reset.");
 return rc==0;
}
static void export_full_backup(void*w,void*p){(void)w;full_backup_ui(p?p:win,0);}
static void restore_full_backup(void*w,void*p){
 (void)w;
 void*parent=p?p:win;
 if(!full_backup_ui(parent,1))return;
 /* Restored configuration must not be overwritten by stale form entries. */
 if(settings_view)settings_discard(NULL,NULL);
 if(p && GTK_IS_DIALOG(parent))
  gtk_dialog_response(GTK_DIALOG(parent),GTK_RESPONSE_CANCEL);
}
/* Settings widgets and their per-page form are built in ui_settings.c. */
/* Cancel discards uncommitted edits; Save commits before discarding the page.
 * All callback contexts are owned by the GTK page, not a stack frame. */
static void settings_discard(GtkWidget*w,gpointer unused){
 (void)w;(void)unused;
 if(!settings_view)return;
 GtkWidget*old=settings_view;
 settings_view=NULL;
 tailscale_label=NULL;
 gtk_stack_set_visible_child_name(GTK_STACK(main_pages),"dashboard");
 gtk_container_remove(GTK_CONTAINER(main_pages),old);
}
static void settings_save(GtkWidget *widget, gpointer data)
{
 (void)widget;
 NowSettingsDraft draft = {0};
 now_settings_collect((const NowSettingsForm *)data, &draft);
 NowSettingsApplyResult applied = now_settings_apply(&draft, cfg);
 if (applied == NOW_SETTINGS_APPLY_AUTOSTART_FAILED ||
     applied == NOW_SETTINGS_APPLY_INVALID_DRAFT) {
   preset_alert(win,"Login startup not changed",
     "Could not safely update the per-user autostart entry. "
     "Check ~/.config/autostart/optiplex-now.desktop for a conflicting "
     "or unwritable file. Other settings were not saved.");
   return;
 }
 if (applied == NOW_SETTINGS_APPLY_INVALID_WEB_URL)
   say("INVALID WEB GAMING URL; PREVIOUS VALUE RETAINED");

 config_save(); /* Never destroy the activating tray menu from its callback. */
 g_timeout_add(200,tray_rebuild_after_settings,NULL);
 last_columns=-1;
 GtkAllocation dimensions={0};
 gtk_widget_get_allocation(win,&dimensions);
 reflow(dimensions.width>0?dimensions.width:660);
 say("SETTINGS SAVED");
 refresh();
 settings_discard(NULL,NULL);
}
static void on_gpu_power_settings(GtkWidget *widget, gpointer data){
  (void)widget;(void)data;
  if(!now_valid_host(cfg[0])||!now_valid_user(cfg[1])){
    say("SET A VALID SERVER ADDRESS AND SSH USER IN SETTINGS");return;
  }
  const char *helper="/usr/lib/optiplex-now/gpu-power-ui.py";
  if(!g_file_test(helper,G_FILE_TEST_IS_REGULAR)){
    say("GPU CONTROLS NOT INSTALLED. UPDATE YOUR Bruiser CLIENT.");return;
  }
  gchar *args[]={"/usr/bin/python3",(gchar *)helper,cfg[0],cfg[1],NULL};
  GError *error=NULL;
  if(!g_spawn_async(NULL,args,NULL,G_SPAWN_DEFAULT,NULL,NULL,NULL,&error)){
    say("COULD NOT OPEN GPU CONTROLS");
    g_clear_error(&error);
  }
 }
 static void on_dashboard_gpu_pressed(GtkWidget *widget,gpointer unused){
  (void)widget;(void)unused;
  if(now_ui_state_gpu_power_enabled()){
    on_gpu_power_settings(NULL,NULL);
  }else{
    /* Fresh clients land on the opt-in page; no LACT error or host action. */
    on_settings(NULL,NULL);
    if(settings_view){
      GtkWidget *stack=g_object_get_data(G_OBJECT(settings_view),"now-settings-stack");
      if(GTK_IS_STACK(stack))
        gtk_stack_set_visible_child_name(GTK_STACK(stack),"gpu");
    }
  }
 }
 static void on_dashboard_info_pressed(GtkWidget *widget,gpointer unused){
  (void)widget;(void)unused;
  if(!now_valid_host(cfg[0])||!now_valid_user(cfg[1])){
    say("SET A VALID SERVER ADDRESS AND SSH USER IN SETTINGS");return;
  }
  const char *helper="/usr/lib/optiplex-now/cpu-power-ui.py";
  if(!g_file_test(helper,G_FILE_TEST_IS_REGULAR)){
    on_system_info(NULL,NULL);return;
  }
  gchar *args[]={"/usr/bin/python3",(gchar *)helper,cfg[0],cfg[1],NULL};
  GError *error=NULL;
  if(!g_spawn_async(NULL,args,NULL,G_SPAWN_DEFAULT,NULL,NULL,NULL,&error)){
    say("COULD NOT OPEN CPU CONTROLS");g_clear_error(&error);
  }
 }
 static gboolean dashboard_metric_cursor(GtkWidget *widget, GdkEventCrossing *event,
                                        gpointer unused){
  (void)widget;(void)unused;
  /* The crossing window belongs to the button's input window, not the
   * dashboard's shared drawing window. */
  if(event && event->window){
    GdkCursor *cursor=NULL;
    if(event->type==GDK_ENTER_NOTIFY)
      cursor=gdk_cursor_new_from_name(gdk_window_get_display(event->window),"pointer");
    gdk_window_set_cursor(event->window,cursor);
    if(cursor)g_object_unref(cursor);
  }
  return FALSE;
 }
 static GtkWidget *dashboard_metric_shortcut(GtkWidget *top,GtkWidget *bottom,const char *tip,GCallback callback){
  GtkWidget *target=gtk_button_new();
  gtk_widget_set_name(target,"metric-group");
  /* Pointer activation must not leave a focus outline behind a child window.
   * Keep keyboard focus/navigation available. */
  gtk_widget_set_focus_on_click(target,FALSE);
  gtk_widget_set_tooltip_text(target,tip);
  gtk_widget_set_hexpand(target,TRUE);
  gtk_widget_set_vexpand(target,TRUE);
  gtk_widget_add_events(target,GDK_ENTER_NOTIFY_MASK|GDK_LEAVE_NOTIFY_MASK);
  GtkWidget *pair=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
  gtk_box_set_homogeneous(GTK_BOX(pair),TRUE);
  gtk_box_pack_start(GTK_BOX(pair),top,TRUE,TRUE,0);
  gtk_box_pack_start(GTK_BOX(pair),bottom,TRUE,TRUE,0);
  gtk_container_add(GTK_CONTAINER(target),pair);
  g_signal_connect(target,"enter-notify-event",G_CALLBACK(dashboard_metric_cursor),NULL);
  g_signal_connect(target,"leave-notify-event",G_CALLBACK(dashboard_metric_cursor),NULL);
  g_signal_connect(target,"clicked",callback,NULL);
  return target;
 }
 /* Browser account management and the existing read-only health probe.
  * No Docker restart, firewall modification, secret retrieval or payment handling. */
 static void vpn_account_open(GtkWidget *unused,gpointer url){
  (void)unused;browser_open((const char*)url);
 }
 static void vpn_recheck(GtkWidget *unused,gpointer data){
  (void)unused;(void)data;
  if(vpn_details)gtk_label_set_text(GTK_LABEL(vpn_details),"Checking server connection...");
  begin_job(0);
 }
 static void on_vpn_settings(GtkWidget *unused,gpointer data){
  (void)unused;(void)data;
  if(vpn_details)return;
  GtkWidget *dialog=gtk_dialog_new_with_buttons("Bruiser | VPN",GTK_WINDOW(win),
     GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,"CLOSE",GTK_RESPONSE_CLOSE,NULL);
  gtk_window_set_default_size(GTK_WINDOW(dialog),400,-1);
  GtkWidget *content=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
  GtkWidget *panel=gtk_box_new(GTK_ORIENTATION_VERTICAL,9);
  gtk_container_set_border_width(GTK_CONTAINER(panel),16);add(content,panel,0);
  add(panel,label("AIRVPN / GLUETUN","modalheading"),0);
  vpn_details=label("Checking server connection...","helper");
  gtk_label_set_line_wrap(GTK_LABEL(vpn_details),TRUE);
  add(panel,vpn_details,0);
  GtkWidget *warning=label("Container health is not an independent VPN egress or kill-switch test. Subscription and payment management opens AirVPN in your browser.","helper");
  gtk_label_set_line_wrap(GTK_LABEL(warning),TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(warning),46);add(panel,warning,0);
  GtkWidget *account=button("MANAGE AIRVPN ACCOUNT  ↗","setupaction");
  g_signal_connect(account,"clicked",G_CALLBACK(vpn_account_open),(gpointer)"https://airvpn.org/client/");add(panel,account,0);
  GtkWidget *renew=button("RENEW SUBSCRIPTION  ↗","setupaction");
  g_signal_connect(renew,"clicked",G_CALLBACK(vpn_account_open),(gpointer)"https://airvpn.org/buy/");add(panel,renew,0);
  GtkWidget *check=button("RECHECK VPN CONNECTION","setupaction");
  g_signal_connect(check,"clicked",G_CALLBACK(vpn_recheck),NULL);add(panel,check,0);
  gtk_widget_show_all(dialog);
  vpn_recheck(NULL,NULL);
  gtk_dialog_run(GTK_DIALOG(dialog));
  vpn_details=NULL;
  gtk_widget_destroy(dialog);
 }
 static void on_settings(void*w,void*p){
 (void)w;(void)p;
 if(!main_pages)return;
 if(settings_view){
  gtk_stack_set_visible_child_name(GTK_STACK(main_pages),"settings");
  if(!gtk_widget_get_visible(win))tray_show_window();
  return;
 }
 const NowSettingsCallbacks actions={
  .on_system_info=G_CALLBACK(on_system_info),
  .on_vpn_settings=G_CALLBACK(on_vpn_settings),
  .on_gpu_power=G_CALLBACK(on_gpu_power_settings),
  .on_wizard=G_CALLBACK(on_wizard),
  .on_server_readiness=G_CALLBACK(on_server_readiness),
  .on_tail=G_CALLBACK(on_tail),
  .on_pair_click=G_CALLBACK(on_pair_click),
  .on_games_setup_from_settings=G_CALLBACK(on_games_setup_from_settings),
  .on_web_gaming_settings=G_CALLBACK(on_web_gaming_settings),
  .on_web_gaming_admin=G_CALLBACK(on_web_gaming_admin),
  .on_web_gaming_maintenance=G_CALLBACK(on_web_gaming_maintenance),
  .on_export_preset=G_CALLBACK(export_preset),
  .on_export_full_backup=G_CALLBACK(export_full_backup),
  .on_restore_full_backup=G_CALLBACK(restore_full_backup),
  .on_discard=G_CALLBACK(settings_discard),
  .on_save=G_CALLBACK(settings_save)
 };
 settings_view=now_settings_build(main_pages,win,&actions,cfg,
                                  featured_mask(),tray_button_mask(),
                                  &tailscale_label);
 if(!settings_view)return;
 if(!gtk_widget_get_visible(win))tray_show_window();
}

/* Setup assistant. Client pairing is explicit and uses the user's own credentials. */
typedef struct {
    NowWizardView view;
    char staged[CONFIG_COUNT][512];
    int preset_loaded, closing, references;
    gboolean first_run_auto_discovery_attempted;
    guint tailscale_poll_id;
    NowWizardNetwork *network;
} Wizard;

static void wizard_unref(Wizard *wizard)
{
    if (--wizard->references == 0) {
        free(wizard);
    }
}
static void wizard_validate(void*w,void*p){
 (void)w;Wizard*c=p;
 if(c->closing || !c->view.assistant)return;
 int ok=now_valid_host(gtk_entry_get_text(GTK_ENTRY(c->view.host)))&&now_valid_user(gtk_entry_get_text(GTK_ENTRY(c->view.user)));
 gtk_assistant_set_page_complete(GTK_ASSISTANT(c->view.assistant),c->view.server_page,ok);
 gtk_label_set_text(GTK_LABEL(c->view.notice),"");
}
static void wizard_save(Wizard*c){
 /* The GTK-free helper retains existing owner/preset values until the
  * user supplies a valid server account and explicit optional preset. */
 int server_valid=now_wizard_merge_connection(
     cfg,gtk_entry_get_text(GTK_ENTRY(c->view.host)),
     gtk_entry_get_text(GTK_ENTRY(c->view.user)),
     c->staged,c->preset_loaded);
 if(!config_save()){
  gtk_label_set_text(GTK_LABEL(c->view.notice),"UNABLE TO SAVE SETTINGS");
  say("SETTINGS COULD NOT BE SAVED");
 }else if(!server_valid){
  gtk_label_set_text(GTK_LABEL(c->view.notice),"SERVER DETAILS INCOMPLETE");
 }else{
  gtk_label_set_text(GTK_LABEL(c->view.notice),"SAVED");
 }
}
static void wizard_network_result(gpointer context, NowWizardNetworkKind kind,
                                  const char *reply, const GError *error);

static void find_server(Wizard *wizard);

static gboolean wizard_tailscale_poll(gpointer data)
{
    Wizard *wizard = data;
    if (!wizard->view.assistant || wizard->closing ||
        !gtk_widget_get_visible(wizard->view.assistant)) {
        return G_SOURCE_CONTINUE;
    }
    if (tailscale_install_inflight) {
        gtk_label_set_text(GTK_LABEL(wizard->view.ts_state),
                           "INSTALLING TAILSCALE — APPROVE THE SYSTEM PASSWORD PROMPT");
        return G_SOURCE_CONTINUE;
    }
    if (!now_wizard_network_busy(wizard->network, NOW_WIZARD_NET_STATUS)) {
        now_wizard_network_start(
            wizard->network, NOW_WIZARD_NET_STATUS,
            "/usr/lib/optiplex-now/tailscale-status.py");
    }
    return G_SOURCE_CONTINUE;
}
static void wizard_prepare(void*a,void*page,void*p){
 (void)a;Wizard*c=p;
 if(c->closing || !c->view.assistant)return;
 /* Finish saves server selection; URL overrides remain optional. */
 if(page==c->view.finish_page)wizard_save(c);
 wizard_tailscale_poll(c);
 if(c->view.game_state)gtk_label_set_text(GTK_LABEL(c->view.game_state),moonlight_mode_name());
 if(page==c->view.games_page){
   if(c->view.wolf_state)gtk_label_set_text(GTK_LABEL(c->view.wolf_state),"CHECKING WOLF CONNECTION...");
   /* Use the address entered in the wizard without saving partial settings. */
   safe_copy(wolf_probe_host,sizeof wolf_probe_host,gtk_entry_get_text(GTK_ENTRY(c->view.host)));
   /* The server may stream even if its pairing page is unavailable; do not block setup. */
   begin_job(8);
 }
}
static void picker_selection_changed(void *combo,void *accept){
 gtk_widget_set_sensitive(accept,gtk_combo_box_get_active(GTK_COMBO_BOX(combo))>=0);
}
static void wizard_network_result(gpointer context, NowWizardNetworkKind kind,
                                  const char *reply, const GError *error)
{
    Wizard *wizard = context;
    /* Nested GTK dialogs may destroy the assistant. Keep Wizard valid
     * until this handler returns, independently from the network job. */
    wizard->references++;
    if (wizard->closing || !wizard->view.assistant) {
        wizard_unref(wizard);
        return;
    }
    if (kind == NOW_WIZARD_NET_STATUS) {
        const char *message = "TAILSCALE STATUS UNAVAILABLE — CHECK CONNECTION";
        const char *action = "CONNECT TAILSCALE";
        if (error && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT)) {
            message = "TAILSCALE CHECK TIMED OUT — RETRY CONNECTION";
        } else if (!error && reply) {
            char *status = g_strstrip(g_strdup(reply));
            if (g_strcmp0(status, "CONNECTED") == 0) {
                message = "TAILSCALE CONNECTED — FINDING YOUR SERVER";
                action = "TAILSCALE CONNECTED";
                /* Fresh Tailscale-connected clients should not press Find
                 * Server manually. Enumerate once; selecting the host is
                 * still explicit, and network access is not authorization. */
                if (first_run && !wizard->first_run_auto_discovery_attempted &&
                    !*gtk_entry_get_text(GTK_ENTRY(wizard->view.host))) {
                    wizard->first_run_auto_discovery_attempted = TRUE;
                    gtk_assistant_set_current_page(
                        GTK_ASSISTANT(wizard->view.assistant), 1);
                    find_server(wizard);
                }
            } else if (g_strcmp0(status, "NOT_INSTALLED") == 0) {
                message = "TAILSCALE NOT INSTALLED — INSTALL TO CONTINUE";
                action = "INSTALL TAILSCALE";
            } else if (g_strcmp0(status, "SIGN_IN") == 0) {
                message = "TAILSCALE NEEDS SIGN-IN — CONNECT TAILSCALE";
            } else if (g_strcmp0(status, "NOT_CONNECTED") == 0) {
                message = "TAILSCALE DISCONNECTED — CONNECT TAILSCALE";
            }
            g_free(status);
        }
        gtk_label_set_text(GTK_LABEL(wizard->view.ts_state), message);
        gtk_button_set_label(GTK_BUTTON(wizard->view.tailscale_button), action);
        wizard_unref(wizard);
        return;
    }
    if (kind != NOW_WIZARD_NET_DISCOVERY) {
        wizard_unref(wizard);
        return;
    }

    gtk_widget_set_sensitive(wizard->view.find_button, TRUE);
    int current_page = gtk_assistant_get_current_page(GTK_ASSISTANT(wizard->view.assistant));
    GtkWidget *current = gtk_assistant_get_nth_page(
        GTK_ASSISTANT(wizard->view.assistant), current_page);
    if (current != wizard->view.server_page) {
        wizard_unref(wizard);
        return;
    }

    NowTailscaleServer servers[NOW_TAILSCALE_MAX_SERVERS] = {0};
    int count = (!error && reply)
        ? now_tailscale_parse_servers(reply, servers, NOW_TAILSCALE_MAX_SERVERS)
        : -1;
    if (count <= 0) {
        const char *message = count == 0
            ? "NO OTHER DEVICES FOUND — ENTER SERVER ADDRESS MANUALLY"
            : (error && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT))
                ? "SERVER SEARCH TIMED OUT — RETRY OR ENTER ADDRESS"
                : "COULD NOT LIST DEVICES — CHECK TAILSCALE OR ENTER ADDRESS";
        gtk_label_set_text(GTK_LABEL(wizard->view.notice), message);
        wizard_unref(wizard);
        return;
    }
    gtk_label_set_text(GTK_LABEL(wizard->view.notice), "SELECT THE INTENDED HOST");

    GtkWidget *dialog = gtk_dialog_new_with_buttons(
        "Choose your server", GTK_WINDOW(wizard->view.assistant), GTK_DIALOG_MODAL,
        "Cancel", GTK_RESPONSE_CANCEL, NULL);
    GtkWidget *accept = gtk_dialog_add_button(GTK_DIALOG(dialog),
                                              "Use this device", GTK_RESPONSE_OK);
    gtk_widget_set_sensitive(accept, FALSE);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(area), 18);
    GtkWidget *column = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    add(area, column, 0);
    GtkWidget *hint = label("Select the computer running your server.\n"
        "Being on Tailscale does not authorize SSH or Wolf.", "helper");
    gtk_label_set_line_wrap(GTK_LABEL(hint), TRUE);
    add(column, hint, 0);
    GtkWidget *combo = gtk_combo_box_text_new();
    add(column, combo, 0);
    for (int i = 0; i < count; i++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), servers[i].label);
    }
    g_signal_connect_data(combo, "changed",
                          (GCallback)picker_selection_changed, accept, NULL, 0);
    gtk_widget_show_all(dialog);
    int response = gtk_dialog_run(GTK_DIALOG(dialog));
    int selected = gtk_combo_box_get_active(GTK_COMBO_BOX(combo));
    if (response == GTK_RESPONSE_OK && selected >= 0 && selected < count &&
        wizard->view.assistant && !wizard->closing) {
        gtk_entry_set_text(GTK_ENTRY(wizard->view.host), servers[selected].address);
        gtk_label_set_text(GTK_LABEL(wizard->view.notice),
            "ADDRESS FILLED. CONFIRM THE SERVER ACCOUNT, THEN CONTINUE.");
    }
    gtk_widget_destroy(dialog);
    wizard_unref(wizard);
}

static void find_server(Wizard *wizard)
{
    if (wizard->closing || !wizard->view.assistant ||
        now_wizard_network_busy(wizard->network, NOW_WIZARD_NET_DISCOVERY)) {
        return;
    }
    gtk_widget_set_sensitive(wizard->view.find_button, FALSE);
    gtk_label_set_text(GTK_LABEL(wizard->view.notice), "FINDING TAILSCALE DEVICES...");
    if (!now_wizard_network_start(
        wizard->network, NOW_WIZARD_NET_DISCOVERY,
        "/usr/lib/optiplex-now/find-servers.py")) {
        gtk_widget_set_sensitive(wizard->view.find_button, TRUE);
        gtk_label_set_text(GTK_LABEL(wizard->view.notice), "SERVER SEARCH FAILED TO START");
    }
}
static void wizard_action_body(void*w,Wizard*c){
 if(c->closing || !c->view.assistant)return;
 const char*n=gtk_widget_get_name(w);if(!n)n="";
 if(!strcmp(n,"w_keep")){gtk_widget_destroy(c->view.assistant);return;}
 else if(!strcmp(n,"w_restore")){
   gboolean restored=full_backup_ui(c->view.assistant,1);
   /* The modal backup window can run nested GTK events that destroy this
    * assistant. Never access a stale assistant after it returns. */
   if(restored && !c->closing && c->view.assistant)
     gtk_widget_destroy(c->view.assistant);
   return;
 }
 if(!strcmp(n,"w_import")){
    char path[PATH_MAX];
    if(!preset_pick(path,sizeof path,c->view.assistant,0))return;
    /* A picker can itself dispatch assistant destroy/cancel callbacks. */
    if(c->closing || !c->view.assistant)return;
    char v[CONFIG_COUNT][512];
    for(int i=0;i<CONFIG_COUNT;i++)safe_copy(v[i],512,c->staged[i]);
    if(!now_preset_read(path,v,keys)){
       gtk_label_set_text(GTK_LABEL(c->view.preset_notice),"INVALID PRESET. NO CHANGES MADE.");return;
    }
    for(int i=0;i<CONFIG_COUNT;i++)safe_copy(c->staged[i],512,v[i]);
    c->preset_loaded=1;
    gtk_entry_set_text(GTK_ENTRY(c->view.host),v[0]);gtk_entry_set_text(GTK_ENTRY(c->view.user),v[1]);
    gtk_label_set_text(GTK_LABEL(c->view.preset_notice),"PRESET LOADED. OPTIONAL SERVICE OVERRIDES APPLY ON FINISH.");
    return;
 }
 if(!strcmp(n,"w_wolf")||!strcmp(n,"w_wolfpin"))wizard_save(c);
 if(!strcmp(n,"w_find"))find_server(c);
 else if(!strcmp(n,"w_ts"))setup_tailscale();
 else if(!strcmp(n,"w_ts_signup"))browser_open("https://login.tailscale.com/start");
 
 else if(!strcmp(n,"w_moonlight")){if(has_moonlight())open_moonlight();else install_moonlight();}
 else if(!strcmp(n,"w_appimage"))choose_appimage();
 else if(!strcmp(n,"w_wolf"))pair_wolf(w);
 else if(!strcmp(n,"w_owner_approve")){
   /* The wizard's address is not saved until Finish; use its staged values.
    * Opening the separate dialog never installs a host key or grants access. */
   const char *host=gtk_entry_get_text(GTK_ENTRY(c->view.host));
   const char *user=gtk_entry_get_text(GTK_ENTRY(c->view.user));
   if(!now_valid_host(host)||!now_valid_user(user)){
     gtk_label_set_text(GTK_LABEL(c->view.wolf_state),
       "RETURN TO SERVER: ENTER A VALID HOST AND SSH USER.");
   }else{
     /* Enrollment may display nested GTK UI. Borrowed GtkEntry strings
      * must remain stable even if the assistant closes during that call. */
     char *host_copy=g_strdup(host),*user_copy=g_strdup(user);
     open_owner_enrollment_for(host_copy,user_copy);
     g_free(host_copy);
     g_free(user_copy);
   }
 }
 else if(!strcmp(n,"w_wolfpin"))begin_job(5);
 else if(!strcmp(n,"w_future")){
   GtkWidget*d=gtk_dialog_new_with_buttons("New Server",GTK_WINDOW(c->view.assistant),1,"CLOSE",GTK_RESPONSE_CANCEL,NULL);
   GtkWidget*area=gtk_dialog_get_content_area(GTK_DIALOG(d));GtkWidget*box=gtk_box_new(GTK_ORIENTATION_VERTICAL,10);
   gtk_container_set_border_width(GTK_CONTAINER(box),20);add(area,box,0);
   add(box,label("NEW SERVER SETUP","modalheading"),0);
   GtkWidget*l=label("Automated server provisioning is not included yet.\nFor now, install Tailscale and SSH on the new server,\nthen use this wizard to connect.","helper");
   gtk_label_set_line_wrap(GTK_LABEL(l),1);add(box,l,0);
   gtk_widget_show_all(d);gtk_dialog_run(GTK_DIALOG(d));gtk_widget_destroy(d);
 }
 if(!c->closing && c->view.assistant && c->view.game_state)
   gtk_label_set_text(GTK_LABEL(c->view.game_state),moonlight_mode_name());
}

/* Callbacks can open nested GTK dialogs. Keep Wizard allocated until the
 * outer action finishes, even if its window is destroyed inside a picker. */
static void wizard_action(void*w,void*p)
{
 Wizard*c=p;
 c->references++;
 wizard_action_body(w,c);
 wizard_unref(c);
}
static void wizard_end(void*w,void*p){Wizard*c=p;if(c->closing)return;c->closing=1;wizard_save(c);refresh();now_wizard_view_defer_destroy(GTK_WIDGET(w));}
static void wizard_cancel(void*w,void*p){Wizard*c=p;if(c->closing)return;c->closing=1;now_wizard_view_defer_destroy(GTK_WIDGET(w));}
static void wizard_destroy(void *widget, void *data)
{
    if (active_setup_wizard == widget) {
        active_setup_wizard = NULL;
    }
    Wizard *wizard = data;
    wizard->closing = 1;
    wizard->view.assistant = NULL;
    if (wizard->tailscale_poll_id) {
        g_source_remove(wizard->tailscale_poll_id);
        wizard->tailscale_poll_id = 0;
    }
    now_wizard_network_close(wizard->network);
    wizard->network = NULL;
    wizard_wolf_label = NULL;
    wizard_unref(wizard);
}
static void on_wizard(void*w,void*p){(void)w;(void)p;
 if (active_setup_wizard) {
     gtk_window_present(GTK_WINDOW(active_setup_wizard));
     return;
 }
 Wizard*c=calloc(1,sizeof *c);if(!c)return;
 c->references=1;
 c->network=now_wizard_network_new(wizard_network_result,c,9000);
 if(!c->network){free(c);return;}
 for(int i=0;i<CONFIG_COUNT;i++)safe_copy(c->staged[i],512,cfg[i]);
 GtkWidget *a=now_wizard_view_build(
     &c->view,GTK_WINDOW(win),cfg,
     !first_run && *cfg[0],moonlight_mode_name(),
     G_CALLBACK(wizard_action),G_CALLBACK(wizard_validate),c);
 if(!a){
    now_wizard_network_close(c->network);
    free(c);
    return;
 }
 active_setup_wizard=a;
 wizard_wolf_label=c->view.wolf_state;
 wizard_validate(NULL,c);
 c->tailscale_poll_id=g_timeout_add_seconds(5,wizard_tailscale_poll,c);
 g_signal_connect_data(a,"prepare",(GCallback)wizard_prepare,c,NULL,0);
 g_signal_connect_data(a,"apply",(GCallback)wizard_end,c,NULL,0);
 g_signal_connect_data(a,"cancel",(GCallback)wizard_cancel,c,NULL,0);
 g_signal_connect_data(a,"close",(GCallback)wizard_end,c,NULL,0);
 g_signal_connect_data(a,"destroy",(GCallback)wizard_destroy,c,NULL,0);
 gtk_widget_show_all(a);
 wizard_tailscale_poll(c);
}
/* Personal host discovery is read-only and never presents an enrollment
 * wizard. Keep polling for Tailscale sign-in on an unconfigured client. */
static gboolean personal_discovery_running=FALSE;
static void personal_discovery_worker(GTask *task,gpointer source,gpointer data,GCancellable *cancel){
 (void)source;(void)data;(void)cancel;
 char *argv[]={"/usr/bin/python3","/usr/lib/optiplex-now/find-personal-server.py",NULL};
 char output[512]={0};
 if(now_run(argv,output,sizeof output,15)==0)
  g_task_return_pointer(task,g_strdup(output),g_free);
 else g_task_return_pointer(task,NULL,NULL);
}
static void personal_discovery_done(GObject *source,GAsyncResult *result,gpointer data){
 (void)source;(void)data;
 personal_discovery_running=FALSE;
 char *reply=g_task_propagate_pointer(G_TASK(result),NULL);
 if(*cfg[0]){g_free(reply);return;}
 if(reply){
  g_strchomp(reply);
  char *sep=strchr(reply,'\t');
  if(sep){
   *sep++=0;
   if(now_valid_host(reply)&&now_valid_user(sep)){
    g_strlcpy(cfg[0],reply,sizeof cfg[0]);
    g_strlcpy(cfg[1],sep,sizeof cfg[1]);
    if(now_config_save()){tray_build_menu();refresh();}
    else {cfg[0][0]=0;cfg[1][0]=0;}
   }
  }
  g_free(reply);
 }
 if(!*cfg[0])say("CONNECT TAILSCALE — WAITING FOR YOUR BRUISER SERVER");
}
static gboolean first_setup(void *unused){
 (void)unused;
 if(!*cfg[0]&&!personal_discovery_running){
  personal_discovery_running=TRUE;
  GTask *task=g_task_new(NULL,NULL,personal_discovery_done,NULL);
  g_task_run_in_thread(task,personal_discovery_worker);
  g_object_unref(task);
 }
 return G_SOURCE_REMOVE;
}

static void fonts_register(void) {
 char path[PATH_MAX],file[PATH_MAX];const char *home=getenv("HOME");if(!home)home="/tmp";
 const char *cache=getenv("XDG_CACHE_HOME");
 if(cache&&*cache)snprintf(path,sizeof path,"%s",cache);
 else snprintf(path,sizeof path,"%s/.cache",home);
 mkdir_safe(path);strncat(path,"/optiplex-desk",sizeof path-strlen(path)-1);mkdir_safe(path);
 const unsigned char *beg[]={_binary_inter_ttf_start,_binary_limelight_ttf_start};
 const unsigned char *end[]={_binary_inter_ttf_end,_binary_limelight_ttf_end};
 const char *names[]={"Inter-Variable.ttf","Limelight-Regular.ttf"};
 for(int i=0;i<2;i++){
   snprintf(file,sizeof file,"%s/%s",path,names[i]);size_t len=(size_t)(end[i]-beg[i]);
   struct stat st;if(stat(file,&st)!=0||(size_t)st.st_size!=len){
     FILE*f=fopen(file,"wb");if(f){fwrite(beg[i],1,len,f);fclose(f);chmod(file,0600);}}
   FcConfigAppFontAddFile(FcConfigGetCurrent(),(const unsigned char*)file);
 }
 FcConfigBuildFonts(FcConfigGetCurrent());
}
static void tray_quit(void *w,void *data){
 (void)w;(void)data;
 if(tray_icon)gtk_status_icon_set_visible(GTK_STATUS_ICON(tray_icon),0);
 if(app_indicator && app_indicator_set_status_fn)app_indicator_set_status_fn(app_indicator,0);
 gtk_main_quit();
}
static void tray_toggle(void *icon,void *data){
 (void)icon;(void)data;
 if(gtk_widget_get_visible(win))gtk_widget_hide(win);
 else tray_show_window();
}
static void tray_dispatch_show(void *context)
{
    (void)context;
    tray_show_window();
}

static void tray_dispatch_settings(void *context)
{
    (void)context;
    on_settings(NULL, NULL);
}

static void tray_dispatch_system_info(void *context)
{
    (void)context;
    on_system_info(NULL, NULL);
}

static void tray_dispatch_quit(void *context)
{
    (void)context;
    tray_quit(NULL, NULL);
}

static void tray_dispatch_restart(void *context)
{
    (void)context;
    on_restart_streaming(NULL, NULL);
}

static void tray_dispatch_service(void *context, int index)
{
    (void)context;
    if(index==NOW_TRAY_ASSISTANT){assistant_open(NULL,NULL);return;}
    if(index==1){now_media_open_videos();return;}
    on_tile(NULL, (void *)(long)index);
}

static int tray_dispatch_moonlight_available(void *context)
{
    (void)context;
    return has_moonlight();
}

static void tray_action(void *widget, void *data)
{
    (void)widget;
    static const NowTrayActions handlers = {
        .show_window = tray_dispatch_show,
        .open_settings = tray_dispatch_settings,
        .open_system_info = tray_dispatch_system_info,
        .quit = tray_dispatch_quit,
        .restart_streaming = tray_dispatch_restart,
        .launch_service = tray_dispatch_service,
        .moonlight_available = tray_dispatch_moonlight_available
    };
    (void)now_tray_dispatch_action(GPOINTER_TO_INT(data), &handlers, NULL);
}
static void tray_menu_item(const char*caption,int action){
 GtkWidget *item=gtk_menu_item_new_with_label(caption);
 g_signal_connect_data(item,"activate",(GCallback)tray_action,(void*)(long)action,NULL,0);
 gtk_menu_shell_append(GTK_MENU_SHELL(tray_menu),item);
}
static void tray_separator(void){
 GtkWidget*item=gtk_separator_menu_item_new();gtk_menu_shell_append(GTK_MENU_SHELL(tray_menu),item);
}
static void tray_popup(void *icon,guint button,guint when,void *data){
 (void)data;
 gtk_menu_popup(GTK_MENU(tray_menu),NULL,NULL,(void*)gtk_status_icon_position_menu,icon,button,when);
}
/* Music controls are a separate, transient section. Never repurpose the
 * eight persisted Bruiser tray service-action IDs, order, or visibility mask. */
static void tray_music_previous(GtkWidget *unused,gpointer data){
 (void)unused;(void)data;
 now_music_previous();
}
static void tray_music_pause(GtkWidget *unused,gpointer data){
 (void)unused;(void)data;
 now_music_toggle_pause();
}
static void tray_music_next(GtkWidget *unused,gpointer data){
 (void)unused;(void)data;
 now_music_next();
}
/* Current song title is navigation, not another playback control. */
static void tray_music_open_current(GtkWidget *unused,gpointer data){
 (void)unused;(void)data;
 if(!now_music_is_playing_session())return;
 on_music_tab(NULL,NULL);
 tray_show_window();
}
/* Collapse quick BUFFERING/PLAYING/PAUSED updates into one idle rebuild.
 * Rebuilding and destroying the old GTK/AppIndicator menu repeatedly during
 * playback event delivery is avoidable and can race menu activation. */
static guint music_tray_rebuild_pending=0;
static gboolean music_tray_rebuild_idle(gpointer unused){
 (void)unused;
 music_tray_rebuild_pending=0;
 if(tray_menu)tray_build_menu();
 return G_SOURCE_REMOVE;
}
static void music_tray_changed(void){
 if(tray_menu && !music_tray_rebuild_pending)
  music_tray_rebuild_pending=g_idle_add(music_tray_rebuild_idle,NULL);
}
static void tray_build_menu(void){
 GtkWidget*old=tray_menu;
 /* Own a strong reference independently of AppIndicator. Replacing the
  * indicator's menu releases its old reference synchronously; without an
  * application ref, destroying old below may dereference freed GTK memory. */
 tray_menu=now_tray_menu_owned_new();
 tray_menu_item("Open Bruiser",NOW_TRAY_OPEN_WINDOW);
 unsigned mask=tray_button_mask();
 if(now_ui_state_assistant_tray_enabled())mask|=1u<<NOW_TRAY_ASSISTANT;
 if(mask){
  tray_separator();
  char desktop[128];
  now_tray_desktop_caption(desktop, sizeof desktop);
  int order[NOW_TRAY_ORDER_COUNT];
  now_tray_order_load(order);
  for (int position = 0; position < NOW_TRAY_ORDER_COUNT; ++position) {
      int action = order[position];
      if (!(mask & (1u << action))) {
          continue;
      }
      /* Standard menu items work with GTK and AppIndicator/DBusMenu. */
      char caption[256];
      if (!now_tray_service_caption(action, desktop, caption, sizeof caption)) {
          continue;
      }
      GtkWidget *item = gtk_menu_item_new_with_label(caption);
      g_signal_connect_data(item, "activate", (GCallback)tray_action,
                            (void *)(long)action, NULL, 0);
      gtk_menu_shell_append(GTK_MENU_SHELL(tray_menu), item);
  }
 }
 tray_separator();
 tray_menu_item("Restart streaming service…",NOW_TRAY_RESTART_STREAMING);
 tray_separator();
 tray_menu_item("System Info",NOW_TRAY_OPEN_SYSTEM_INFO);
 tray_menu_item("Settings",NOW_TRAY_OPEN_SETTINGS);
 tray_separator();tray_menu_item("Quit",NOW_TRAY_QUIT);
 /* Transient playback belongs at the very end of the menu. Use native
  * menu actions so XFCE and AppIndicator remain compatible. */
 if(now_music_is_playing_session()){
  tray_separator();
  const char *caption=now_music_caption();
  char *short_title=g_utf8_strlen(caption,-1)>46?
      g_strconcat(g_utf8_substring(caption,0,45),"…",NULL):
      g_strdup(caption);
  GtkWidget *playing=gtk_menu_item_new_with_label(short_title);
  gtk_widget_set_tooltip_text(playing,caption);
  g_signal_connect(playing,"activate",G_CALLBACK(tray_music_open_current),NULL);
  gtk_menu_shell_append(GTK_MENU_SHELL(tray_menu),playing);
  g_free(short_title);
  GtkWidget *prev=gtk_menu_item_new_with_label("⏮  Previous");
  g_signal_connect(prev,"activate",G_CALLBACK(tray_music_previous),NULL);
  gtk_menu_shell_append(GTK_MENU_SHELL(tray_menu),prev);
  GtkWidget *pause=gtk_menu_item_new_with_label(
                        now_music_is_paused()?"▶  Play":"⏸  Pause");
  g_signal_connect(pause,"activate",G_CALLBACK(tray_music_pause),NULL);
  gtk_menu_shell_append(GTK_MENU_SHELL(tray_menu),pause);
  GtkWidget *next=gtk_menu_item_new_with_label("⏭  Next");
  gtk_widget_set_sensitive(next,now_music_can_next());
  g_signal_connect(next,"activate",G_CALLBACK(tray_music_next),NULL);
  gtk_menu_shell_append(GTK_MENU_SHELL(tray_menu),next);
 }
 gtk_widget_show_all(tray_menu);
 if(app_indicator && app_indicator_set_menu_fn)app_indicator_set_menu_fn(app_indicator,tray_menu);
 now_tray_menu_owned_destroy(old);
}
static void tray_initialize(void){
 tray_build_menu();
 /* Only publish an SNI icon when a desktop is actually listening for it. */
 if(status_notifier_watcher_present()){
   indicator_library=dlopen("libayatana-appindicator3.so.1",RTLD_LAZY|RTLD_LOCAL);
   if(!indicator_library)indicator_library=dlopen("libappindicator3.so.1",RTLD_LAZY|RTLD_LOCAL);
   if(indicator_library){
     void*(*new_indicator)(const char*,const char*,int)=dlsym(indicator_library,"app_indicator_new");
     app_indicator_set_status_fn=dlsym(indicator_library,"app_indicator_set_status");
     app_indicator_set_menu_fn=dlsym(indicator_library,"app_indicator_set_menu");
     void (*set_indicator_title)(void*,const char*)=dlsym(indicator_library,"app_indicator_set_title");
     if(new_indicator && app_indicator_set_status_fn && app_indicator_set_menu_fn){
       app_indicator=new_indicator("optiplex-now","optiplex-now-tray",0);
       if(app_indicator){
         if(set_indicator_title)set_indicator_title(app_indicator,"Bruiser");
         app_indicator_set_menu_fn(app_indicator,tray_menu);
         app_indicator_set_status_fn(app_indicator,1); /* ACTIVE */
         using_status_notifier=1;
         tray_available=1;
         return;
       }
     }
     dlclose(indicator_library);
     indicator_library=NULL;
   }
 }
 /* XFCE Notification Area and desktops without an SNI host. */
 tray_icon=gtk_status_icon_new_from_icon_name("optiplex-now-tray");
 gtk_status_icon_set_tooltip_text(GTK_STATUS_ICON(tray_icon),"Bruiser");
 g_signal_connect_data(tray_icon,"activate",(GCallback)tray_toggle,NULL,NULL,0);
 g_signal_connect_data(tray_icon,"popup-menu",(GCallback)tray_popup,NULL,NULL,0);
 gtk_status_icon_set_visible(GTK_STATUS_ICON(tray_icon),1);
}

static gboolean initial_tray_check(void *unused){
 (void)unused;
 /* Show the window rather than leave an unreachable background process. */
 if(!can_minimize_to_tray())tray_show_window();
 return 0;
}
int main(int argc,char**argv) {
 int start_in_tray=0;
 for(int i=1;i<argc;i++){
  if(!strcmp(argv[i],"--start-in-tray")){
   start_in_tray=1;
   for(int j=i;j<argc-1;j++)argv[j]=argv[j+1];
   argc--;i--;
  }
 }
 int instance_result=now_instance_claim();
 if(instance_result<=0)return instance_result==0?0:1;
 fonts_register();gtk_init(&argc,&argv);now_media_bind(videos_status_message,browser_open,NULL);gtk_window_set_default_icon_name("optiplex-now");now_config_load();
 GtkCssProvider*cp=gtk_css_provider_new();gtk_css_provider_load_from_data(GTK_CSS_PROVIDER(cp),now_ui_theme_css(),-1,NULL);
 gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),GTK_STYLE_PROVIDER(cp),GTK_STYLE_PROVIDER_PRIORITY_APPLICATION+1);
 /* Shared baseline covers stock GTK controls. Existing app component styles
  * retain precedence for navigation, dangers and primary actions. */
 const char *theme_path=g_file_test("/usr/lib/optiplex-now/now-theme.css",G_FILE_TEST_IS_REGULAR)
   ? "/usr/lib/optiplex-now/now-theme.css" : "src/now-theme.css";
 if(g_file_test(theme_path,G_FILE_TEST_IS_REGULAR)){
   GtkCssProvider*base_theme=gtk_css_provider_new();
   if(gtk_css_provider_load_from_path(base_theme,theme_path,NULL))
     gtk_style_context_add_provider_for_screen(
       gdk_screen_get_default(),GTK_STYLE_PROVIDER(base_theme),
       GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
   g_object_unref(base_theme);
 }

 /* Give the dashboard enough height for server controls on normal displays.
   Bound it to the monitor's usable area so older laptops and projectors can
   still access everything through the existing scrolled container. */
  now_ui_state_load();
  int initial_width=640;
  int initial_height=500;
  now_ui_state_window_size(&initial_width,&initial_height);
  GdkDisplay *display = gdk_display_get_default();
  if (display) {
    GdkMonitor *monitor = gdk_display_get_primary_monitor(display);
    if (!monitor && gdk_display_get_n_monitors(display) > 0) {
      monitor = gdk_display_get_monitor(display, 0);
    }
    if (monitor) {
      GdkRectangle workarea;
      gdk_monitor_get_workarea(monitor, &workarea);
      /* Keep saved geometry within the current display's work area. */
      initial_width=MIN(initial_width,MAX(400,workarea.width-64));
      initial_height=MIN(initial_height,MAX(340,workarea.height-100));
    }
  }
  win=gtk_window_new(GTK_WINDOW_TOPLEVEL);
  gtk_window_set_title(GTK_WINDOW(win),"Bruiser");
  gtk_window_set_default_size(GTK_WINDOW(win),initial_width,initial_height);
  gtk_window_set_resizable(GTK_WINDOW(win),TRUE);
 gtk_window_set_icon_name(GTK_WINDOW(win),"optiplex-now");gtk_window_set_position(GTK_WINDOW(win),1);
 g_signal_connect_data(win,"destroy",(GCallback)on_window_destroy,NULL,NULL,0);
 g_signal_connect_data(win,"delete-event",(GCallback)close_to_tray,NULL,NULL,0);
 g_signal_connect_data(win,"window-state-event",(GCallback)minimize_to_tray,NULL,NULL,0);
 g_signal_connect_data(win,"size-allocate",(GCallback)on_size,NULL,NULL,0);
 g_signal_connect(win,"configure-event",G_CALLBACK(on_window_configure),NULL);
 /* Keep navigation visible while only the active page body changes. */
 GtkWidget*window_root=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
 gtk_container_add(GTK_CONTAINER(win),window_root);
 /* Six destinations must not enlarge the minimum window on older
  * small-screen clients. Keep native GTK tab highlighting on the inner box
  * and make overflow visibly scrollable when the window is narrow. */
 GtkWidget*nav_scroll=gtk_scrolled_window_new(NULL,NULL);
 gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(nav_scroll),
   GTK_POLICY_AUTOMATIC,GTK_POLICY_NEVER);
 gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(nav_scroll),320);
 gtk_widget_set_hexpand(nav_scroll,TRUE);
 add(window_root,nav_scroll,0);
 GtkWidget*nav=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,7);
 gtk_widget_set_name(nav,"mainnav");
 gtk_container_add(GTK_CONTAINER(nav_scroll),nav);
 main_pages=gtk_stack_new();
 /* A hidden Settings/Downloads page must not define the minimum window width. */
 gtk_stack_set_hhomogeneous(GTK_STACK(main_pages),FALSE);
 gtk_stack_set_vhomogeneous(GTK_STACK(main_pages),FALSE);
 /* Top navigation is tab-like: avoid a sliding offscreen surface during
  * the first allocation of the nested Downloads GTK stacks. */
 gtk_stack_set_transition_type(GTK_STACK(main_pages),GTK_STACK_TRANSITION_TYPE_NONE);
 gtk_widget_set_vexpand(main_pages,TRUE);add(window_root,main_pages,1);
 GtkWidget*nav_space=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,0);
 gtk_widget_set_hexpand(nav_space,TRUE);add(nav,nav_space,1);
 GtkWidget*dashboard_tab=button("DASHBOARD","navtab");
 now_nav_bind_link(dashboard_tab,main_pages,"dashboard");
 now_nav_mark_tab(dashboard_tab,"dashboard");
 add(nav,dashboard_tab,0);
 GtkWidget*games_tab=button("GAMES","navtab");
 now_nav_bind_link(games_tab,main_pages,"games");
 now_nav_mark_tab(games_tab,"games");
 add(nav,games_tab,0);
 GtkWidget*videos_tab=button("VIDEOS","navtab");
 g_signal_connect(videos_tab,"clicked",G_CALLBACK(on_videos_tab),NULL);
 now_nav_mark_tab(videos_tab,"videos");
 add(nav,videos_tab,0);
 GtkWidget*music_tab=button("MUSIC","navtab");
 g_signal_connect(music_tab,"clicked",G_CALLBACK(on_music_tab),NULL);
 now_nav_mark_tab(music_tab,"music");
 add(nav,music_tab,0);
 GtkWidget*downloads_tab=button("DOWNLOADS","navtab");
 g_signal_connect(downloads_tab,"clicked",G_CALLBACK(on_downloads_tab),NULL);
 now_nav_mark_tab(downloads_tab,"downloads");
 add(nav,downloads_tab,0);
 GtkWidget*assistant_tab=button("ASSISTANT","navtab");
 now_nav_bind_link(assistant_tab,main_pages,"assistant");
 now_nav_mark_tab(assistant_tab,"assistant");
 add(nav,assistant_tab,0);
 GtkWidget*settings_tab=button("SETTINGS","navtab");
 g_signal_connect(settings_tab,"clicked",G_CALLBACK(on_settings),NULL);
 now_nav_mark_tab(settings_tab,"settings");
 add(nav,settings_tab,0);
 g_signal_connect(main_pages,"notify::visible-child",G_CALLBACK(now_nav_update_tabs),nav);
  GtkWidget*dash_scroll=gtk_scrolled_window_new(NULL,NULL);
 gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(dash_scroll),
  GTK_POLICY_AUTOMATIC,GTK_POLICY_AUTOMATIC);
 gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(dash_scroll),320);
 gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(dash_scroll),280);
 GtkWidget*shell=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);gtk_widget_set_name(shell,"shell");
 gtk_container_add(GTK_CONTAINER(dash_scroll),shell);
 gtk_stack_add_named(GTK_STACK(main_pages),dash_scroll,"dashboard");
 GtkWidget*games_page=now_games_page_new(G_CALLBACK(on_play_steam),
  G_CALLBACK(open_games_settings),&games_page_status,G_CALLBACK(on_kill_wolf_stream));
 gtk_stack_add_named(GTK_STACK(main_pages),games_page,"games");
 gtk_widget_show_all(games_page);
 GtkWidget*downloads_page=now_downloads_page();
 gtk_stack_add_named(GTK_STACK(main_pages),downloads_page,"downloads");
 gtk_widget_show_all(downloads_page);
 /* One trustworthy browser-first Jellyfin handoff; no unverified WebKit
  * player or per-device tray destinations are exposed in Private Alpha 1. */
 GtkWidget*videos_home=gtk_box_new(GTK_ORIENTATION_VERTICAL,14);
 gtk_widget_set_name(videos_home,"videos-home");
 gtk_widget_set_vexpand(videos_home,TRUE);
 gtk_container_set_border_width(GTK_CONTAINER(videos_home),20);
 /* No duplicate VIDEOS page title: the active application tab identifies it. */
 GtkWidget*videos_intro=label(
    "Your personal Jellyfin library on your approved server.","helper");
 gtk_label_set_line_wrap(GTK_LABEL(videos_intro),TRUE);
 add(videos_home,videos_intro,0);
 videos_status=label("Open the library in your default browser.","helper");
 gtk_label_set_line_wrap(GTK_LABEL(videos_status),TRUE);
 add(videos_home,videos_status,0);
 /* Match PLAY STEAM: dark tile with the orange bottom accent. */
 GtkWidget*video_browser=button("OPEN VIDEO LIBRARY  ↗","tile");
 gtk_widget_set_size_request(video_browser,-1,56);
 g_signal_connect(video_browser,"clicked",G_CALLBACK(videos_open_browser),NULL);
 add(videos_home,video_browser,0);
 GtkWidget*video_advanced=gtk_expander_new("VIDEO SETTINGS");
 gtk_widget_set_name(video_advanced,"videos-settings");
 GtkWidget*video_pref_box=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);
 gtk_container_set_border_width(GTK_CONTAINER(video_pref_box),10);
 GtkWidget*video_info=label(
   "Playback opens in your browser using Jellyfin's own account and controls. "
   "The tray shortcut opens the same authorized library.","helper");
 gtk_label_set_line_wrap(GTK_LABEL(video_info),TRUE);
 add(video_pref_box,video_info,0);
 GtkWidget*video_settings=button("OPEN SUBHUB  ↗","setupaction");
 g_signal_connect(video_settings,"clicked",G_CALLBACK(subhub_open),NULL);
 add(video_pref_box,video_settings,0);
 gtk_container_add(GTK_CONTAINER(video_advanced),video_pref_box);
 add(videos_home,video_advanced,0);
 gtk_stack_add_named(GTK_STACK(main_pages),videos_home,"videos");
 gtk_widget_show_all(videos_home);
 GtkWidget*assistant_home=gtk_box_new(GTK_ORIENTATION_VERTICAL,14);
 gtk_container_set_border_width(GTK_CONTAINER(assistant_home),20);
 GtkWidget*assistant_intro=label("Your local assistant, hosted on your server.","helper");
 gtk_label_set_line_wrap(GTK_LABEL(assistant_intro),TRUE);add(assistant_home,assistant_intro,0);
 GtkWidget*assistant_button=button("OPEN ASSISTANT  ↗","tile");
 gtk_widget_set_size_request(assistant_button,-1,56);
 g_signal_connect(assistant_button,"clicked",G_CALLBACK(assistant_open),NULL);
 add(assistant_home,assistant_button,0);
 gtk_stack_add_named(GTK_STACK(main_pages),assistant_home,"assistant");
 gtk_widget_show_all(assistant_home);
 /* A separate, optional GTK library view; no new host privileges.
  * Real catalog browsing uses the upstream OpenSubsonic app-password API.
  * Native playback and tray controls are gated on later physical tests. */
 GtkWidget*music_home=now_music_build(browser_open,on_settings,music_tray_changed);
 gtk_stack_add_named(GTK_STACK(main_pages),music_home,"music");
 GtkWidget*body=gtk_box_new(GTK_ORIENTATION_VERTICAL,9);gtk_container_set_border_width(GTK_CONTAINER(body),14);add(shell,body,1);
 GtkWidget*head=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,15);add(body,head,0);
 GtkWidget*brandcol=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);gtk_widget_set_hexpand(brandcol,1);add(head,brandcol,1);
 model_heading=label(current_model(),"title");
 gtk_label_set_ellipsize(GTK_LABEL(model_heading),3);
 gtk_label_set_max_width_chars(GTK_LABEL(model_heading),22);
 add(brandcol,model_heading,0);
 GtkWidget*right=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);gtk_widget_set_valign(right,GTK_ALIGN_CENTER);add(head,right,0);
 GtkWidget*tools=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);add(right,tools,0);
 indicator=label("● CHECKING","state");add(tools,indicator,0);
 metric_vpn=label("VPN: UNKNOWN","state");
 GtkWidget *vpn_button=gtk_button_new();
 gtk_widget_set_name(vpn_button,"vpn-shortcut");
 gtk_container_add(GTK_CONTAINER(vpn_button),metric_vpn);
 gtk_widget_set_tooltip_text(vpn_button,"Open VPN settings and connection status. Gluetun container status from server diagnostics. Not a verified VPN egress or kill-switch test.");
 gtk_widget_add_events(vpn_button,GDK_ENTER_NOTIFY_MASK|GDK_LEAVE_NOTIFY_MASK);
 g_signal_connect(vpn_button,"enter-notify-event",G_CALLBACK(dashboard_metric_cursor),NULL);
 g_signal_connect(vpn_button,"leave-notify-event",G_CALLBACK(dashboard_metric_cursor),NULL);
 g_signal_connect(vpn_button,"clicked",G_CALLBACK(on_vpn_settings),NULL);
 add(tools,vpn_button,0);
 /* Page links live in the fixed navigation bar, not duplicated here. */
 status_detail=label("","detail");add(right,status_detail,0);
 GtkWidget*rule=gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);gtk_widget_set_name(rule,"rule");gtk_widget_set_size_request(rule,-1,1);add(body,rule,0);
 GtkWidget*metrics=gtk_grid_new();gtk_grid_set_column_homogeneous(GTK_GRID(metrics),1);gtk_grid_set_column_spacing(GTK_GRID(metrics),8);add(body,metrics,0);
 /* Storage may move below CPU/GPU/RAM/VRAM in narrow windows. */
 g_object_set_data(G_OBJECT(main_pages),"now-dashboard-metrics",metrics);
 metric_cpu=label("CPU   --","metric");metric_gpu=label("GPU   --","metric");
 /* Optional cap telemetry must not force a wide minimum when enabled. */
 gtk_label_set_ellipsize(GTK_LABEL(metric_gpu),PANGO_ELLIPSIZE_END);
 gtk_label_set_ellipsize(GTK_LABEL(metric_cpu),PANGO_ELLIPSIZE_END);
 /* Two native buttons, each containing its original two readouts.
  * One shared hover/focus outline per pair; no individual metric hitboxes. */
 metric_ram=label("RAM   --","metric");metric_vram=label("VRAM   --","metric");
 GtkWidget *cpu_group=dashboard_metric_shortcut(metric_cpu,metric_ram,"Open CPU power controls",G_CALLBACK(on_dashboard_info_pressed));
 GtkWidget *gpu_group=dashboard_metric_shortcut(metric_gpu,metric_vram,"Open GPU power controls",G_CALLBACK(on_dashboard_gpu_pressed));
 gtk_grid_attach(GTK_GRID(metrics),cpu_group,0,0,1,2);
 gtk_grid_attach(GTK_GRID(metrics),gpu_group,1,0,1,2);
 GtkWidget*diskbox=gtk_box_new(GTK_ORIENTATION_VERTICAL,3);gtk_widget_set_name(diskbox,"drivemetric");
 GtkWidget*diskhead=label("STORAGE","storagehead");add(diskbox,diskhead,0);
 drive_combo=gtk_combo_box_text_new();gtk_widget_set_name(drive_combo,"drivecombo");gtk_widget_set_hexpand(drive_combo,1);
 gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(drive_combo),"Checking drives...");gtk_combo_box_set_active(GTK_COMBO_BOX(drive_combo),0);
 g_signal_connect_data(drive_combo,"changed",(GCallback)on_drive_changed,NULL,NULL,0);add(diskbox,drive_combo,0);
 metric_free=label("FREE  --","drivefree");add(diskbox,metric_free,0);
 gtk_grid_attach(GTK_GRID(metrics),diskbox,2,0,1,2);
 g_object_set_data(G_OBJECT(main_pages),"now-dashboard-storage",diskbox);
  metric_network=label("TAILSCALE  --","statusmetric");add(body,metric_network,0);
  metric_wolf=label("WOLF SERVICE  --","statusmetric");add(body,metric_wolf,0);
  metric_wolf_sessions=label("WOLF DESKTOPS  --","statusmetric");add(body,metric_wolf_sessions,0);
 /* The dashboard prioritizes host state. Launchers live on Software page. */
 GtkWidget*software=gtk_box_new(GTK_ORIENTATION_VERTICAL,9);
 gtk_container_set_border_width(GTK_CONTAINER(software),14);
 GtkWidget*software_scroll=gtk_scrolled_window_new(NULL,NULL);
 gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(software_scroll),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
 gtk_container_add(GTK_CONTAINER(software_scroll),software);
 gtk_stack_add_named(GTK_STACK(main_pages),software_scroll,"software");
 add(software,label("OTHER APPS","section"),0);
 grid=gtk_grid_new();gtk_grid_set_column_homogeneous(GTK_GRID(grid),1);gtk_grid_set_row_spacing(GTK_GRID(grid),7);gtk_grid_set_column_spacing(GTK_GRID(grid),7);
 gtk_widget_set_hexpand(grid,1);add(software,grid,0);
 const char *names[]={"GAMES","VIDEOS","MUSIC","FILES","DOWNLOADS","TERMINAL","DESKTOP","WEB GAMING"};
 for(int i=0;i<8;i++){tiles[i]=button(names[i],"tile");g_signal_connect_data(tiles[i],"clicked",(GCallback)on_tile,(void*)(long)i,NULL,0);}
 GtkWidget*sec=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);add(sec,label("SERVER POWER","section"),1);add(body,sec,0);
 power_grid=gtk_grid_new();gtk_grid_set_column_spacing(GTK_GRID(power_grid),7);gtk_grid_set_row_spacing(GTK_GRID(power_grid),7);
 gtk_grid_set_column_homogeneous(GTK_GRID(power_grid),1);add(body,power_grid,0);
 const char*pow_names[]={"ON","RESTART","OFF"};
 const int pow_action_ids[]={0,2,3}; /* Keep the existing wake, restart and shutdown paths. */
 for(int i=0;i<3;i++){powers[i]=button(pow_names[i],i==2?"danger":"power");g_signal_connect_data(powers[i],"clicked",(GCallback)on_power,(void*)(long)pow_action_ids[i],NULL,0);}
 footer=label("","footer");add(body,footer,0);
 reflow(initial_width);
 /* Downloads is shown during stack construction for its fallback page.
  * GTK may select that first visible child while Dashboard is still hidden.
  * Show all supported startup children, then explicitly choose the requested
  * startup page, including Dashboard. Do this before showing the window. */
 gtk_widget_show_all(dash_scroll);
 gtk_widget_show_all(software_scroll);
 now_nav_show_page(main_pages,first_run?"dashboard":now_ui_state_start_page());
 /* Initialize the tray before showing the window to avoid login flicker. */
 tray_initialize();
 if(!start_in_tray || first_run)gtk_widget_show_all(win);
 else g_timeout_add(1800,initial_tray_check,NULL);
 g_timeout_add(300,reopen_check,NULL);
 g_timeout_add(15000,periodic,NULL);refresh();
 if(!*cfg[0])g_idle_add(first_setup,NULL); /* discover after Tailscale sign-in */
 gtk_main();subhub_close();return 0;
}
