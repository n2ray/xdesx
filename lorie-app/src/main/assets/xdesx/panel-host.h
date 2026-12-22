/* Each desktop owns a single X screen. Keep the dock attached to its primary output. */
static GdkRectangle dock_geometry(void) {
    GdkDisplay *display=gdk_display_get_default();
    GdkMonitor *monitor=gdk_display_get_primary_monitor(display);
    if(!monitor) monitor=gdk_display_get_monitor(display,0);
    GdkRectangle area={0,0,gdk_screen_width(),gdk_screen_height()};
    if(monitor) gdk_monitor_get_geometry(monitor,&area);
    return area;
}

// Keep every status action reachable. Drop redundant text before taking
// space from the running apps, and measure translated strings with GTK.
static void fit_status(Panel *p, int width) {
    if(!gtk_widget_get_visible(p->bar))return;
    int budget=width-(48*MAX(p->scale,100)+50)/100;
    gtk_widget_show(p->date_label);
    gtk_widget_set_visible(p->percent,(p->flags&DESK_BATTERY) && p->battery>=0);
    gtk_widget_show(p->clock_art);
    gtk_widget_show(p->clock_label);
    GtkWidget *optional[]={p->date_label,p->percent,p->clock_art};
    int minimum;
    for(guint i=0;i<G_N_ELEMENTS(optional);i++){
        gtk_widget_get_preferred_width(p->bar,&minimum,NULL);
        if(minimum<=budget)return;
        gtk_widget_hide(optional[i]);
    }
    gtk_widget_get_preferred_width(p->bar,&minimum,NULL);
    if(minimum>budget){
        gtk_widget_hide(p->clock_label);
        gtk_widget_show(p->clock_art);
    }
}

static void dock_layout(Panel *p) {
    GtkWidget *dock=gtk_widget_get_toplevel(p->bar);
    if(!GTK_IS_WINDOW(dock)) return;
    GdkRectangle area=dock_geometry();
    fit_status(p,area.width);
    int height=MAX(1,(PANEL_TOP*MAX(100,p->scale)+50)/100);
    gtk_widget_set_size_request(dock,area.width,height);
    gtk_window_move(GTK_WINDOW(dock),area.x,area.y);
    gtk_window_resize(GTK_WINDOW(dock),area.width,height);
    if(!gtk_widget_get_realized(dock)) return;
    GdkWindow *window=gtk_widget_get_window(dock);
    Display *d=GDK_WINDOW_XDISPLAY(window);
    Window xid=GDK_WINDOW_XID(window);
    int factor=gdk_window_get_scale_factor(window);
    unsigned long strut[12]={0};
    strut[2]=(area.y+height)*factor;
    strut[8]=area.x*factor;
    strut[9]=(area.x+area.width)*factor-1;
    XChangeProperty(d,xid,XInternAtom(d,"_NET_WM_STRUT_PARTIAL",False),XA_CARDINAL,32,PropModeReplace,(unsigned char*)strut,12);
    XChangeProperty(d,xid,XInternAtom(d,"_NET_WM_STRUT",False),XA_CARDINAL,32,PropModeReplace,(unsigned char*)strut,4);
}

// Use the same inset for measuring and placing all dock popups. The X11
// work area may already exclude the dock, so start with the whole output.
static GdkRectangle popup_bounds(Panel *p,GtkWidget *anchor) {
    GdkRectangle area=dock_geometry();
    int scale=MAX(100,p->scale);
    int bar=gtk_widget_get_allocated_height(gtk_widget_get_toplevel(anchor));
    int edge=((area.width*100<=560*scale ? 8 : PANEL_EDGE)*scale+50)/100;
    edge=MIN(edge,MAX(0,MIN(area.width,area.height-bar)/4));
    return (GdkRectangle){area.x+edge,area.y+bar+edge,
                          MAX(1,area.width-2*edge),MAX(1,area.height-bar-2*edge)};
}

