#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>

static Display *d;
static Window root;
static unsigned red = 0xc74738, blue = 0x26569e, green = 0x16a677, gold = 0xffc457;
static unsigned paint_count;
static gboolean draw(GtkWidget *widget, cairo_t *cr, gpointer payload) {
    (void)widget;
    unsigned px = *(unsigned *)payload;
    cairo_set_source_rgb(cr, ((px>>16)&255) / 255., ((px>>8)&255) / 255., (px&255) / 255.);
    cairo_paint(cr);
    paint_count++;
    return TRUE;
}
static void settle(int milliseconds) {
    gint64 end = g_get_monotonic_time() + milliseconds * 1000;
    do {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(2000);
    } while (g_get_monotonic_time() < end);
    XSync(d, False);
}
static GtkWidget *create(const char *title, int x, int y, int w, int h, unsigned *rgb) {
    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), title);
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(win),w,h);
    gtk_window_move(GTK_WINDOW(win),x,y);
    GtkWidget *art = gtk_drawing_area_new();
    g_signal_connect(art, "draw", G_CALLBACK(draw), rgb);
    gtk_container_add(GTK_CONTAINER(win), art);
    gtk_widget_show_all(win);
    settle(100);
    return win;
}
static unsigned rgb(Drawable target, int x, int y) {
    XImage *img = XGetImage(d,target,x,y,1,1,AllPlanes,ZPixmap);
    if (!img) { fputs("XGetImage failed\n", stderr); exit(2); }
    unsigned p = XGetPixel(img,0,0) & 0xffffff;
    XDestroyImage(img);
    return p;
}
static void expect(const char *step, Drawable target, int x, int y, unsigned want) {
    unsigned actual = 0;
    for (int i=0; i<150; i++) {
        settle(12);
        actual = rgb(target,x,y);
        if (actual == want) { printf("PASS %s at (%d,%d) RGB=%06x\n",step,x,y,actual); return; }
    }
    fprintf(stderr,"FAIL %s at (%d,%d) expected=%06x found=%06x paints=%u\n",step,x,y,want,actual,paint_count);
    exit(3);
}
int main(int argc, char **argv) {
    setbuf(stdout, NULL);
    gtk_init(&argc,&argv);
    d = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    root = DefaultRootWindow(d);
    Atom cm = XInternAtom(d,"_NET_WM_CM_S0",False);
    for (int i=0; i<150 && XGetSelectionOwner(d,cm)==None; ++i) settle(10);
    if (XGetSelectionOwner(d,cm)==None) { fputs("No selection owner\n",stderr);return 1; }
    int major,minor;
    if (!XCompositeQueryVersion(d,&major,&minor)) return 4;
    printf("GTK %d.%d.%d Composite %d.%d\n",gtk_get_major_version(),gtk_get_minor_version(),gtk_get_micro_version(),major,minor);
    unsigned content = red;
    GtkWidget *base = create("GTK background",100,100,300,200,&content);
    Window base_id = GDK_WINDOW_XID(gtk_widget_get_window(base));
    int bx, by;
    gdk_window_get_origin(gtk_widget_get_window(base),&bx,&by);
    printf("base 0x%lx at %d,%d\n",base_id,bx,by);
    expect("GTK base visible",root,bx+100,by+100,red);
    GtkWidget *cover = create("GTK foreground",bx-40,by-40,380,280,&blue);
    gtk_window_move(GTK_WINDOW(cover),bx-40,by-40);
    gtk_window_present(GTK_WINDOW(cover));
    settle(100);
    expect("GTK second window covers base",root,bx+100,by+100,blue);
    Pixmap before=XCompositeNameWindowPixmap(d,base_id);
    expect("independent hidden content",before,100,100,red);
    unsigned prior=paint_count;
    content = green;
    gtk_widget_queue_draw(base);
    expect("hidden GTK redraw",before,100,100,green);
    if (paint_count<=prior) return 5;
    expect("screen remains covered",root,bx+100,by+100,blue);
    gtk_window_move(GTK_WINDOW(cover),bx+420,by);
    expect("exposed redraw",root,bx+100,by+100,green);
    expect("moved covering window",root,bx+470,by+80,blue);
    content=red;
    gtk_widget_queue_draw_area(base, 80, 80, 60, 60);
    expect("visible partial damage",root,bx+100,by+100,red);
    expect("unchanged outside damage",root,bx+50,by+50,green);
    content=green;
    gtk_widget_queue_draw_area(base, 80, 80, 60, 60);
    expect("partial repaint reversal",root,bx+100,by+100,green);
    gtk_window_resize(GTK_WINDOW(base),390,260);
    settle(120);
    content=gold;
    gtk_widget_queue_draw(base);
    expect("resized GTK view",root,bx+350,by+220,gold);
    expect("old pixmap not reused",before,100,100,green);
    Pixmap resized=XCompositeNameWindowPixmap(d,base_id);
    expect("new pixmap content",resized,350,220,gold);
    XFreePixmap(d,before);
    gtk_widget_hide(base);
    settle(100);
    if (rgb(root,bx+100,by+100)==gold) { fputs("stale frame after hide\n",stderr);return 6; }
    content=red;
    gtk_widget_show_all(base);
    gtk_window_move(GTK_WINDOW(base),bx,by);
    gtk_widget_queue_draw(base);
    expect("remap renders fresh content",root,bx+100,by+100,red);
    expect("prior resize pixmap unchanged",resized,100,100,gold);
    XFreePixmap(d,resized);
    gtk_widget_destroy(base);
    gtk_widget_destroy(cover);
    settle(120);
    printf("PASS GTK lifecycle with %u redraws\n",paint_count);
    return 0;
}
