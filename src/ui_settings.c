#include "ui_settings.h"
#include "ui_navigation.h"
#include "config.h"
#include "tray_prefs.h"
#include "desktop_autostart.h"
#include "ui_state.h"
#include <string.h>

/* Presentation mirrors the previous main.c GTK markup; all actions
 * remain application-owned callback hooks. */
static GtkWidget *label(const char *text,const char *id){
 GtkWidget *l=gtk_label_new(text);
 gtk_label_set_xalign(GTK_LABEL(l),0);
 if(id)gtk_widget_set_name(l,id);
 if(id && !strcmp(id,"helper")){
  /* Optional/advanced Settings text must wrap instead of enlarging the
   * minimum window width, including when Host GPU is the visible page. */
  gtk_label_set_line_wrap(GTK_LABEL(l),TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(l),48);
 }
 return l;
}
static GtkWidget *button(const char *text,const char *id){
 GtkWidget *b=gtk_button_new_with_label(text);
 if(id)gtk_widget_set_name(b,id);
 /* Settings actions should use natural label width, not stretch across the
  * entire scrolled page. GTK retains their existing touch-target padding. */
 if(id && (!strcmp(id,"setupaction") || !strcmp(id,"navback")))
  gtk_widget_set_halign(b,GTK_ALIGN_START);
 return b;
}
static void add(GtkWidget *box,GtkWidget *child,int expand){
 gtk_box_pack_start(GTK_BOX(box),child,expand,expand,0);
}
static GtkWidget *settings_page(GtkWidget *stack,const char *name){
 GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
 gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
 GtkWidget *content=gtk_box_new(GTK_ORIENTATION_VERTICAL,12);
 gtk_container_set_border_width(GTK_CONTAINER(content),14);
 gtk_container_add(GTK_CONTAINER(scroll),content);
 gtk_stack_add_named(GTK_STACK(stack),scroll,name);
 return content;
}
static void settings_link(GtkWidget *container,GtkWidget *stack,const char *caption,const char *page){
 gboolean back=g_str_has_prefix(caption,"‹");
 GtkWidget *b=button(caption,back?"navback":"setupaction");
 if(back)gtk_widget_set_halign(b,GTK_ALIGN_START);
 now_nav_bind_link(b,stack,page);
 add(container,b,0);
}
/* Settings home is a responsive 2-up menu, not a stack of tiny left-aligned
 * actions. GtkFlowBox drops to one full-width column on narrow displays. */
