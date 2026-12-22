/* Exercise the panel publisher and a live GTK application in an isolated X11 session. */
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <X11/Xatom.h>
#include <string.h>
#include <stdlib.h>

typedef struct { gboolean dark; Window dpi_owner; guint32 dpi_serial; } Panel;
#include "../../lorie-app/src/main/assets/xdesx/panel-dpi.h"

int main(int argc,char **argv) {
    gtk_init(&argc,&argv);
    GtkSettings *settings=gtk_settings_get_default();
    Panel panel={0};
    GSettings *guest=g_settings_new("org.gnome.desktop.interface");
    const int scales[]={100,125,150,175,200,250,300,133,100};
    for(guint i=0;i<G_N_ELEMENTS(scales);++i) {
        panel.dark=(i%2)==0;
        int scale=scales[i], pixels=(24*scale+50)/100;
        publish_desktop_settings(&panel,scale);
        gint64 until=g_get_monotonic_time()+5*G_TIME_SPAN_SECOND;
        gboolean matched=FALSE;
        while(!matched && g_get_monotonic_time()<until) {
            while(g_main_context_iteration(NULL,FALSE)) {}
            gchar *theme=NULL,*scheme=g_settings_get_string(guest,"color-scheme");
            gint dpi=0, cursor=0;
            gchar *cursor_theme=NULL;
            g_object_get(settings,"gtk-theme-name",&theme,"gtk-xft-dpi",&dpi,
                    "gtk-cursor-theme-name",&cursor_theme,"gtk-cursor-theme-size",&cursor,NULL);
            int window_scale=gdk_window_get_scale_factor(gdk_get_default_root_window());
            matched=!g_strcmp0(theme,panel.dark?"Adwaita-dark":"Adwaita") &&
                    !g_strcmp0(scheme,panel.dark?"prefer-dark":"prefer-light") && dpi==((96*scale+50)/100)*1024/window_scale &&
                    !g_strcmp0(cursor_theme,"Xdesx") && cursor==pixels;
            if (!matched && g_get_monotonic_time()+20000>=until)
                g_printerr("Observed theme=%s scheme=%s dpi=%d cursor=%s/%d\n",theme,scheme,dpi,cursor_theme,cursor);
            g_free(theme);g_free(scheme);g_free(cursor_theme);
            if(!matched) g_usleep(10000);
        }
        if(!matched){g_printerr("Appearance mismatch on transition %u\n",i);return 1;}
        // New X11 clients read the root resources when opening their connection.
        Display *fresh=XOpenDisplay(NULL);
        if (!fresh) return 1;
        const char *size=XGetDefault(fresh,"Xcursor","size");
        gboolean ok=size && atoi(size)==pixels && !g_strcmp0(XGetDefault(fresh,"Xcursor","theme"),"Xdesx");
        XCloseDisplay(fresh);
        if (!ok) {g_printerr("Xcursor defaults mismatch at %d%%\n",scale);return 1;}
    }
    return 0;
}
