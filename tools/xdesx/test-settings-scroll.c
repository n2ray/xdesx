#include <gtk/gtk.h>
#include "../../lorie-app/src/main/assets/xdesx/panel-combo.h"
typedef struct { gboolean dark; int scale; GtkCssProvider *css; char palette[55]; } Panel;
#include "../../lorie-app/src/main/assets/xdesx/panel-style.h"

static gboolean page_scroll(GtkWidget *page,GdkEventScroll *event,gpointer data) {
    (*(int*)data)++;
    return TRUE;
}

int main(int argc,char **argv) {
    gtk_init(&argc,&argv);
    Panel panel={FALSE,133,gtk_css_provider_new(),""};
    apply_desktop_style(&panel,FALSE);
    g_assert_false(read_system_palette(&panel,"broken"));
    g_assert_true(read_system_palette(&panel,"1213181a1b201e1f25e2e2e9c5c6d044464fb0c6ff2f4578d9e2ff"));
    g_assert_false(read_system_palette(&panel,panel.palette));
    panel.dark=TRUE;
    apply_desktop_style(&panel,TRUE);
    g_object_unref(panel.css);
    GtkWidget *window=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWidget *page=gtk_scrolled_window_new(NULL,NULL);
    GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
    gtk_container_add(GTK_CONTAINER(window),page);
    gtk_container_add(GTK_CONTAINER(page),box);
    int received=0;
    g_signal_connect(page,"scroll-event",G_CALLBACK(page_scroll),&received);
    for(int editable=0;editable<=1;editable++){
        GtkWidget *combo=settings_combo(editable?gtk_combo_box_text_new_with_entry():gtk_combo_box_text_new());
        for(int i=0;i<3;i++)gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo),"option");
        gtk_combo_box_set_active(GTK_COMBO_BOX(combo),1);
        gtk_box_pack_start(GTK_BOX(box),combo,FALSE,FALSE,0);
        gtk_widget_show_all(window);
        GdkEvent *event=gdk_event_new(GDK_SCROLL);
        event->scroll.window=g_object_ref(gtk_widget_get_window(combo));
        for(int i=0;i<3;i++){
            event->scroll.direction=i==2?GDK_SCROLL_SMOOTH:i?GDK_SCROLL_UP:GDK_SCROLL_DOWN;
            event->scroll.delta_y=i==2?0.5:0;
            gtk_widget_event(combo,event);
            g_assert_cmpint(gtk_combo_box_get_active(GTK_COMBO_BOX(combo)),==,1);
        }
        gdk_event_free(event);
    }
    g_assert_cmpint(received,==,6);
    gtk_widget_destroy(window);
    return 0;
}