static void settings_menu_reflow(GtkWidget *menu,GtkAllocation *allocation,
                                 gpointer unused){
 (void)unused;
 /* GTK can fit two short captions into a 430px surface. Prefer one wide
  * card per row there; avoid compressed, uneven-looking navigation. */
 guint columns=allocation->width<540?1u:2u;
 if(gtk_flow_box_get_max_children_per_line(GTK_FLOW_BOX(menu))!=columns)
  gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(menu),columns);
}
static GtkWidget *settings_home_menu_new(void){
 GtkWidget *menu=gtk_flow_box_new();
 gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(menu),GTK_SELECTION_NONE);
 gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(menu),TRUE);
 gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(menu),1);
 gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(menu),2);
 gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(menu),10);
 gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(menu),10);
 gtk_widget_set_hexpand(menu,TRUE);
 gtk_widget_set_halign(menu,GTK_ALIGN_FILL);
 gtk_widget_set_name(menu,"settings-menu");
 g_signal_connect(menu,"size-allocate",G_CALLBACK(settings_menu_reflow),NULL);
 return menu;
}
static GtkWidget *settings_menu_button(GtkWidget *menu,const char *caption){
 GtkWidget *b=button(caption,"settingscard");
 gtk_widget_set_hexpand(b,TRUE);
 gtk_widget_set_halign(b,GTK_ALIGN_FILL);
 gtk_widget_set_size_request(b,-1,50);
 gtk_container_add(GTK_CONTAINER(menu),b);
 return b;
}
static void settings_menu_link(GtkWidget *menu,GtkWidget *stack,
                               const char *caption,const char *page){
 GtkWidget *b=settings_menu_button(menu,caption);
 now_nav_bind_link(b,stack,page);
}
/* XFCE-style list ordering: move the existing row, preserving its checkboxes. */
static void tray_order_move(GtkWidget *button,gpointer direction_ptr){
 GtkWidget *row=gtk_widget_get_ancestor(button,GTK_TYPE_LIST_BOX_ROW);
 if(!row)return;
 GtkListBox *list=GTK_LIST_BOX(gtk_widget_get_parent(row));
 int from=gtk_list_box_row_get_index(GTK_LIST_BOX_ROW(row));
 int delta=GPOINTER_TO_INT(direction_ptr);
 int to=from+delta;
 if(to<0 || to>=NOW_TRAY_ORDER_COUNT)return;
 g_object_ref(row);
 gtk_container_remove(GTK_CONTAINER(list),row);
 gtk_list_box_insert(list,row,to);
 g_object_unref(row);
 gtk_widget_show_all(GTK_WIDGET(list));
}
void now_settings_collect(const NowSettingsForm *form, NowSettingsDraft *draft)
{
    if (!form || !draft) return;
    memset(draft, 0, sizeof *draft);
    for (int i = 0; i < NOW_TRAY_ACTIONS; ++i) {
        draft->fields[i] = gtk_entry_get_text(GTK_ENTRY(form->fields[i]));
        draft->tray_selected[i] = gtk_toggle_button_get_active(
            GTK_TOGGLE_BUTTON(form->tray_checks[i]));
        draft->featured_selected[i] = !!(form->featured_mask & (1u << i));
    }
    for (int i = 0; i < NOW_TRAY_ORDER_COUNT; ++i) {
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(
            GTK_LIST_BOX(form->order_list), i);
        draft->order[i] = row ?
            GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "service-id")) - 1 : i;
    }
    draft->disk_path = gtk_entry_get_text(GTK_ENTRY(form->diskentry));
    draft->browser_choice = gtk_combo_box_get_active(GTK_COMBO_BOX(form->combo));
    draft->desktop_caption = gtk_entry_get_text(
        GTK_ENTRY(form->desktop_caption_entry));
    draft->web_gaming_url = gtk_entry_get_text(
        GTK_ENTRY(form->web_url_entry));
    draft->startup_page = gtk_combo_box_get_active_id(
        GTK_COMBO_BOX(form->startup_choice));
    draft->login_tray_enabled = gtk_toggle_button_get_active(
        GTK_TOGGLE_BUTTON(form->login_tray_toggle));
    draft->gpu_power_enabled = gtk_toggle_button_get_active(
        GTK_TOGGLE_BUTTON(form->gpu_power_toggle));
    draft->assistant_tray_enabled = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(form->tray_checks[NOW_TRAY_ASSISTANT]));
}

