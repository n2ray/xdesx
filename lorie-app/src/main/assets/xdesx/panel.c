#define WNCK_I_KNOW_THIS_IS_UNSTABLE
#include <gtk/gtk.h>
#include <libwnck/libwnck.h>
#include <gdk/gdkx.h>
#include <X11/Xatom.h>
#include <X11/extensions/XInput2.h>
#include <X11/Xcursor/Xcursor.h>
#include <X11/extensions/Xfixes.h>
#include <math.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <stddef.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct WidgetBoard WidgetBoard;
typedef struct {
    WidgetBoard *board;
    gpointer picker;
    GtkWidget *tasks, *task_scroll, *separator, *status, *logo, *network_icon, *power_icon, *settings, *stack, *sidebar;
    GtkWidget *quick,*controls,*controls_art,*percent;
    GSList *switches;
    guint flags,route_generation;
    gchar *routes,*output_info;
    gboolean wall_auto;
    char painted_mode[12];
    GtkWidget *clock, *volume, *volume_popup, *network_button;
    GtkWidget *date_label, *clock_label, *date_art, *clock_art, *volume_art, *status_strip;
    GtkAdjustment *volume_level;
    int wifi_bars,previous_volume,year,month,day;
    GtkWidget *detail_popup,*battery_button;
    int mouse,pad,padprofile,limit,reverse,remember,opened,battery,charging;
    char palette[55],network[64],profile[64],options[96];
    char placed[64]; // the layout key (screen) the windows are placed for; profile once a screen change is relaid
    GtkWidget *mac_manager;
    WnckScreen *screen;
    GFileMonitor *monitor;
    GtkCssProvider *css;
    GtkWidget *launcher, *main_button, *bell, *ime_button, *ime_art;
    int language, appearance, dark, clock_format;
    GtkWidget *bell_art,*notification_popup;
    GtkWidget *ubuntu_cache,*ubuntu_action,*ubuntu_status,*ubuntu_manage,*ubuntu_refresh,*ubuntu_restart,*storage_status,*storage_button;
    GtkWidget *font_status,*font_button;
    GtkWidget *resolution_label,*count_label,*mac_page;
    GHashTable *notify_expanded;
    int notify_access,notify_ready,notify_names,notify_unread;
    Window dpi_owner;
    guint32 dpi_serial;
    GCancellable *wall_request;
    Pixmap wallpaper;
    guint wallpaper_timer;
    int wallpaper_width,wallpaper_height;
    int pixmap_width,pixmap_height;
    int cursor_event;
    int scale, render, return_sequence, rotation, fps, filter;
    // The room the panel's ends need for the phone display's rounded corners: the menu icon's inset on the left,
    // the bell's on the right (X pixels, 0 where no corner is over them)
    int end_left, end_right;
    GtkWidget *rotation_card;
    gboolean mac_open_full;
    GtkWidget *fullscreen_bar, *fullscreen_reveal;
    gboolean hold; // a fullscreen window is up somewhere: xdesx keeps the X size across screen changes
    Atom anchor_atom, accessible_anchor_atom;
    int anchor_x,anchor_y,anchor_h;
    guint anchor_idle, click_watch;
    Display *click_display;
    int xi_opcode;
    GtkWidget *starting; // names the application being opened, hidden otherwise
    guint starting_timer;
    guint tasks_idle, relayout_timer;
    gboolean tasks_rebuild;
    GtkWidget *bar;      // the panel's own box: its next allocation is where the popups re-anchor
    gulong bar_handler;
    int screen_w, screen_h;
    guint reveal_timer, hide_timer;
} Panel;

#include "panel-theme.h"
#include "panel-host.h"

/* gtk_dialog_run's modal grab blocks every window in the dialog's window group, by default all of the panel's: a
 * dialog left open (an SSH key waiting for its paste) froze the launcher, which then held the dialog too. A dialog
 * shares a group with its own parent only, so it blocks just the window it belongs to. */
static gint run_dialog(GtkDialog *d) {
    GtkWindow *parent=gtk_window_get_transient_for(GTK_WINDOW(d));
    GtkWindowGroup *g=parent && gtk_window_has_group(parent) ? g_object_ref(gtk_window_get_group(parent)) : gtk_window_group_new();
    if(parent && !gtk_window_has_group(parent)) gtk_window_group_add_window(g,parent);
    gtk_window_group_add_window(g,GTK_WINDOW(d));
    gint response=gtk_dialog_run(d);
    g_object_unref(g);
    return response;
}
#include "panel-language.h"
#include "panel-art.h"


