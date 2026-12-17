/* Run under an isolated Xvfb with a window manager. Host GTK build:
 * cc -O2 -Itools/xdesx/xfwm tools/xdesx/test-panel-updates.c -lm \
 *    $(pkg-config --cflags --libs gtk+-3.0 libwnck-3.0 libxfconf-0 x11 xi xfixes xcursor)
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
static void check_launcher(Panel *p) {
    g_autofree gchar *dir=g_dir_make_tmp("panel-test-XXXXXX",NULL);
    g_assert_nonnull(dir);
    g_assert_cmpint(g_chdir(dir),==,0);
    g_autofree gchar *path=g_build_filename(dir,"icon.png",NULL);
    GdkPixbuf *png=gdk_pixbuf_new(GDK_COLORSPACE_RGB,TRUE,8,64,64);
    gdk_pixbuf_fill(png,0xff0000ff);
    g_assert_true(gdk_pixbuf_save(png,path,"png",NULL,NULL));
    GString *tsv=g_string_new(NULL);
    for(int i=0;i<100;i++)
        g_string_append_printf(tsv,"%d\tExample %d\t%s\tandroid\tapp%d/Main\n",i,i,path,i);
    g_assert_true(g_file_set_contents("apps.tsv",tsv->str,-1,NULL));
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
    g_assert_cmpint(g_remove("apps.tsv"),==,0);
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
    g_assert_cmpstr(gtk_label_get_text(g_object_get_data(G_OBJECT(btn),"label")),==,"Two");
    g_assert_true(gtk_widget_get_has_tooltip(btn));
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
    gtk_widget_destroy(w);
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