/* Enable the detailed control only after the user explicitly opts in. */
static void gpu_power_toggle_changed(GtkToggleButton *toggle, gpointer control)
{
 gtk_widget_set_sensitive(GTK_WIDGET(control),
                          gtk_toggle_button_get_active(toggle));
}
/* The view never saves preferences or performs owner/host actions. */
GtkWidget *now_settings_build(GtkWidget *main_pages, GtkWidget *parent,
                              const NowSettingsCallbacks *callbacks,
                              const char values[CONFIG_COUNT][CONFIG_VALUE_SIZE],
                              unsigned featured_mask, unsigned tray_mask,
                              GtkWidget **tailscale_label_out){
 if(!main_pages || !parent || !callbacks || !values)return NULL;
 GtkWidget *win=parent;
 GtkWidget *settings_view=NULL;
 NowSettingsForm *form=g_new0(NowSettingsForm,1);
 GtkWidget*d=win;
 settings_view=gtk_scrolled_window_new(NULL,NULL);
 gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(settings_view),
  GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
 form->root=settings_view;
 g_object_set_data_full(G_OBJECT(settings_view),"now-settings-form",form,g_free);
 GtkWidget*area=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);
 gtk_container_add(GTK_CONTAINER(settings_view),area);
 gtk_stack_add_named(GTK_STACK(main_pages),settings_view,"settings");
 GtkWidget*stack=gtk_stack_new();
 /* Long hidden advanced pages must not impose a fixed window width. */
 gtk_stack_set_hhomogeneous(GTK_STACK(stack),FALSE);
 g_object_set_data(G_OBJECT(settings_view),"now-settings-stack",stack);
 gtk_stack_set_transition_type(GTK_STACK(stack),GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT_RIGHT);
 gtk_widget_set_vexpand(stack,TRUE);
 add(area,stack,1);
 GtkWidget*home=settings_page(stack,"home");
 /* The selected SETTINGS tab identifies this page. */
 add(home,label("Choose a section to configure this client or its approved server.","helper"),0);
 GtkWidget*home_menu=settings_home_menu_new();
 g_object_set_data(G_OBJECT(settings_view),"now-settings-menu",home_menu);
 add(home,home_menu,0);
 settings_menu_link(home_menu,stack,"CONNECTION & TAILSCALE  ›","connection");
 settings_menu_link(home_menu,stack,"STREAMING  ›","gaming");
 settings_menu_link(home_menu,stack,"APPEARANCE & TRAY  ›","preferences");
 settings_menu_link(home_menu,stack,"ADVANCED SERVER ADMIN  ›","gpu");
 GtkWidget*connection=settings_page(stack,"connection");
 GtkWidget*gaming=settings_page(stack,"gaming");
 GtkWidget*preferences=settings_page(stack,"preferences");
  GtkWidget*gpu=settings_page(stack,"gpu");
  settings_link(gpu,stack,"‹ BACK TO SETTINGS","home");
  add(gpu,label("GPU POWER","modalheading"),0);
  GtkWidget*gpu_enable=gtk_check_button_new_with_label("ENABLE OPTIONAL LACT GPU POWER CONTROLS");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(gpu_enable),
                               now_ui_state_gpu_power_enabled());
  form->gpu_power_toggle=gpu_enable;
  add(gpu,gpu_enable,0);
  add(gpu,label("Optional on this device. Save Settings to keep the Dashboard cap/max readout enabled. No LACT installation or host changes are made automatically.","helper"),0);
  add(gpu,label("The Dashboard shows the active power cap and GPU maximum. Open detailed host controls to adjust the cap.","helper"),0);
  GtkWidget*gpu_open=button("OPEN GPU POWER CONTROLS","setupaction");
  gtk_widget_set_sensitive(gpu_open,now_ui_state_gpu_power_enabled());
  g_signal_connect(gpu_enable,"toggled",G_CALLBACK(gpu_power_toggle_changed),gpu_open);
  g_signal_connect(gpu_open,"clicked",callbacks->on_gpu_power,NULL);
  add(gpu,gpu_open,0);
  add(gpu,label("Uses your existing LACT daemon and owner-admin SSH. No new network listener.","helper"),0);
  GtkWidget*host_review=button("CHECK THIS PC FOR SERVER SETUP","setupaction");
  g_signal_connect(host_review,"clicked",callbacks->on_server_readiness,NULL);
  add(gpu,host_review,0);
  GtkWidget*other_apps=button("OTHER APPS","setupaction");
  now_nav_bind_link(other_apps,main_pages,"software");add(gpu,other_apps,0);
  GtkWidget*system_info=button("SYSTEM INFO","setupaction");
  g_signal_connect(system_info,"clicked",callbacks->on_system_info,NULL);add(gpu,system_info,0);
 GtkWidget*pages[]={connection,gaming,preferences};
 for(int k=0;k<3;k++)settings_link(pages[k],stack,"‹ BACK TO SETTINGS","home");
 GtkWidget*col=connection;
 add(col,label("CONNECTION","modalheading"),0);
 add(col,label("Bruiser discovers your server through Tailscale. Manual overrides are optional.","helper"),0);
 GtkWidget *tailscale_label=label("CHECKING TAILSCALE","helper");add(col,tailscale_label,0);
 if(tailscale_label_out)*tailscale_label_out=tailscale_label;
 GtkWidget*gt=gtk_grid_new();gtk_grid_set_column_spacing(GTK_GRID(gt),10);gtk_grid_set_row_spacing(GTK_GRID(gt),7);add(col,gt,0);
 GtkWidget*advanced_grid=gtk_grid_new();gtk_grid_set_column_spacing(GTK_GRID(advanced_grid),10);gtk_grid_set_row_spacing(GTK_GRID(advanced_grid),7);
 GtkWidget*advanced=gtk_expander_new("ADVANCED SETTINGS");gtk_container_add(GTK_CONTAINER(advanced),advanced_grid);
 const char*names[]={"Server IP","SSH user","Wake relay IP","Relay SSH user","Wake command","Videos URL (override)","Music URL (optional)","Downloads URL (override)"};
 GtkWidget **fields=form->fields;
 for(int i=0;i<8;i++){
  GtkWidget*l=label(names[i],NULL);gtk_widget_set_size_request(l,110,-1);
  GtkWidget*dest=i==0?gt:advanced_grid;int row=i==0?0:i==1?11:i-2;
  gtk_grid_attach(GTK_GRID(dest),l,0,row,1,1);
  fields[i]=gtk_entry_new();gtk_entry_set_text(GTK_ENTRY(fields[i]),values[i]);gtk_widget_set_hexpand(fields[i],1);gtk_grid_attach(GTK_GRID(dest),fields[i],1,row,1,1);
 }
 GtkWidget*disklabel=label("Downloads disk",NULL);
 GtkWidget*diskentry=gtk_entry_new();gtk_entry_set_text(GTK_ENTRY(diskentry),values[10]);gtk_widget_set_hexpand(diskentry,1);
 gtk_grid_attach(GTK_GRID(advanced_grid),disklabel,0,7,1,1);gtk_grid_attach(GTK_GRID(advanced_grid),diskentry,1,7,1,1);
 GtkWidget*combo=gtk_combo_box_text_new();const char*opts[]={"Default browser (automatic)","System default","Chrome Flatpak","Chrome native"};
 for(int i=0;i<4;i++)gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo),opts[i]);
 int which=!strcmp(values[8],"system")?1:!strcmp(values[8],"chrome-flatpak")?2:!strcmp(values[8],"chrome")?3:0;
 gtk_combo_box_set_active(GTK_COMBO_BOX(combo),which);
 gtk_grid_attach(GTK_GRID(advanced_grid),label("Browser",NULL),0,6,1,1);
 gtk_grid_attach(GTK_GRID(advanced_grid),combo,1,6,1,1);
 GtkWidget*actions=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,7);
 GtkWidget*t=button("TAILSCALE","setupaction");g_signal_connect_data(t,"clicked",callbacks->on_tail,NULL,NULL,0);add(actions,t,1);
 add(col,actions,0);
 GtkWidget*vpn_settings=button("VPN SETTINGS","setupaction");
 g_signal_connect(vpn_settings,"clicked",callbacks->on_vpn_settings,NULL);
 add(col,vpn_settings,0);
 /* Ordinary SSH access stays available to owners under Advanced Settings,
  * never in the normal client enrollment wizard. */
 PairContext *server_context=&form->server_context,*relay_context=&form->relay_context;
 server_context->relay=0;relay_context->relay=1;
 for(int i=0;i<8;i++){server_context->inputs[i]=fields[i];relay_context->inputs[i]=fields[i];}
 server_context->parent=d;relay_context->parent=d;
 GtkWidget*admin_ssh=button("AUTHORIZE OWNER ADMIN SSH KEY","setupaction");
 g_signal_connect_data(admin_ssh,"clicked",callbacks->on_pair_click,server_context,NULL,0);
 gtk_grid_attach(GTK_GRID(advanced_grid),admin_ssh,0,8,2,1);
 GtkWidget*relay_ssh=button("AUTHORIZE WAKE RELAY SSH KEY","setupaction");
 g_signal_connect_data(relay_ssh,"clicked",callbacks->on_pair_click,relay_context,NULL,0);
 gtk_grid_attach(GTK_GRID(advanced_grid),relay_ssh,0,9,2,1);
 GtkWidget*ssh_warning=label(
   "OWNER ADMIN ONLY. These keys grant ordinary server-account shell access, "
   "not restricted Games/Downloads authorization. Do not use for client onboarding.",
   "helper");
 gtk_label_set_line_wrap(GTK_LABEL(ssh_warning),TRUE);
 gtk_grid_attach(GTK_GRID(advanced_grid),ssh_warning,0,10,2,1);
 col=gaming;
 add(col,label("STREAMING","modalheading"),0);
 GtkWidget*moonlight=button("MOONLIGHT SETTINGS","setupaction");
 g_signal_connect(moonlight,"clicked",callbacks->on_moonlight_settings,NULL);add(col,moonlight,0);
 GtkWidget*appimage=button("SELECT MOONLIGHT APPIMAGE","setupaction");
 g_signal_connect(appimage,"clicked",callbacks->on_select_appimage,NULL);add(col,appimage,0);
 GtkWidget*recovery=gtk_expander_new("ADVANCED STREAMING RECOVERY");
 GtkWidget*recovery_box=gtk_box_new(GTK_ORIENTATION_VERTICAL,10);
 gtk_container_add(GTK_CONTAINER(recovery),recovery_box);
 add(col,recovery,0);col=recovery_box;
 GtkWidget*games=button("LEGACY STREAMING DIAGNOSTICS","setupaction");
 g_signal_connect_data(games,"clicked",callbacks->on_games_setup_from_settings,server_context,NULL,0);add(col,games,0);
 add(col,label("WEB GAMING URL (OPTIONAL)","helper"),0);
 GtkWidget*web_url_entry=gtk_entry_new();gtk_entry_set_placeholder_text(GTK_ENTRY(web_url_entry),"https://your-streaming-host.example");
 gtk_entry_set_text(GTK_ENTRY(web_url_entry),values[16]);add(col,web_url_entry,0);
 GtkWidget*websettings=button("WEB GAMING SETTINGS","setupaction");
 g_signal_connect_data(websettings,"clicked",callbacks->on_web_gaming_settings,NULL,NULL,0);add(col,websettings,0);
 GtkWidget*webadmin=button("WEB GAMING ADMIN","setupaction");
 g_signal_connect_data(webadmin,"clicked",callbacks->on_web_gaming_admin,NULL,NULL,0);add(col,webadmin,0);
 col=preferences;
 add(col,label("OPEN ON STARTUP","modalheading"),0);
 add(col,label("Open on Dashboard or Games. Downloads remains a normal tab; tray shortcuts are independent. Window size is remembered.","helper"),0);
 GtkWidget*startup_choice=gtk_combo_box_text_new();
 gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(startup_choice),"dashboard","Dashboard");
 gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(startup_choice),"games","Games");
 gtk_combo_box_set_active_id(GTK_COMBO_BOX(startup_choice),now_ui_state_start_page());
 form->startup_choice=startup_choice;
 add(col,startup_choice,0);
 gboolean login_enabled=FALSE;
 gboolean login_supported=now_desktop_autostart_get(&login_enabled);
 GtkWidget*login_tray_toggle=gtk_check_button_new_with_label(
   "START MINIMIZED IN SYSTEM TRAY AT LOGIN");
 gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(login_tray_toggle),login_enabled);
 gtk_widget_set_sensitive(login_tray_toggle,login_supported);
 form->login_tray_toggle=login_tray_toggle;
 add(col,login_tray_toggle,0);
 add(col,label(login_supported?
   "Runs once at desktop login. First-time setup or a missing system tray opens the window instead.":
   "An existing autostart entry is not recognized. Preserve or review it manually.",
   "helper"),0);
 add(col,label("DESKTOP SHORTCUT NAME","modalheading"),0);
 add(col,label("Caption after Desktop | in tray. Does not rename Wolf itself.","helper"),0);
 char desktop_label[128];now_tray_desktop_caption(desktop_label,sizeof desktop_label);
 GtkWidget*desktop_caption_entry=gtk_entry_new();
 gtk_entry_set_max_length(GTK_ENTRY(desktop_caption_entry),48);
 gtk_entry_set_text(GTK_ENTRY(desktop_caption_entry),desktop_label);
 add(col,desktop_caption_entry,0);
 add(col,label("SHORTCUTS","modalheading"),0);
 add(col,label("Choose which services appear in the system tray and their order.","helper"),0);
 form->featured_mask=featured_mask; /* Retain legacy config on save. */
 GtkWidget*order_list=gtk_list_box_new();
 gtk_list_box_set_selection_mode(GTK_LIST_BOX(order_list),GTK_SELECTION_NONE);
 gtk_widget_set_name(order_list,"trayorder");
 int current_order[NOW_TRAY_ORDER_COUNT];now_tray_order_load(current_order);
 GtkWidget*headers=gtk_grid_new();
 gtk_grid_set_column_spacing(GTK_GRID(headers),12);
 const char*head_names[]={"SERVICE","TRAY","MOVE"};
 int widths[]={128,52,84};
 for(int h=0;h<3;h++){
  GtkWidget*heading=label(head_names[h],"storagehead");
  gtk_widget_set_size_request(heading,widths[h],-1);
  gtk_label_set_xalign(GTK_LABEL(heading),h==0?0.0f:0.5f);
  gtk_grid_attach(GTK_GRID(headers),heading,h,0,1,1);
 }
 add(col,headers,0);
 for(int n=0;n<NOW_TRAY_ORDER_COUNT;n++){
   int i=current_order[n];
   GtkWidget*row=gtk_list_box_row_new();
   g_object_set_data(G_OBJECT(row),"service-id",GINT_TO_POINTER(i+1));
   GtkWidget*line=gtk_grid_new();
   gtk_grid_set_column_spacing(GTK_GRID(line),12);
   gtk_container_add(GTK_CONTAINER(row),line);
   GtkWidget*name=label(now_tray_service_name(i),NULL);
   gtk_widget_set_size_request(name,128,-1);
   gtk_label_set_xalign(GTK_LABEL(name),0);
   gtk_grid_attach(GTK_GRID(line),name,0,0,1,1);
   form->tray_checks[i]=gtk_check_button_new();
   gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(form->tray_checks[i]),
       i==NOW_TRAY_ASSISTANT ? now_ui_state_assistant_tray_enabled() : !!(tray_mask&(1u<<i)));
   GtkWidget*tray_box=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,0);
   gtk_widget_set_size_request(tray_box,52,-1);
   gtk_box_pack_start(GTK_BOX(tray_box),form->tray_checks[i],TRUE,FALSE,0);
   gtk_grid_attach(GTK_GRID(line),tray_box,1,0,1,1);
   GtkWidget*arrows=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,3);
   gtk_widget_set_size_request(arrows,84,-1);
   gtk_box_set_homogeneous(GTK_BOX(arrows),TRUE);
   GtkWidget*up=button("↑","setting"),*down=button("↓","setting");
   g_signal_connect(up,"clicked",G_CALLBACK(tray_order_move),GINT_TO_POINTER(-1));
   g_signal_connect(down,"clicked",G_CALLBACK(tray_order_move),GINT_TO_POINTER(1));
   add(arrows,up,0);add(arrows,down,0);
   gtk_grid_attach(GTK_GRID(line),arrows,2,0,1,1);
   gtk_list_box_insert(GTK_LIST_BOX(order_list),row,-1);
 }
 add(col,order_list,0);
 col=connection;
 GtkWidget*maintenance=gtk_expander_new("BACKUP & MAINTENANCE");
 GtkWidget*maintenance_box=gtk_box_new(GTK_ORIENTATION_VERTICAL,10);
 gtk_container_set_border_width(GTK_CONTAINER(maintenance_box),10);
 gtk_container_add(GTK_CONTAINER(maintenance),maintenance_box);
 add(col,advanced,0);
 add(col,maintenance,0);
 col=maintenance_box;
 GtkWidget*webmaint=button("WEB GAMING MAINTENANCE","setupaction");
 g_signal_connect_data(webmaint,"clicked",callbacks->on_web_gaming_maintenance,NULL,NULL,0);add(col,webmaint,0);
 PresetExportContext *export_context=&form->export_context;
 export_context->parent=d;export_context->disk=diskentry;
 for(int i=0;i<8;i++)export_context->fields[i]=fields[i];
 GtkWidget*export_btn=button("EXPORT CONNECTION PRESET","setupaction");
 g_signal_connect_data(export_btn,"clicked",callbacks->on_export_preset,export_context,NULL,0);add(col,export_btn,0);
  GtkWidget*full_export=button("EXPORT ENCRYPTED BACKUP","setupaction");
 g_signal_connect_data(full_export,"clicked",callbacks->on_export_full_backup,d,NULL,0);add(col,full_export,0);
 GtkWidget*full_import=button("RESTORE FULL BACKUP","setupaction");
 g_signal_connect_data(full_import,"clicked",callbacks->on_restore_full_backup,NULL,NULL,0);add(col,full_import,0);

 GtkWidget*hint=label("Preset has addresses, never passwords or SSH keys.","helper");add(col,hint,0);
 form->diskentry=diskentry;form->combo=combo;
 form->order_list=order_list;form->web_url_entry=web_url_entry;
 form->desktop_caption_entry=desktop_caption_entry;
 GtkWidget*actions_footer=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
 gtk_container_set_border_width(GTK_CONTAINER(actions_footer),10);
 GtkWidget*cancel=button("CANCEL","navtab"),*save=button("SAVE SETTINGS","setupaction");
 gtk_box_pack_end(GTK_BOX(actions_footer),save,FALSE,FALSE,0);
 gtk_box_pack_end(GTK_BOX(actions_footer),cancel,FALSE,FALSE,0);
 g_signal_connect(cancel,"clicked",callbacks->on_discard,NULL);
 g_signal_connect(save,"clicked",callbacks->on_save,form);
 add(area,actions_footer,0);
 gtk_widget_show_all(settings_view);
 gtk_stack_set_visible_child_name(GTK_STACK(stack),"home");
 gtk_stack_set_visible_child_name(GTK_STACK(main_pages),"settings");
 return settings_view;
}