static int menu_connect_flags(int flags) {
    const char *name = g_getenv("XDESK_MENU");
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    if (!name || strlen(name) >= sizeof(addr.sun_path)-1) return -1;
    strcpy(addr.sun_path+1, name);
    int fd = socket(AF_UNIX, SOCK_STREAM|SOCK_CLOEXEC|flags, 0);
    if (fd < 0) return -1;
    if(connect(fd,(void*)&addr,offsetof(struct sockaddr_un,sun_path)+1+strlen(name))<0){close(fd);return -1;}
    return fd;
}
static int menu_connect(void) { return menu_connect_flags(0); }
static gboolean action(const char *value) {
    int fd=menu_connect();if(fd<0)return FALSE;
    char *line = g_strdup_printf("action %s\n", value);
    gboolean ok = send(fd, line, strlen(line), MSG_NOSIGNAL) == (ssize_t)strlen(line);
    g_free(line);
    close(fd);
    return ok;
}
static void status_clicked(GtkButton *button, gpointer command) {
    (void)button;
    action(command);
}
/* Center the visible glyphs; a font line box reserves extra room for descenders. */
static gboolean draw_status_label(GtkWidget *label,cairo_t *cr,Panel *p) {
    PangoLayout *layout=gtk_label_get_layout(GTK_LABEL(label));
    PangoRectangle ink;
    pango_layout_get_pixel_extents(layout,&ink,NULL);
    double y=round((gtk_widget_get_allocated_height(label)-ink.height)/2.-ink.y);
    if (label==p->date_label) y+=1;
    gtk_render_layout(gtk_widget_get_style_context(label),cr,0,y,layout);
    return TRUE;
}
static GtkWidget *panel_icon_button(Panel *p,GtkWidget **art,GtkWidget **label) {
    GtkWidget *button=gtk_button_new();
    GtkWidget *content=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,0);
    gtk_container_add(GTK_CONTAINER(button),content);
    *art=gtk_drawing_area_new();
    gtk_box_pack_start(GTK_BOX(content),*art,FALSE,FALSE,0);
    g_signal_connect(*art,"draw",G_CALLBACK(draw_shortcut),p);
    if (label) {
        *label=gtk_label_new(NULL);
        g_signal_connect(*label,"draw",G_CALLBACK(draw_status_label),p);
        gtk_box_pack_start(GTK_BOX(content),*label,FALSE,FALSE,0);
    }
    gtk_widget_set_focus_on_click(button,FALSE);
    return button;
}
static void volume_changed(GtkAdjustment *level, Panel *p) {
    char command[16];
    snprintf(command,sizeof(command),"volume-%d",(int)round(gtk_adjustment_get_value(level)));
    action(command);
}
/* X fullscreen stays inside X, so its edge and button must see X pointer events. */
static void cancel_timer(guint *timer) {
    if (*timer) g_source_remove(*timer);
    *timer = 0;
}
static gboolean reveal_bar(gpointer data) {
    Panel *p = data;
    p->reveal_timer = 0;
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->fullscreen_reveal), TRUE);
    return G_SOURCE_REMOVE;
}
static gboolean hide_bar(gpointer data) {
    Panel *p = data;
    p->hide_timer = 0;
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->fullscreen_reveal), FALSE);
    gtk_window_resize(GTK_WINDOW(p->fullscreen_bar), 1, 1);
    return G_SOURCE_REMOVE;
}
static gboolean bar_crossing(GtkWidget *widget, GdkEventCrossing *e, Panel *p) {
    if (e->detail == GDK_NOTIFY_INFERIOR) return FALSE;
    cancel_timer(&p->reveal_timer);
    cancel_timer(&p->hide_timer);
    if (e->type == GDK_ENTER_NOTIFY && !(e->state & GDK_BUTTON1_MASK))
        p->reveal_timer = g_timeout_add(300, reveal_bar, p);
    if (e->type == GDK_LEAVE_NOTIFY)
        p->hide_timer = g_timeout_add(200, hide_bar, p);
    return FALSE;
}
static void leave_fullscreen(GtkButton *button, Panel *p) {
    WnckWindow *w = wnck_screen_get_active_window(p->screen);
    if (w && wnck_window_is_fullscreen(w)) wnck_window_set_fullscreen(w, FALSE);
}
static void remove_fullscreen_bar(Panel *p) {
    cancel_timer(&p->reveal_timer);
    cancel_timer(&p->hide_timer);
    if (p->fullscreen_bar) { gtk_widget_destroy(p->fullscreen_bar); action("x-fullscreen-off"); }
    p->fullscreen_bar = p->fullscreen_reveal = NULL;
}
static void update_fullscreen(Panel *p) {
    // Any fullscreen window, not only the active one: a game left in the background by alt-tab is still sized
    gboolean hold = FALSE;
    for (GList *l = wnck_screen_get_windows(p->screen); l; l = l->next)
        if (wnck_window_is_fullscreen(l->data) && !wnck_window_is_minimized(l->data)) hold = TRUE;
    if (hold != p->hold) { p->hold = hold; action(hold ? "x-hold-on" : "x-hold-off"); }
    WnckWindow *w = wnck_screen_get_active_window(p->screen);
    if (!w || !wnck_window_is_fullscreen(w)) {
        remove_fullscreen_bar(p);
        return;
    }
    if (p->fullscreen_bar) return;
    GdkScreen *screen = gdk_screen_get_default();
    int width = MAX(100, 136 * p->scale / 100);
    GtkWidget *bar = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_widget_set_name(bar,"xdesx-bar");
    p->fullscreen_bar = bar;
    action("x-fullscreen-on");
    gtk_window_set_accept_focus(GTK_WINDOW(bar), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(bar), FALSE);
    gtk_window_move(GTK_WINDOW(bar), (gdk_screen_get_width(screen) - width) / 2, 0);
    gtk_widget_set_size_request(bar, width, 2);
    GtkWidget *reveal = gtk_revealer_new();
    p->fullscreen_reveal = reveal;
    gtk_revealer_set_transition_type(GTK_REVEALER(reveal), GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
    gtk_revealer_set_transition_duration(GTK_REVEALER(reveal), 160);
    GtkWidget *button = gtk_button_new_with_label(T("返回窗口"));
    gtk_widget_set_size_request(button, width, MAX(32, 38 * p->scale / 100));
    gtk_widget_set_can_focus(button, FALSE);
    gtk_container_add(GTK_CONTAINER(reveal), button);
    gtk_container_add(GTK_CONTAINER(bar), reveal);
    gtk_widget_add_events(bar, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(bar, "enter-notify-event", G_CALLBACK(bar_crossing), p);
    g_signal_connect(bar, "leave-notify-event", G_CALLBACK(bar_crossing), p);
    g_signal_connect(button, "clicked", G_CALLBACK(leave_fullscreen), p);
    gtk_widget_show_all(bar);
}
#include "panel-layout.h"
static GtkWidget *item(GtkWidget *menu,const char *name) {
    GtkWidget *i=gtk_menu_item_new_with_label(name);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu),i);
    return i;
}
static gboolean timeout_dialog(gpointer d) {
    gtk_dialog_response(GTK_DIALOG(d),GTK_RESPONSE_CANCEL);
    return G_SOURCE_REMOVE;
}
/* The resolution/rotation confirmation opens just before the X screen changes size: placed on the old screen (and
 * moved with the windows' relayout) it ended up outside the new one, its button unreachable. Centred on the screen
 * as it is, again after each size change and once the relayout has run. */