static void popup_position(Panel *p,GtkWindow *window,GtkWidget *anchor) {
    GtkWidget *host=gtk_widget_get_toplevel(anchor);
    if(!gtk_widget_get_realized(host)) return;
    int x,dx=0;
    gdk_window_get_origin(gtk_widget_get_window(host),&x,NULL);
    gtk_widget_translate_coordinates(anchor,host,0,0,&dx,NULL);
    GdkRectangle area=popup_bounds(p,anchor);
    GtkRequisition size;
    gtk_widget_get_preferred_size(GTK_WIDGET(window),NULL,&size);
    gtk_window_move(window,CLAMP(x+dx,area.x,MAX(area.x,area.x+area.width-size.width)),area.y);
}

static gboolean dismiss_key(GtkWidget *w,GdkEventKey *key,gpointer data) {
    if(key->keyval!=GDK_KEY_Escape) return FALSE;
    gtk_widget_hide(w);
    return TRUE;
}

static gboolean dismiss_blur(GtkWidget *w,GdkEventFocus *e,gpointer data) {
    if(!gtk_grab_get_current()) gtk_widget_hide(w);
    return FALSE;
}

static void popup_shape(GtkWidget *w,GtkAllocation *a,gpointer data) {
    // Match the popup CSS radius (0.5em) in GTK logical pixels.
    double font_px=14;
    gtk_style_context_get(gtk_widget_get_style_context(w),gtk_widget_get_state_flags(w),
                          "font-size",&font_px,NULL);
    int radius=MIN(MIN(a->width,a->height)/2,(int)round(font_px/2));
    cairo_region_t *region=cairo_region_create();
    for(int y=0;y<radius;y++) {
        double dy=radius-y-.5;
        int inset=(int)floor(radius-sqrt(radius*radius-dy*dy)+.5);
        cairo_rectangle_int_t band={inset,y,a->width-2*inset,1};
        cairo_region_union_rectangle(region,&band);
        band.y=a->height-y-1;
        cairo_region_union_rectangle(region,&band);
    }
    cairo_rectangle_int_t center={0,radius,a->width,a->height-2*radius};
    cairo_region_union_rectangle(region,&center);
    GdkScreen *screen=gtk_widget_get_screen(w);
    gboolean alpha=gdk_screen_is_composited(screen) &&
                   gtk_widget_get_visual(w)==gdk_screen_get_rgba_visual(screen);
    // Keep transparent corners click-through on both paths. GTK also sets
    // the toplevel input region while mapping, so reapply ours after map.
    if(gtk_widget_get_realized(w))
        gdk_window_input_shape_combine_region(gtk_widget_get_window(w),region,0,0);
    gtk_widget_shape_combine_region(w,alpha ? NULL : region);
    cairo_region_destroy(region);
}

static void refresh_popup_shape(GtkWidget *w,gpointer data) {
    GtkAllocation a;
    gtk_widget_get_allocation(w,&a);
    popup_shape(w,&a,NULL);
    gtk_widget_queue_draw(w);
}

static void panel_popup(Panel *p,GtkWindow *window,GtkWidget *anchor) {
    GtkWidget *popup=GTK_WIDGET(window);
    GdkVisual *rgba=gdk_screen_get_rgba_visual(gtk_widget_get_screen(popup));
    if(rgba) gtk_widget_set_visual(popup,rgba);
    gtk_window_set_decorated(window,FALSE);
    gtk_window_set_resizable(window,FALSE);
    gtk_window_set_skip_taskbar_hint(window,TRUE);
    gtk_window_set_skip_pager_hint(window,TRUE);
    gtk_window_set_type_hint(window,GDK_WINDOW_TYPE_HINT_UTILITY);
    gtk_window_set_transient_for(window,GTK_WINDOW(gtk_widget_get_toplevel(anchor)));
    g_signal_connect(window,"key-press-event",G_CALLBACK(dismiss_key),NULL);
    g_signal_connect(window,"focus-out-event",G_CALLBACK(dismiss_blur),NULL);
    g_signal_connect(window,"size-allocate",G_CALLBACK(popup_shape),NULL);
    g_signal_connect_after(window,"map",G_CALLBACK(refresh_popup_shape),NULL);
    g_signal_connect(window,"composited-changed",G_CALLBACK(refresh_popup_shape),NULL);
    popup_position(p,window,anchor);
    gtk_widget_show(GTK_WIDGET(window));
    popup_position(p,window,anchor);
    gtk_window_present(window);
}
