/* Run under an isolated Xvfb with a window manager. Host GTK build:
 * cc -O2 -Itools/xdesx/wm tools/xdesx/test-panel-updates.c -lm \
 *    $(pkg-config --cflags --libs gtk+-3.0 libwnck-3.0 x11 xi xfixes xcursor)
 */
#define XDESX_PANEL_TEST
#include <gtk/gtk.h>
#include <glib/gstdio.h>
// Supply the popup host without requiring a running xdesx-panel.
#include "../../lorie-app/src/main/assets/xdesx/panel.c"

static void settle(void) {
    gint64 until=g_get_monotonic_time()+120000;
    do {
        while(g_main_context_iteration(NULL,FALSE)) {}
        g_usleep(1000);
    } while(g_get_monotonic_time()<until);
}
static GtkWidget *tile_at(Launcher *l,int index) {
    return gtk_bin_get_child(GTK_BIN(gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(l->grid),index)));
}
static void check_late_catalog(Panel *p) {
    // Listen before opening just as the real dock does. Linux is already ready.
    g_assert_true(g_file_set_contents("run/ubuntu-apps","Editor\tfirst\n",-1,NULL));
    g_autoptr(GFile) dir=g_file_new_for_path("run");
    g_autoptr(GFileMonitor) monitor=g_file_monitor_directory(dir,G_FILE_MONITOR_WATCH_MOVES,NULL,NULL);
    g_assert_nonnull(monitor);
    g_signal_connect(monitor,"changed",G_CALLBACK(state_changed),p);
    main_menu(p->main_button,p);
    Launcher *l=g_object_get_data(G_OBJECT(p->launcher),"launcher");
    g_assert_null(gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(l->grid),1));
    GtkWidget *linux_tile=tile_at(l,0);
    g_assert_cmpstr(g_object_get_data(G_OBJECT(linux_tile),"app-id"),==,"linux-first");

    l->tab=1;
    gtk_entry_set_text(GTK_ENTRY(l->search),"editor");
    filter_apps(NULL,l);
    // Duplicate labels across categories catch accidental loss of the active tab.
    const char *apps="1\tEditor\t\tandroid\tapp/Editor\n2\tOther\t\tandroid\tapp/Other\n3\tMac\t\tmac\tmac\n";
    g_assert_true(g_file_set_contents("run/apps.tmp",apps,-1,NULL));
    g_assert_cmpint(g_rename("run/apps.tmp","run/apps.tsv"),==,0);
    for(int i=0;i<20 && !gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(l->grid),3);i++) settle();
    g_assert_nonnull(gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(l->grid),3));
    GtkWidget *editor=tile_at(l,0);
    g_assert_cmpstr(g_object_get_data(G_OBJECT(editor),"app-id"),==,"1");
    g_assert_cmpstr(g_object_get_data(G_OBJECT(tile_at(l,2)),"app-id"),==,"mac-manager");
    g_assert_true(tile_at(l,3)==linux_tile);
    g_assert_cmpstr(gtk_entry_get_text(GTK_ENTRY(l->search)),==,"editor");
    g_assert_cmpint(l->tab,==,1);
    g_assert_true(gtk_widget_get_child_visible(gtk_widget_get_parent(editor)));
    for(int i=1;i<=3;i++)
        g_assert_false(gtk_widget_get_child_visible(gtk_widget_get_parent(tile_at(l,i))));
    g_autoptr(GFile) catalog=g_file_get_child(dir,"apps.tsv");
    state_changed(monitor,catalog,NULL,G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT,p);
    state_changed(monitor,catalog,NULL,G_FILE_MONITOR_EVENT_CHANGED,p);
    // A catalog reload rebuilds Android tiles. Only a Linux-only refresh preserves their identity.
    editor=tile_at(l,0);
    g_assert_cmpstr(g_object_get_data(G_OBJECT(editor),"app-id"),==,"1");
    g_assert_true(gtk_widget_get_child_visible(gtk_widget_get_parent(editor)));
    g_assert_true(tile_at(l,3)==linux_tile);
    g_assert_cmpstr(gtk_entry_get_text(GTK_ENTRY(l->search)),==,"editor");
    g_assert_cmpint(l->tab,==,1);
    g_assert_null(gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(l->grid),4));

    g_assert_true(g_file_set_contents("run/ubuntu.tmp","Calculator\tsecond\n",-1,NULL));
    g_assert_cmpint(g_rename("run/ubuntu.tmp","run/ubuntu-apps"),==,0);
    for(int i=0;i<20;i++){
        settle();
        if(!g_strcmp0(g_object_get_data(G_OBJECT(tile_at(l,3)),"app-id"),"linux-second"))break;
    }
    g_assert_cmpstr(g_object_get_data(G_OBJECT(tile_at(l,3)),"app-id"),==,"linux-second");
    g_assert_true(tile_at(l,0)==editor);
    g_assert_null(gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(l->grid),4));
    gtk_widget_destroy(p->launcher);
    g_assert_cmpint(g_remove("run/ubuntu-apps"),==,0);
    g_assert_cmpint(g_remove("run/apps.tsv"),==,0);
    puts("PASS atomic late catalog, active query and tab, duplicate notifications, Linux update");
}
static void check_launcher(Panel *p) {
    g_autofree gchar *dir=g_dir_make_tmp("panel-test-XXXXXX",NULL);
    g_assert_nonnull(dir);
    g_assert_cmpint(g_chdir(dir),==,0);
    g_assert_cmpint(g_mkdir("run",0700),==,0);
    check_late_catalog(p);
    g_autofree gchar *path=g_build_filename(dir,"icon.png",NULL);
    GdkPixbuf *png=gdk_pixbuf_new(GDK_COLORSPACE_RGB,TRUE,8,64,64);
    gdk_pixbuf_fill(png,0xff0000ff);
    g_assert_true(gdk_pixbuf_save(png,path,"png",NULL,NULL));
    GString *tsv=g_string_new(NULL);
    for(int i=0;i<100;i++)
        g_string_append_printf(tsv,"%d\tExample %d\t%s\tandroid\tapp%d/Main\n",i,i,path,i);
    g_assert_true(g_file_set_contents("run/apps.tsv",tsv->str,-1,NULL));
    g_string_free(tsv,TRUE);
    main_menu(p->main_button,p);
    Launcher *l=g_object_get_data(G_OBJECT(p->launcher),"launcher");
    settle();
    GtkWidget *first=tile_at(l,0), *last=tile_at(l,99);
    g_assert_null(g_object_get_data(G_OBJECT(first),"icon-path"));
    g_assert_nonnull(g_object_get_data(G_OBJECT(last),"icon-path"));
    GtkImage *picture=g_object_get_data(G_OBJECT(first),"picture");
    GdkPixbuf *cached=launcher_icon(p,path,50);
    g_assert_true(cached==gtk_image_get_pixbuf(picture));
    GFile *trim=g_file_new_for_path("run/trim-icons");
    state_changed(NULL,trim,NULL,G_FILE_MONITOR_EVENT_CREATED,p);
    state_changed(NULL,trim,NULL,G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED,p);
    g_object_unref(trim);
    g_assert_null(g_object_get_data(G_OBJECT(p->main_button),"launcher-icons"));
    g_assert_true(cached==gtk_image_get_pixbuf(picture));
    GdkPixbuf *refilled=launcher_icon(p,path,50);
    g_assert_nonnull(refilled);
    g_assert_true(refilled!=cached);
    g_object_unref(refilled);
    gtk_entry_set_text(GTK_ENTRY(l->search),"EXAMPLE 99");
    filter_apps(NULL,l);
    settle();
    g_assert_false(gtk_widget_get_child_visible(gtk_widget_get_parent(first)));
    g_assert_true(gtk_widget_get_child_visible(gtk_widget_get_parent(last)));
    g_assert_null(g_object_get_data(G_OBJECT(last),"icon-path"));
    gtk_entry_set_text(GTK_ENTRY(l->search),"EXAMPLE 88");
    filter_apps(NULL,l);
    settle();
    g_assert_null(g_object_get_data(G_OBJECT(tile_at(l,88)),"icon-path"));
    gtk_entry_set_text(GTK_ENTRY(l->search),"");
    filter_apps(NULL,l);
    settle();
    GtkAdjustment *adj=gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(l->scroll));
    gtk_adjustment_set_value(adj,gtk_adjustment_get_upper(adj)/2);
    settle();
    g_assert_null(g_object_get_data(G_OBJECT(tile_at(l,50)),"icon-path"));
    gtk_widget_hide(p->launcher);
    settle();
    g_assert_null(p->launcher);
    // Replace a Linux icon without changing its path. Verify DPI and deletion too.
    gdk_pixbuf_fill(png,0x0000ffff);
    g_assert_true(gdk_pixbuf_save(png,path,"png",NULL,NULL));
    GdkPixbuf *fresh=launcher_icon(p,path,50);
    g_assert_true(fresh!=cached);
    g_assert_cmpint(gdk_pixbuf_get_pixels(fresh)[2],==,255);
    g_object_unref(fresh);
    g_object_unref(cached);
    fresh=launcher_icon(p,path,80);
    g_assert_cmpint(gdk_pixbuf_get_width(fresh),==,80);
    g_object_unref(fresh);
    for(int i=0;i<10;i++){
        main_menu(p->main_button,p);
        l=g_object_get_data(G_OBJECT(p->launcher),"launcher");
        guint pending=l->icons_idle;
        g_assert_cmpuint(pending,>,0);
        reload_linux_tiles(p);
        gtk_widget_destroy(p->launcher);
        g_assert_null(g_main_context_find_source_by_id(NULL,pending));
    }
    settle();
    g_object_unref(png);
    g_assert_cmpint(g_remove(path),==,0);
    g_assert_null(launcher_icon(p,path,80));
    g_assert_cmpint(g_remove("run/apps.tsv"),==,0);
    g_assert_cmpint(g_rmdir("run"),==,0);
    g_assert_cmpint(g_chdir(".."),==,0);
    g_assert_cmpint(g_rmdir(dir),==,0);
}
static GtkWidget *only_button(Panel *p) {
    GList *rows=gtk_container_get_children(GTK_CONTAINER(p->tasks));
    g_assert_cmpuint(g_list_length(rows),==,1);
    GtkWidget *btn=rows->data;
    g_list_free(rows);
    return btn;
}
static void check_tasks(Panel *p) {
    p->screen=wnck_screen_get_default();
    p->starting=g_object_ref_sink(gtk_label_new(NULL));
    p->tasks=g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_HORIZONTAL,3));
    p->task_scroll=g_object_ref_sink(gtk_scrolled_window_new(NULL,NULL));
    p->separator=g_object_ref_sink(gtk_separator_new(GTK_ORIENTATION_VERTICAL));
    GtkWidget *w=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(w),"One");
    gtk_widget_show(w);
    settle();
    wnck_screen_force_update(p->screen);
    WnckWindow *window=wnck_window_get(GDK_WINDOW_XID(gtk_widget_get_window(w)));
    g_assert_nonnull(window);
    watch_task(p->screen,window,p);
    settle();
    GtkWidget *btn=g_object_ref(only_button(p));
    GtkImage *picture=g_object_get_data(G_OBJECT(btn),"image");
    GdkPixbuf *icon=g_object_ref(gtk_image_get_pixbuf(picture));
    gtk_window_set_title(GTK_WINDOW(w),"Two");
    settle();
    g_assert_true(btn==only_button(p));
    g_assert_true(gtk_image_get_pixbuf(picture)==icon);
    g_assert_cmpstr(g_object_get_data(G_OBJECT(btn),"task-title"),==,"Two");
    g_assert_true(gtk_widget_get_has_tooltip(btn));
    g_assert_true(gtk_bin_get_child(GTK_BIN(btn))==GTK_WIDGET(picture));
    g_assert_cmpstr(atk_object_get_name(gtk_widget_get_accessible(btn)),==,"Two");
    for(guint n=2;n<=11;++n) {
        GtkWidget *face=g_object_ref_sink(task_face(gtk_image_new(),n,p->scale));
        GList *children=gtk_container_get_children(GTK_CONTAINER(face));
        GtkWidget *badge=g_list_last(children)->data;
        g_assert_true(gtk_overlay_get_overlay_pass_through(GTK_OVERLAY(face),badge));
        g_assert_cmpstr(gtk_widget_get_name(badge),==,n<10?"task-count":"task-dot");
        const char *label=gtk_label_get_text(GTK_LABEL(badge));
        if(n<10)g_assert_cmpint(label[0],==,'0'+n);
        else g_assert_cmpstr(label,==,"");
        g_list_free(children);
        gtk_widget_destroy(face);
        g_object_unref(face);
    }
    GtkTooltip *tip=g_object_new(GTK_TYPE_TOOLTIP,NULL);
    gboolean handled=FALSE;
    g_signal_emit_by_name(btn,"query-tooltip",0,0,FALSE,tip,&handled);
    g_assert_true(handled);
    g_object_unref(tip);
    task_icon_changed(window,p);
    guint pending=p->tasks_idle;
    task_icon_changed(window,p);
    g_assert_cmpuint(p->tasks_idle,==,pending);
    settle();
    g_assert_true(btn==only_button(p));
    g_assert_true(gtk_image_get_pixbuf(picture)!=icon);
    g_object_unref(icon);
    task_name_changed(window,p);
    schedule_tasks(p);
    settle();
    g_assert_true(btn!=only_button(p));
    g_signal_handlers_disconnect_by_data(window,p);
    g_object_unref(btn);
    // Keep a button alive past the X window to catch delayed references.
    GtkWidget *closing=g_object_ref(only_button(p));
    GPtrArray *members=g_object_get_data(G_OBJECT(closing),"windows");
    gulong closed=g_signal_connect(p->screen,"window-closed",G_CALLBACK(task_list_changed),p);
    g_object_add_weak_pointer(G_OBJECT(window),(gpointer *)&window);
    gtk_widget_destroy(w);
    settle();
    wnck_screen_force_update(p->screen);
    settle();
    g_assert_cmpuint(members->len,==,0);
    g_assert_null(window);
    g_signal_handler_disconnect(p->screen,closed);
    g_object_unref(closing);
    puts("PASS window lifetime independent of retained task button");
    g_object_unref(p->starting);
    g_object_unref(p->tasks);
    g_object_unref(p->task_scroll);
    g_object_unref(p->separator);
}
int main(int argc,char **argv) {
    g_unsetenv("XDESK_MENU");
    gtk_init(&argc,&argv);
    Panel p={.scale=125,.main_button=g_object_ref_sink(gtk_button_new())};
    GtkWidget *dock=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    // The test host must stay out of the task list just like the real dock.
    gtk_window_set_type_hint(GTK_WINDOW(dock),GDK_WINDOW_TYPE_HINT_DOCK);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(dock),TRUE);
    gtk_container_add(GTK_CONTAINER(dock),p.main_button);
    gtk_widget_show_all(dock);
    check_launcher(&p);
    check_tasks(&p);
    gtk_widget_destroy(dock);
    g_object_unref(p.main_button);
    puts("PASS launcher viewport, search, scroll, icon replacement, DPI, pending close, task title and icon");
    return 0;
}