static gboolean center_dialog_now(gpointer data) {
    GtkWindow *w=GTK_WINDOW(data);
    if (!gtk_widget_get_visible(GTK_WIDGET(w))) return G_SOURCE_REMOVE; // answered meanwhile
    int dw,dh; gtk_window_get_size(w,&dw,&dh);
    GdkScreen *s=gdk_screen_get_default();
    gtk_window_move(w,MAX(0,(gdk_screen_get_width(s)-dw)/2),MAX(0,(gdk_screen_get_height(s)-dh)/2));
    return G_SOURCE_REMOVE;
}
static void center_dialog(GdkScreen *screen,gpointer data) {
    center_dialog_now(data);
    g_timeout_add_full(G_PRIORITY_DEFAULT,700,center_dialog_now,g_object_ref(data),g_object_unref);
}
static void selected(GtkWidget *i,gpointer unused) {
    const char *op=g_object_get_data(G_OBJECT(i),"action");
    if (!strcmp(op,"linux-install")) {
        GtkWidget *d=gtk_message_dialog_new(GTK_WINDOW(gtk_widget_get_toplevel(i)),GTK_DIALOG_MODAL,GTK_MESSAGE_QUESTION,GTK_BUTTONS_NONE,"%s",T("下载 Ubuntu 应用环境？"));
        gtk_widget_set_name(d,"xdesx-settings");
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),"%s",T("需要联网下载 Ubuntu 并安装到本机，建议使用 Wi-Fi，并留出足够的存储空间。安装后即可从应用菜单启动 Linux 应用。"));
        gtk_dialog_add_buttons(GTK_DIALOG(d),T("取消"),GTK_RESPONSE_CANCEL,T("下载并安装"),GTK_RESPONSE_OK,NULL);
        gboolean install=run_dialog(GTK_DIALOG(d))==GTK_RESPONSE_OK;
        gtk_widget_destroy(d);
        if (!install) return;
    }
    gboolean rotate=g_str_has_prefix(op,"rotate-");
    if (!action(op) || (!rotate && !g_str_has_prefix(op,"render-"))) return;
    char *confirm=g_strdup_printf("%s-%s",rotate?"keepRotation":"confirm",op+7);
    GtkWidget *d=gtk_message_dialog_new(NULL,0,GTK_MESSAGE_QUESTION,GTK_BUTTONS_NONE,"%s",rotate?T("保留这个屏幕方向？"):T("保留这个桌面渲染分辨率？"));
    gtk_widget_set_name(d,"xdesx-settings");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),"%s",T("15 秒后自动恢复原设置。"));
    gtk_dialog_add_button(GTK_DIALOG(d),T("保留"),GTK_RESPONSE_OK);
    guint timer=g_timeout_add_seconds(14,timeout_dialog,d);
    gtk_window_set_position(GTK_WINDOW(d),GTK_WIN_POS_CENTER);
    gtk_window_set_keep_above(GTK_WINDOW(d),TRUE);
    gulong resized=g_signal_connect(gdk_screen_get_default(),"size-changed",G_CALLBACK(center_dialog),d);
    if (run_dialog(GTK_DIALOG(d))==GTK_RESPONSE_OK) action(confirm);
    g_signal_handler_disconnect(gdk_screen_get_default(),resized);
    if (g_main_context_find_source_by_id(NULL,timer)) g_source_remove(timer);
    gtk_widget_destroy(d);
    g_free(confirm);
}
static void command(GtkWidget *menu,const char *name,const char *value) {
    GtkWidget *i=item(menu,name);
    g_object_set_data_full(G_OBJECT(i),"action",g_strdup(value),g_free);
    g_signal_connect(i,"activate",G_CALLBACK(selected),NULL);
}
static void launch_window(const char *id,gboolean fixed1080,gboolean fullscreen) {
    char *title=g_build_filename(g_get_home_dir(),"titles",id,NULL);
    char *argv[6]={"xdesx-window",(char*)id,title,NULL,NULL,NULL};
    int n=3;
    if(fixed1080) argv[n++]="--fixed-1080";
    if(fullscreen) argv[n++]="--fullscreen";
    g_spawn_async(NULL,argv,NULL,G_SPAWN_SEARCH_PATH,NULL,NULL,NULL,NULL);
    g_free(title);
}
static void launch(GtkMenuItem *i,gpointer data){launch_window(data,FALSE,FALSE);}
static void style_desktop(Panel *);
static void pick_ime(GtkButton *,gpointer);
static void show_volume(GtkButton *,Panel *);
static void route_rows(Panel *,char **,int);
static gboolean category_mark(GtkWidget *,cairo_t *,gpointer);
#include "panel-controls.h"
static void widgets_repaint(Panel *);
static void picker_open(Panel *,int);
static void widgets_layout(Panel *);
#include "panel-wallpaper.h"
#include "panel-cursor.h"
#include "panel-notifications.h"
#include "panel-widgets.h"
#include "panel-widget-picker.h"
#include "panel-settings.h"

static void popup(GtkWidget *menu,GtkWidget *button) {
    g_signal_connect_swapped(menu,"selection-done",G_CALLBACK(gtk_widget_destroy),menu);
    gtk_widget_show_all(menu);
    gtk_menu_popup_at_widget(GTK_MENU(menu),button,GDK_GRAVITY_SOUTH_WEST,GDK_GRAVITY_NORTH_WEST,NULL);
}
static void open_shortcut(GtkWidget *button, gpointer path) {
    g_autofree char *data=NULL;
    if (!g_file_get_contents(path,&data,NULL,NULL) || !*data) {
        GtkWidget *menu=gtk_menu_new();
        gtk_widget_set_sensitive(item(menu,T("没有可用的应用")),FALSE);
        popup(menu,button);
        return;
    }
    g_auto(GStrv) rows=g_strsplit(g_strchomp(data),"\n",-1);
    GtkWidget *menu=NULL;
    for (char **row=rows;*row;row++) {
        char *label=strchr(*row,'\t');
        if (!label) continue;
        *label++=0;
        if (!rows[1]) { launch_window(*row,FALSE,FALSE); return; }
        if (!menu) menu=gtk_menu_new();
        char *icon=strchr(label,'\t');
        if (icon) *icon++=0;
        GdkPixbuf *pixbuf=icon && g_path_is_absolute(icon)?gdk_pixbuf_new_from_file_at_scale(icon,24,24,TRUE,NULL):NULL;
        GtkWidget *image=pixbuf?gtk_image_new_from_pixbuf(pixbuf):gtk_image_new_from_icon_name("applications-other",GTK_ICON_SIZE_MENU);
        g_clear_object(&pixbuf);
        GtkWidget *entry=gtk_menu_item_new();
        GtkWidget *row_box=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
        gtk_box_pack_start(GTK_BOX(row_box),image,FALSE,FALSE,0);
        gtk_box_pack_start(GTK_BOX(row_box),gtk_label_new(label),FALSE,FALSE,0);
        gtk_container_add(GTK_CONTAINER(entry),row_box);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu),entry);
        char *id=g_strdup(*row);
        g_object_set_data_full(G_OBJECT(entry),"shortcut-id",id,g_free);
        g_signal_connect(entry,"activate",G_CALLBACK(launch),id);
    }
    if (menu) popup(menu,button);
}
#include "panel-status.h"
static gboolean desktop_glyph(GtkWidget *,cairo_t *,Panel *);
#include "panel-launcher.h"
static void reposition_popup(Panel *p,GtkWidget *popup,GtkWidget *button) {
    gtk_window_resize(GTK_WINDOW(popup),1,1);
    popup_position(p,GTK_WINDOW(popup),button);
}

