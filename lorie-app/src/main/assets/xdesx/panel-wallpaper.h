#include <cairo-xlib.h>

static GdkRGBA wallpaper_color(const char *mode) {
    GdkRGBA color;
    if (mode && mode[0]=='#' && strlen(mode)==7 && gdk_rgba_parse(&color,mode)) return color;
    if (!g_strcmp0(mode,"slate")) return (GdkRGBA){.17,.21,.25,1};
    if (!g_strcmp0(mode,"blue")) return (GdkRGBA){.20,.32,.46,1};
    return (GdkRGBA){.85,.847,.839,1};
}

// Keep the rendered image as the X root pixmap. No drawing process runs between changes.
static void paint_wallpaper(Panel *p) {
    if (p->wallpaper_timer) {g_source_remove(p->wallpaper_timer);p->wallpaper_timer=0;}
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    Window root=DefaultRootWindow(d);
    int w=wnck_screen_get_width(p->screen), h=wnck_screen_get_height(p->screen);
    if (w<=0 || h<=0) return;
    gchar *mode=NULL;
    g_file_get_contents("wallpaper-mode",&mode,NULL,NULL);
    gboolean photo=mode && (!strcmp(mode,"fit") || !strcmp(mode,"fill"));
    GdkPixbuf *image=photo?gdk_pixbuf_new_from_file_at_scale("wallpaper.jpg",w,h,TRUE,NULL):NULL;
    Pixmap pix=XCreatePixmap(d,root,image?w:1,image?h:1,DefaultDepth(d,DefaultScreen(d)));
    cairo_surface_t *s=cairo_xlib_surface_create(d,pix,DefaultVisual(d,DefaultScreen(d)),image?w:1,image?h:1);
    cairo_t *cr=cairo_create(s);
    GdkRGBA color=wallpaper_color(mode);
    gdk_cairo_set_source_rgba(cr,&color);
    cairo_paint(cr);
    if(image){
        double iw=gdk_pixbuf_get_width(image),ih=gdk_pixbuf_get_height(image);
        double scale=!strcmp(mode,"fill")?MAX(w/iw,h/ih):MIN(w/iw,h/ih);
        cairo_translate(cr,(w-iw*scale)/2,(h-ih*scale)/2);
        cairo_scale(cr,scale,scale);gdk_cairo_set_source_pixbuf(cr,image,0,0);cairo_paint(cr);
        g_object_unref(image);
    }
    cairo_destroy(cr);cairo_surface_destroy(s);
    XChangeProperty(d,root,XInternAtom(d,"_XROOTPMAP_ID",False),XA_PIXMAP,32,PropModeReplace,(unsigned char*)&pix,1);
    XSetWindowBackgroundPixmap(d,root,pix);XClearWindow(d,root);XFlush(d);
    if(p->wallpaper) XFreePixmap(d,p->wallpaper);
    p->wallpaper=pix;p->wallpaper_width=w;p->wallpaper_height=h;g_free(mode);
}
static gboolean wallpaper_resized(gpointer data) {
    Panel *p=data;
    p->wallpaper_timer=0;
    if (wnck_screen_get_width(p->screen)!=p->wallpaper_width ||
        wnck_screen_get_height(p->screen)!=p->wallpaper_height)
        paint_wallpaper(p);
    return G_SOURCE_REMOVE;
}
// A custom photo can take longer to decode and upload than the panel takes
// to draw. Submit the first panel frame before starting that work.
static gboolean first_dock_draw(GtkWidget *dock,cairo_t *cr,gpointer data) {
    (void)cr;
    Panel *p=data;
    g_signal_handlers_disconnect_by_func(dock,G_CALLBACK(first_dock_draw),p);
    if (!p->wallpaper_timer)
        p->wallpaper_timer=g_idle_add_full(G_PRIORITY_LOW,wallpaper_resized,p,NULL);
    return FALSE;
}
static void start_wallpaper(GtkWidget *dock,Panel *p) {
    gchar *mode=NULL;
    g_file_get_contents("wallpaper-mode",&mode,NULL,NULL);
    gboolean photo=mode && (!strcmp(mode,"fit") || !strcmp(mode,"fill"));
    g_free(mode);
    if (photo)
        g_signal_connect_after(dock,"draw",G_CALLBACK(first_dock_draw),p);
    else
        paint_wallpaper(p);
}
// GDK can report both monitor and size changes for a single rotation. Let
// libwnck catch up and decode the image only for the settled dimensions.
static void queue_wallpaper(Panel *p,gboolean new_image) {
    if (new_image) p->wallpaper_width=p->wallpaper_height=0;
    if (p->wallpaper_timer) g_source_remove(p->wallpaper_timer);
    p->wallpaper_timer=g_timeout_add(80,wallpaper_resized,p);
}
static void wallpaper_choice(GtkButton *button,Panel *p){
    const char *mode=g_object_get_data(G_OBJECT(button),"mode");
    char hex[8];
    if(!strcmp(mode,"color")){
        g_autofree char *current=NULL;
        g_file_get_contents("wallpaper-mode",&current,NULL,NULL);
        GdkRGBA rgb=wallpaper_color(current);
        // Keep a reference across the nested loop if the parent closes.
        g_autoptr(GtkWidget) dialog=g_object_ref_sink(gtk_color_chooser_dialog_new(T("自选颜色"),GTK_WINDOW(p->settings)));
        GtkColorChooser *picker=GTK_COLOR_CHOOSER(dialog);
        gtk_window_set_destroy_with_parent(GTK_WINDOW(dialog),TRUE);
        gtk_color_chooser_set_use_alpha(picker,FALSE);
        gtk_color_chooser_set_rgba(picker,&rgb);
        if(run_dialog(GTK_DIALOG(dialog))!=GTK_RESPONSE_OK){
            gtk_widget_destroy(dialog);
            return;
        }
        gtk_color_chooser_get_rgba(picker,&rgb);
        gtk_widget_destroy(dialog);
        g_snprintf(hex,sizeof hex,"#%02x%02x%02x",(unsigned)(255*CLAMP(rgb.red,0.,1.)+.5),
                   (unsigned)(255*CLAMP(rgb.green,0.,1.)+.5),(unsigned)(255*CLAMP(rgb.blue,0.,1.)+.5));
        mode=hex;
    }
    if(!strcmp(mode,"pick")) {action("wallpaper-pick");return;}
    if((!strcmp(mode,"fit")||!strcmp(mode,"fill")) && !g_file_test("wallpaper.jpg",G_FILE_TEST_IS_REGULAR)){
        action("wallpaper-pick");return;
    }
    if(g_file_set_contents("wallpaper-mode",mode,-1,NULL)) paint_wallpaper(p);
}
static void wallpaper_controls(GtkWidget *page,Panel *p){
    const char *names[]={T("默认灰"),T("石墨"),T("海蓝"),T("自选颜色"),T("从手机选择图片…"),T("适应"),T("填满")};
    const char *modes[]={"default","slate","blue","color","pick","fit","fill"};
    GtkWidget *row=NULL;
    for(guint i=0;i<G_N_ELEMENTS(modes);i++){
        if(i%4==0){row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);gtk_box_pack_start(GTK_BOX(page),row,FALSE,FALSE,2);}
        GtkWidget *b=gtk_button_new_with_label(names[i]);
        g_object_set_data(G_OBJECT(b),"mode",(gpointer)modes[i]);
        g_signal_connect(b,"clicked",G_CALLBACK(wallpaper_choice),p);
        gtk_box_pack_start(GTK_BOX(row),b,FALSE,FALSE,0);
    }
}