static void place_popups(Panel *p) {
    // A menu hangs from a button that has just moved under it, and GTK places one only when it opens: it closes.
    GList *toplevels=gtk_window_list_toplevels();
    for (GList *l=toplevels;l;l=l->next)
        if (GTK_IS_MENU(l->data) && gtk_widget_get_visible(GTK_WIDGET(l->data))) gtk_menu_popdown(GTK_MENU(l->data));
    g_list_free(toplevels);
    if(p->volume_popup)status_fit(p,p->volume_popup);
    if(p->detail_popup)status_fit(p,p->detail_popup);
    if (p->quick) {
        size_controls(p);
        reposition_popup(p,p->quick,p->controls);
    }
    if (p->notification_popup) {
        size_notification_popup(p,p->bell,p->notification_popup);
        reposition_popup(p,p->notification_popup,p->bell);
    }
    if (p->launcher) {
        Launcher *l=g_object_get_data(G_OBJECT(p->launcher),"launcher");
        if (l && l->scroll) size_launcher(p,l->scroll);
        reposition_popup(p,p->launcher,p->main_button);
    }
}
static void bar_allocated(GtkWidget *bar,GtkAllocation *unused,Panel *p) {
    g_signal_handler_disconnect(bar,p->bar_handler);
    p->bar_handler=0;
    place_popups(p);
}
/* Every popup is placed once, from where the panel bar's ends are at that moment, and a screen change moves them: GDK
 * emits size-changed while it handles the root's ConfigureNotify, before GTK has re-allocated the bar, so at
 * that moment every button still sits at the old screen's edge. Placed there, the notification centre stayed at the
 * phone screen's right edge after the monitor came back (owner, round 118). The placement waits for the bar's next
 * allocation instead - it is the first moment its ends are where the new screen puts them. */
static void queue_popup_placement(Panel *p) {
    if (!p->bar_handler) p->bar_handler=g_signal_connect_after(p->bar,"size-allocate",G_CALLBACK(bar_allocated),p);
}

static void panel_screen_size(GdkScreen *screen,Panel *p) {
    if(p->volume_popup) gtk_widget_hide(p->volume_popup);
    if(p->detail_popup)gtk_widget_hide(p->detail_popup);
    queue_relayout(p);
    queue_wallpaper(p,FALSE);
    if(p->quick)gtk_widget_hide(p->quick);
    widgets_layout(p);
    if (p->settings) update_setting_values(p);  // the resolution shown is the screen's, not the last one's
    if (p->fullscreen_bar) {
        int width=MAX(100,136*p->scale/100);
        gtk_window_move(GTK_WINDOW(p->fullscreen_bar),(gdk_screen_get_width(screen)-width)/2,0);
    }
    queue_popup_placement(p);
    dock_layout(p);
}

static void activate_window(GtkWidget *i,WnckWindow *w) {
    WnckWorkspace *ws=wnck_window_get_workspace(w);
    if (ws) wnck_workspace_activate(ws,gtk_get_current_event_time());
    wnck_window_activate(w,gtk_get_current_event_time());
}
#include "panel-anchor.h"
#include "panel-tasks.h"
#include "panel-style.h"
static void style_desktop(Panel *p){apply_desktop_style(p,(p->flags&DESK_COMPACT)!=0);}
#include "panel-dpi.h"
static void pick_ime(GtkButton *button, gpointer unused) {
    char *data=NULL;
    if (!g_file_get_contents("run/ime-list",&data,NULL,NULL) || !*data) {
        g_free(data);
        action("ime-picker");
        return;
    }
    GtkWidget *menu=gtk_menu_new();
    char **lines=g_strsplit(data,"\n",-1);
    for (char **row=lines;*row;row++) {
        char **f=g_strsplit(*row,"\t",3);
        if (g_strv_length(f)==3 && strlen(f[0])==32) {
            char *op=g_strconcat("ime-set-",f[0],NULL);
            char *label=g_strconcat(!strcmp(f[1],"1")?"✓  ":"     ",f[2],NULL);
            command(menu,label,op);
            g_free(label);
            g_free(op);
        }
        g_strfreev(f);
    }
    g_strfreev(lines);
    g_free(data);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu),gtk_separator_menu_item_new());
    command(menu,T("系统输入法选项…"),"ime-picker");
    popup(menu,GTK_WIDGET(button));
}
static void refresh(Panel *p) {
    char *data=NULL;
    if (!g_file_get_contents("run/panel-state",&data,NULL,NULL)) return;
    char **fields=g_strsplit(data,"\n",12);
    if (g_strv_length(fields)>=5) {
        // The room the phone display's rounded corners need at each end of the panel (X pixels): how far the
        // icons stay inside, computed from the corners themselves on the phone's own screen
        if (g_strv_length(fields)>10) {
            int left=0,right=0;
            if(sscanf(fields[10],"%d %d %d %d %d",&left,&right,&p->year,&p->month,&p->day)!=5)
                p->year=p->month=p->day=0;
            if (left!=p->end_left || right!=p->end_right) {
                p->end_left=left; p->end_right=right;
                gtk_widget_set_margin_start(p->main_button,left);
                gtk_widget_set_margin_end(p->controls,right);
            }
        }
        const char *info=g_strv_length(fields)>10?strchr(fields[10],'\t'):NULL;
        if(info)info++;
        gboolean output_changed=g_strcmp0(info,p->output_info)!=0;
        if(output_changed){g_free(p->output_info);p->output_info=g_strdup(info);}
        const char *routes=g_strv_length(fields)>11 && *fields[11]?fields[11]:NULL;
        if(g_strcmp0(routes,p->routes)){
            g_free(p->routes);p->routes=g_strdup(routes);
            update_outputs(p);
        }
        int volume=0, maximum=0, fixed=0;
        int old_bars=p->wifi_bars;
        p->wifi_bars=-1;
        if (g_strv_length(fields)>8 && sscanf(fields[8],"%d %d %d %d",&p->wifi_bars,&volume,&maximum,&fixed)>=4) {
            if (gtk_adjustment_get_value(p->volume_level)!=volume ||
                gtk_adjustment_get_upper(p->volume_level)!=MAX(1,maximum)) {
                g_signal_handlers_block_by_func(p->volume_level,volume_changed,p);
                gtk_adjustment_configure(p->volume_level,volume,0,MAX(1,maximum),1,10,0);
                g_signal_handlers_unblock_by_func(p->volume_level,volume_changed,p);
            }
            gtk_widget_set_sensitive(p->volume,!fixed && maximum>0);
            if ((fixed || maximum<=0) && p->volume_popup) gtk_widget_hide(p->volume_popup);
        }
        int scale=atoi(fields[0]),render=atoi(fields[1]);
        gboolean settings_changed=output_changed || scale!=p->scale || render!=p->render || strcmp(fields[3],p->options)!=0;
        g_strlcpy(p->options,fields[3],sizeof(p->options));
        p->render=render;
        int seq=0;
        int lang=2, dark=0;
        p->rotation=-1;
        p->fps=0; // an older line has no limit field: Unlimited, not the previous screen's
        p->filter=1;
        p->clock_format=0;
        sscanf(fields[3],"%d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d",&p->mouse,&p->pad,&p->limit,&p->reverse,&p->remember,&p->opened,&seq,&p->language,&lang,&p->appearance,&dark,&p->padprofile,&p->rotation,&p->fps,&p->filter,&p->clock_format);
        gboolean language_changed=lang!=ui_language;
        gboolean palette_changed=dark!=p->dark;
        const char *wire=g_strv_length(fields)>7?fields[7]:"";
        gboolean colors_changed=read_system_palette(p,wire);
        ui_language=lang; p->dark=dark;
        gtk_widget_set_tooltip_text(p->volume,T("媒体音量"));
        atk_object_set_name(gtk_widget_get_accessible(p->volume),T("媒体音量"));
        gtk_widget_set_tooltip_text(p->status,T("日历"));
        gtk_widget_set_tooltip_text(p->clock,T("时钟"));
        const char *ime=g_strv_length(fields)>6?fields[6]:"";
        gchar *tip=g_strdup_printf("%s · %s",T("切换安卓输入法"),ime);
        g_object_set_data_full(G_OBJECT(p->ime_button),"input-name",g_strdup(ime),g_free);
        gtk_widget_set_tooltip_text(p->ime_button,tip);
        atk_object_set_name(gtk_widget_get_accessible(p->ime_button),tip);
        g_free(tip);
        if(seq!=p->return_sequence) {
            p->return_sequence=seq;
            WnckWindow *w=wnck_screen_get_active_window(p->screen);
            if(w && wnck_window_is_fullscreen(w)) wnck_window_set_fullscreen(w,FALSE);
        }
        g_strlcpy(p->profile,fields[4],sizeof(p->profile));
        if (!p->placed[0]) g_strlcpy(p->placed,p->profile,sizeof(p->placed));
        else if (strcmp(p->placed,p->profile)!=0) screen_changed(p);
        gchar **parts=g_strsplit(fields[2],"     ",3);
        if(g_strv_length(parts)==3) {
            gboolean redraw=palette_changed || colors_changed || scale!=p->scale;
            gboolean network_changed=old_bars!=p->wifi_bars || strcmp(p->network,parts[0])!=0;
            int old_battery=p->battery,old_charging=p->charging;
            g_strlcpy(p->network,parts[0],sizeof(p->network));
            p->battery=-1;p->charging=g_str_has_prefix(parts[1],"充电");
            const char *num=strchr(parts[1],' ');
            if(num) p->battery=atoi(num+1);
            char **when=g_strsplit(parts[2],"\t",2);
            gtk_label_set_text(GTK_LABEL(p->date_label),when[0]);
            gtk_label_set_text(GTK_LABEL(p->clock_label),when[1]?when[1]:"");
            atk_object_set_name(gtk_widget_get_accessible(p->status),when[0]);
            atk_object_set_name(gtk_widget_get_accessible(p->clock),when[1]?when[1]:T("时钟"));
            if(old_battery!=p->battery || redraw){
                char level[20];g_snprintf(level,sizeof level,"%d%%",p->battery);
                gtk_label_set_text(GTK_LABEL(p->percent),level);
                gtk_widget_set_visible(p->percent,(p->flags&DESK_BATTERY) && p->battery>=0);
            }
            g_strfreev(when);
            const char *summary=fields[5]?fields[5]:fields[2];
            gtk_widget_set_tooltip_text(p->network_button,summary);
            atk_object_set_name(gtk_widget_get_accessible(p->network_button),summary);
            const char *power=g_strv_length(fields)>9 ? fields[9] : parts[1];
            gtk_widget_set_tooltip_text(p->battery_button,power);
            atk_object_set_name(gtk_widget_get_accessible(p->battery_button),power);
            if(old_battery!=p->battery || old_charging!=p->charging)battery_changed(p);
            atk_object_set_name(gtk_widget_get_accessible(p->power_icon),power);
            if (redraw || network_changed) gtk_widget_queue_draw(p->network_icon);
            if (redraw || old_battery!=p->battery || old_charging!=p->charging) gtk_widget_queue_draw(p->power_icon);
        }
        g_strfreev(parts);
        gboolean scale_changed=scale!=p->scale;
        if ((scale_changed || palette_changed || language_changed) && (scale==100 || scale==125 || scale==150 || scale==175 || scale==200 || scale==250 || scale==300)) {
            if(p->scale!=scale || palette_changed || !p->dpi_owner)publish_desktop_settings(p,scale);
            p->scale=scale;
            int icon=(24*scale+50)/100;
            GtkWidget *art[]={p->ime_art,p->volume_art,p->network_icon,p->power_icon,
                              p->date_art,p->clock_art,p->bell_art,p->controls_art};
            int size=(20*scale+50)/100, inset=(5*scale+50)/100;
            for (guint i=0;i<G_N_ELEMENTS(art);i++)
                gtk_widget_set_size_request(art[i],size,size);
            gtk_widget_set_margin_start(p->power_icon,inset);
            gtk_widget_set_margin_end(p->power_icon,inset);
            gtk_box_set_spacing(GTK_BOX(p->status_strip),(3*scale+50)/100);
            gtk_widget_set_margin_start(p->date_label,(6*scale+50)/100);
            gtk_widget_set_margin_start(p->clock_label,(6*scale+50)/100);
            gtk_widget_set_size_request(p->logo,icon,icon);
            style_desktop(p);
            dock_layout(p);
            desktop_cursor(desktop_cursor_size(scale));
            schedule_tasks(p);
        }
        if(colors_changed && !scale_changed && !palette_changed && !language_changed)style_desktop(p);
        if(palette_changed && p->wall_auto)queue_wallpaper(p,TRUE);
        if(palette_changed){
            if(p->settings) gtk_window_set_icon_from_file(GTK_WINDOW(p->settings),settings_icon_path(p),NULL);
            if(p->launcher) update_launcher_gear(g_object_get_data(G_OBJECT(p->launcher),"launcher"));
        }
        // A new UI size: the launcher and the settings' contents were sized at the one they were made at (their icons,
        // side bar and spacing stayed small at 250%; only the CSS text followed). Made again, on the same page
        if(scale_changed && !language_changed && p->launcher) gtk_widget_destroy(p->launcher);
        if(language_changed || scale_changed){
            if(p->picker)gtk_widget_destroy(((WidgetPicker*)p->picker)->window);
            if(p->quick)gtk_widget_hide(p->quick);
            gtk_widget_set_tooltip_text(p->controls,T("控制中心"));
            atk_object_set_name(gtk_widget_get_accessible(p->controls),T("控制中心"));
            widgets_layout(p);
            if(p->volume_popup) gtk_widget_hide(p->volume_popup);
            if(p->detail_popup)gtk_widget_hide(p->detail_popup);
            if(p->mac_manager) {
                gtk_window_set_title(GTK_WINDOW(p->mac_manager),T("Mac 屏幕共享"));
                refresh_mac_settings(p);
            }
            gtk_widget_set_tooltip_text(p->main_button,T("应用"));
            gtk_widget_set_tooltip_text(p->bell,T("通知中心"));
            if(p->launcher) gtk_widget_hide(p->launcher);
            if(p->notification_popup) gtk_widget_hide(p->notification_popup);
            if(p->settings){
                gchar *id=g_strdup(gtk_stack_get_visible_child_name(GTK_STACK(p->stack)));
                GtkStack *sections=g_object_get_data(G_OBJECT(p->stack),"linux-pages");
                g_autofree char *section=g_strdup(gtk_stack_get_visible_child_name(sections));
                gtk_widget_destroy(gtk_bin_get_child(GTK_BIN(p->settings)));
                gtk_window_set_title(GTK_WINDOW(p->settings),T("全局设置"));
                settings_contents(p);
                sections=g_object_get_data(G_OBJECT(p->stack),"linux-pages");
                if(section)gtk_stack_set_visible_child_name(sections,section);
                gtk_stack_set_visible_child_name(GTK_STACK(p->stack),id);g_free(id);
            }
        }
        if(p->settings && settings_changed) {
            gtk_widget_set_visible(p->rotation_card,p->rotation>=0);
            update_setting_values(p);
        }
    }
    g_strfreev(fields); g_free(data);
}
static void state_changed(GFileMonitor *m,GFile *file,GFile *other,GFileMonitorEvent e,Panel *p) {
    char *name=g_file_get_basename(file);
    char *target=other?g_file_get_basename(other):NULL;
    if (!g_strcmp0(target,"widgets-status") || (!g_strcmp0(name,"widgets-status") && e==G_FILE_MONITOR_EVENT_MOVED_IN)) picker_status(p);
    if (!g_strcmp0(target,"widgets-ready") || (!g_strcmp0(name,"widgets-ready") && e==G_FILE_MONITOR_EVENT_MOVED_IN)) widgets_connect(p);
    if (!g_strcmp0(name,"trim-icons") || !g_strcmp0(target,"trim-icons")) trim_launcher_icons(p);
    if (g_strcmp0(name,"panel-state")==0 || g_strcmp0(target,"panel-state")==0) refresh(p);
    if (!g_strcmp0(name,"wallpaper-update") || !g_strcmp0(target,"wallpaper-update")) queue_wallpaper(p,TRUE);
    if (!g_strcmp0(name,"notify-state") || !g_strcmp0(target,"notify-state")) {
        int previous=p->notify_names;notification_refresh(p);
        if(p->settings)sync_access(p);
        if(p->settings && previous!=p->notify_names)update_setting_values(p);
    }
    if (p->mac_manager && (!g_strcmp0(name,"mac-hosts") || !g_strcmp0(target,"mac-hosts")))
        refresh_mac_settings(p);
    if(p->launcher && (!g_strcmp0(name,"apps.tsv") || !g_strcmp0(target,"apps.tsv"))) {
        Launcher *l=g_object_get_data(G_OBJECT(p->launcher),"launcher");
        if(load_apps(l)){
            gtk_widget_show_all(l->grid);
            filter_apps(NULL,l);
        }
    }
    if(p->launcher && (!g_strcmp0(name,"ubuntu-apps") || !g_strcmp0(target,"ubuntu-apps")))
        reload_linux_tiles(p);
    if(p->settings && (!g_strcmp0(name,"ubuntu-storage") || !g_strcmp0(target,"ubuntu-storage")))
        update_storage(p);
    if(p->settings && (!g_strcmp0(name,"ui-font") || !g_strcmp0(target,"ui-font")))
        update_ui_font(p);
    if (p->settings && (!g_strcmp0(name,"ubuntu-state") || !g_strcmp0(target,"ubuntu-state")))
        update_ubuntu_controls(p);
    if(p->settings && (!g_strcmp0(name,"ubuntu-driver") || !g_strcmp0(target,"ubuntu-driver")))
        load_driver(linux_controls(p));
    if(p->settings && (!g_strcmp0(name,"ubuntu-region") || !g_strcmp0(target,"ubuntu-region")))
        load_region(linux_controls(p));
    if(p->settings && (!g_strcmp0(name,"ubuntu-ssh") || !g_strcmp0(target,"ubuntu-ssh")))
        load_ssh(linux_controls(p));
    if(p->settings && (!g_strcmp0(name,"ubuntu-battery") || !g_strcmp0(target,"ubuntu-battery")))
        load_battery(linux_controls(p));
    g_free(name); g_free(target);
}
static void destroy(GtkWidget *dock,Panel *p) {
    remove_fullscreen_bar(p);
    if(p->quick)gtk_widget_destroy(p->quick);
    if(p->picker)gtk_widget_destroy(((WidgetPicker*)p->picker)->window);
    widgets_close(p);
    g_free(p->routes);g_free(p->output_info);
    if (p->volume_popup) gtk_widget_destroy(p->volume_popup);
    if(p->detail_popup)gtk_widget_destroy(p->detail_popup);
    g_object_unref(p->volume_level);
    if(p->launcher) gtk_widget_hide(p->launcher);
    if(p->notification_popup) gtk_widget_destroy(p->notification_popup);
    if(p->notify_expanded) g_hash_table_unref(p->notify_expanded);
    if(p->settings) gtk_widget_destroy(p->settings);
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    g_signal_handlers_disconnect_by_data(gdk_screen_get_default(),p);
    if(p->dpi_owner)XDestroyWindow(d,p->dpi_owner);
    if (p->wallpaper_timer) g_source_remove(p->wallpaper_timer);
    cancel_wallpaper(p);
    Pixmap wallpaper=p->wallpaper;
    if(wallpaper) { XDeleteProperty(d,DefaultRootWindow(d),XInternAtom(d,"_XROOTPMAP_ID",False));XFreePixmap(d,wallpaper); }
    if(p->cursor_event) gdk_window_remove_filter(NULL,cursor_event,p);
    if (p->click_watch) g_source_remove(p->click_watch);
    if (p->click_display) XCloseDisplay(p->click_display);
    gdk_window_remove_filter(NULL,anchor_event,p);
    if (p->anchor_idle) g_source_remove(p->anchor_idle);
    if (p->tasks_idle) g_source_remove(p->tasks_idle);
    cancel_timer(&p->starting_timer);
    for (GList *l=wnck_screen_get_windows(p->screen);l;l=l->next)
        g_signal_handlers_disconnect_by_data(l->data,p);
    if(p->mac_manager)gtk_widget_destroy(p->mac_manager);
    stop_tracking(p);
    g_signal_handlers_disconnect_by_data(p->screen,p);
    g_clear_object(&p->monitor);
    gtk_style_context_remove_provider_for_screen(gdk_screen_get_default(),GTK_STYLE_PROVIDER(p->css));
    g_object_unref(p->css); g_free(p);
}
static Panel *construct(GtkWidget *dock) {
    Panel *p=g_new0(Panel,1);
    load_desktop_options(p);
    p->battery=-1;
    p->hold=-1; // unknown: the first check tells xdesx either way (a restarted panel must clear a stale hold)
    GtkWidget *bar=p->bar=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4);
    gtk_widget_set_name(bar,"xdesx-bar");
    GtkWidget *main=p->main_button=gtk_button_new();
    g_object_set_data(G_OBJECT(main),"desktop-panel",p);
    gtk_widget_set_focus_on_click(main,FALSE);
    p->logo=gtk_drawing_area_new();
    g_signal_connect(p->logo,"draw",G_CALLBACK(draw_logo),p);gtk_container_add(GTK_CONTAINER(main),p->logo);
    gtk_widget_set_tooltip_text(main,T("xdesx 菜单"));
    p->network_icon=gtk_drawing_area_new();g_signal_connect(p->network_icon,"draw",G_CALLBACK(draw_status),p);
    p->power_icon=gtk_drawing_area_new();g_signal_connect(p->power_icon,"draw",G_CALLBACK(draw_status),p);
    p->network_button=gtk_button_new();
    gtk_widget_set_focus_on_click(p->network_button,FALSE);
    gtk_container_add(GTK_CONTAINER(p->network_button),p->network_icon);
    g_signal_connect(p->network_button,"clicked",G_CALLBACK(status_clicked),"wifi-details");
    p->status=panel_icon_button(p,&p->date_art,&p->date_label);
    p->clock=panel_icon_button(p,&p->clock_art,&p->clock_label);
    p->volume=panel_icon_button(p,&p->volume_art,NULL);
    g_signal_connect(p->status,"clicked",G_CALLBACK(show_calendar),p);
    g_signal_connect(p->clock,"clicked",G_CALLBACK(open_shortcut),"run/clock-apps");
    p->volume_level=g_object_ref_sink(gtk_adjustment_new(0,0,100,1,10,0));
    g_signal_connect(p->volume_level,"value-changed",G_CALLBACK(volume_changed),p);
    g_signal_connect(p->volume,"clicked",G_CALLBACK(show_volume),p);
    gtk_box_pack_start(GTK_BOX(bar),main,FALSE,FALSE,0);
    p->separator=gtk_separator_new(GTK_ORIENTATION_VERTICAL);gtk_widget_set_valign(p->separator,GTK_ALIGN_CENTER);gtk_widget_set_size_request(p->separator,1,18);gtk_box_pack_start(GTK_BOX(bar),p->separator,FALSE,FALSE,0);
    p->tasks=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,3);
    p->task_scroll=gtk_scrolled_window_new(NULL,NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(p->task_scroll),GTK_POLICY_EXTERNAL,GTK_POLICY_NEVER);
    p->starting=gtk_label_new(NULL);
    gtk_label_set_max_width_chars(GTK_LABEL(p->starting),24);
    gtk_label_set_ellipsize(GTK_LABEL(p->starting),PANGO_ELLIPSIZE_END);
    GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
    gtk_box_pack_start(GTK_BOX(row),p->tasks,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(row),p->starting,FALSE,FALSE,0);
    gtk_container_add(GTK_CONTAINER(p->task_scroll),row);
    gtk_box_pack_start(GTK_BOX(bar),p->task_scroll,TRUE,TRUE,0);
    g_signal_connect(p->task_scroll,"scroll-event",G_CALLBACK(scroll_tasks),NULL);
    GtkWidget *bell=p->bell=gtk_button_new();p->bell_art=gtk_drawing_area_new();
    gtk_widget_set_focus_on_click(bell,FALSE);
    gtk_widget_set_tooltip_text(bell,T("通知中心"));gtk_container_add(GTK_CONTAINER(bell),p->bell_art);
    p->status_strip=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,0);
    gtk_widget_set_name(p->status_strip,"xdesx-status-strip");
    gtk_box_pack_end(GTK_BOX(bar),p->status_strip,FALSE,FALSE,0);
    p->ime_button=gtk_button_new();
    p->ime_art=gtk_drawing_area_new();
    gtk_container_add(GTK_CONTAINER(p->ime_button),p->ime_art);
    g_signal_connect(p->ime_art,"draw",G_CALLBACK(draw_keyboard),p);
    gtk_widget_set_focus_on_click(p->ime_button,FALSE);
    p->controls=gtk_button_new();
    p->controls_art=gtk_drawing_area_new();
    gtk_container_add(GTK_CONTAINER(p->controls),p->controls_art);
    gtk_widget_set_focus_on_click(p->controls,FALSE);
    gtk_widget_set_tooltip_text(p->controls,T("控制中心"));
    atk_object_set_name(gtk_widget_get_accessible(p->controls),T("控制中心"));
    g_signal_connect(p->controls_art,"draw",G_CALLBACK(draw_controls),p);
    g_signal_connect(p->controls,"clicked",G_CALLBACK(show_controls),p);
    p->percent=gtk_label_new("");
    gtk_widget_set_no_show_all(p->percent,TRUE);
    p->battery_button=gtk_button_new();
    GtkWidget *level=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,3);
    gtk_container_add(GTK_CONTAINER(level),p->power_icon);
    gtk_container_add(GTK_CONTAINER(level),p->percent);
    gtk_container_add(GTK_CONTAINER(p->battery_button),level);
    gtk_widget_set_focus_on_click(p->battery_button,FALSE);
    g_signal_connect(p->battery_button,"clicked",G_CALLBACK(show_battery),p);
    GtkWidget *items[]={p->ime_button,p->network_button,p->volume,p->battery_button,bell,p->status,p->clock,p->controls};
    for (guint i=0;i<G_N_ELEMENTS(items);i++)
        gtk_box_pack_start(GTK_BOX(p->status_strip),items[i],FALSE,FALSE,0);
    g_signal_connect(p->ime_button,"clicked",G_CALLBACK(pick_ime),NULL);
    g_signal_connect(p->bell_art,"draw",G_CALLBACK(bell_draw),p);
    g_signal_connect(bell,"clicked",G_CALLBACK(show_notifications),p);
    gtk_container_add(GTK_CONTAINER(dock),bar);

    action("linux-warm"); // X is up: xdesx starts Ubuntu's base session now, ready before the first program
    // Window icons from the largest size apps offer, scaled down to the task button: libwnck's default 32 px was
    // scaled to the button blurred, and squashed when not square
    wnck_set_default_icon_size(96);
    p->screen=wnck_screen_get_default(); wnck_screen_force_update(p->screen);
    p->accessible_anchor_atom=XInternAtom(GDK_DISPLAY_XDISPLAY(gdk_display_get_default()),"_XDESX_ACCESSIBLE_INSERTION_RECT",False);
    p->anchor_atom=XInternAtom(GDK_DISPLAY_XDISPLAY(gdk_display_get_default()),"_XDESX_INSERTION_RECT",False);
    watch_anchor_clicks(p);
    gdk_window_add_filter(NULL,anchor_event,p);
    queue_anchor(p);
    wm_guard();close_guard();gdk_window_add_filter(NULL,panel_request,main);
    g_signal_connect(p->screen,"active-window-changed",G_CALLBACK(active_task_changed),p);
    g_signal_connect(p->screen,"window-opened",G_CALLBACK(watch_task),p);
    g_signal_connect(p->screen,"window-opened",G_CALLBACK(task_opened),p);
    g_signal_connect(p->screen,"window-closed",G_CALLBACK(task_list_changed),p);
    g_signal_connect(main,"clicked",G_CALLBACK(main_menu),p);
    for (GList *l=wnck_screen_get_windows(p->screen);l;l=l->next) watch_task(p->screen,l->data,p);
    p->css=gtk_css_provider_new();
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),GTK_STYLE_PROVIDER(p->css),GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    GFile *file=g_file_new_for_path("run");
    p->monitor=g_file_monitor_directory(file,G_FILE_MONITOR_WATCH_MOVES,NULL,NULL);
    if (p->monitor) g_signal_connect(p->monitor,"changed",G_CALLBACK(state_changed),p);
    g_object_unref(file);
    refresh(p);notification_refresh(p);
    g_signal_connect(p->screen,"window-opened",G_CALLBACK(watch_window),p);
    for(GList *l=wnck_screen_get_windows(p->screen);l;l=l->next) watch_window(p->screen,l->data,p);
    start_wallpaper(dock,p);watch_cursor(p);
    widgets_connect(p);
    p->screen_w=gdk_screen_get_width(gdk_screen_get_default());
    p->screen_h=gdk_screen_get_height(gdk_screen_get_default());
    g_signal_connect(gdk_screen_get_default(),"size-changed",G_CALLBACK(panel_screen_size),p);
    // A monitor swapped for one of the same size changes no screen size, and the desktop can move without one
    g_signal_connect(gdk_screen_get_default(),"monitors-changed",G_CALLBACK(panel_screen_size),p);
    gtk_widget_show_all(bar);
    gtk_widget_set_no_show_all(p->task_scroll,TRUE);
    gtk_widget_hide(p->starting);
    gtk_widget_set_no_show_all(p->separator,TRUE);
    schedule_tasks(p);
    g_signal_connect(dock,"destroy",G_CALLBACK(destroy),p);
    gtk_widget_realize(dock);
    dock_layout(p);
    return p;
}
#ifndef XDESX_PANEL_TEST
#include "panel-keep.h"
int main(int argc,char **argv) {
    keep_panel();
    gtk_init(&argc,&argv);
    // Keep popup mapping immediate without changing GTK preferences in other processes.
    g_object_set(gtk_settings_get_default(),"gtk-enable-animations",FALSE,NULL);
    GtkWidget *dock=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_name(dock,"xdesx-panel");
    gtk_window_set_title(GTK_WINDOW(dock),"xdesx-panel");
    gtk_window_set_decorated(GTK_WINDOW(dock),FALSE);
    gtk_window_set_type_hint(GTK_WINDOW(dock),GDK_WINDOW_TYPE_HINT_DOCK);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(dock),TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(dock),TRUE);
    gtk_window_set_accept_focus(GTK_WINDOW(dock),FALSE);
    gtk_window_stick(GTK_WINDOW(dock));
    construct(dock);
    g_signal_connect(dock,"destroy",G_CALLBACK(gtk_main_quit),NULL);
    gtk_widget_show(dock);
    if(g_strcmp0(g_getenv("XDESX_WM_TRACE"),"1")==0)
        g_printerr("desktop trace: panel_loop_ms=%" G_GINT64_FORMAT "\n",g_get_monotonic_time()/1000);
    watch_hang(); // not before: a slow first start is no hang
    gtk_main();
    return 0;
}
#endif
