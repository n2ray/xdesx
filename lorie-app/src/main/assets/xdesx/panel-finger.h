/* Input metadata for the phone only. Never change GTK allocations, the
 * mouse hit test, or third-party windows. No timers while idle. */
typedef struct {
    GtkWidget *host;
    Panel *panel;
    guint pending;
    Atom atom;
    unsigned long bounds[512];
    int count;
} FingerHost;

static void finger_collect(GtkWidget *w,gpointer data) {
    FingerHost *f=data;
    if (!gtk_widget_get_mapped(w) || f->count>=512) return;
    gboolean button=GTK_IS_BUTTON(w) || GTK_IS_LIST_BOX_ROW(w) || GTK_IS_SWITCH(w) ||
        GTK_IS_COMBO_BOX(w) || GTK_IS_ENTRY(w) || GTK_IS_RANGE(w);
    if (!button) {
        if (GTK_IS_CONTAINER(w)) gtk_container_foreach(GTK_CONTAINER(w),finger_collect,f);
        return;
    }
    int x,y,width=gtk_widget_get_allocated_width(w),height=gtk_widget_get_allocated_height(w);
    if (!gtk_widget_translate_coordinates(w,f->host,0,0,&x,&y) || width<1 || height<1 ||
        x<0 || y<0 || x+width>gtk_widget_get_allocated_width(f->host) ||
        y+height>gtk_widget_get_allocated_height(f->host)) return;
    for (GtkWidget *a=gtk_widget_get_parent(w);a && a!=f->host;a=gtk_widget_get_parent(a)) {
        if (!GTK_IS_VIEWPORT(a)) continue;
        int vx,vy;
        if (!gtk_widget_translate_coordinates(a,f->host,0,0,&vx,&vy) ||
            x<vx || y<vy || x+width>vx+gtk_widget_get_allocated_width(a) ||
            y+height>vy+gtk_widget_get_allocated_height(a)) return;
    }
    /* Ordinary settings verbs, including destructive ones, are guards only. */
    gboolean safe=gtk_widget_is_sensitive(w) && (GTK_IS_SWITCH(w) || GTK_IS_COMBO_BOX(w) ||
        GTK_IS_LIST_BOX_ROW(w) || GTK_IS_STACK_SWITCHER(gtk_widget_get_parent(w)) ||
        (f->host!=f->panel->settings && GTK_IS_BUTTON(w)));
    int scale=gtk_widget_get_scale_factor(w);
    unsigned long *out=f->bounds+f->count;
    out[0]=x*scale; out[1]=y*scale;
    out[2]=(safe?width:-width)*scale; out[3]=height*scale;
    f->count+=4;
}

static gboolean finger_publish(gpointer data) {
    FingerHost *f=data;
    f->pending=0;
    if (!gtk_widget_get_mapped(f->host)) return G_SOURCE_REMOVE;
    FingerHost next={.host=f->host,.panel=f->panel};
    if (g_str_has_prefix(f->panel->profile,"phone-")) finger_collect(f->host,&next);
    if (f->count==next.count && !memcmp(f->bounds,next.bounds,sizeof(long)*next.count)) return G_SOURCE_REMOVE;
    f->count=next.count;
    memcpy(f->bounds,next.bounds,sizeof(long)*f->count);
    GdkWindow *gw=gtk_widget_get_window(f->host);
    Display *d=GDK_DISPLAY_XDISPLAY(gtk_widget_get_display(f->host));
    if (!f->atom) f->atom=XInternAtom(d,"_XDESX_TOUCH_BUTTONS",False);
    XChangeProperty(d,GDK_WINDOW_XID(gw),f->atom,XA_CARDINAL,32,PropModeReplace,
                    (unsigned char*)f->bounds,f->count);
    return G_SOURCE_REMOVE;
}

static void finger_refresh(GtkWidget *host) {
    FingerHost *f=g_object_get_data(G_OBJECT(host),"finger-host");
    if (f && !f->pending && (f->count || g_str_has_prefix(f->panel->profile,"phone-")))
        f->pending=g_idle_add(finger_publish,f);
}
static void finger_layout(GtkWidget *host,GtkAllocation *allocation,gpointer unused) {
    (void)allocation; (void)unused;
    finger_refresh(host);
}
static void finger_free(gpointer data) {
    FingerHost *f=data;
    if (f->pending) g_source_remove(f->pending);
    g_free(f);
}
static void finger_host(GtkWidget *host,Panel *p) {
    FingerHost *f=g_new0(FingerHost,1);
    f->host=host;
    f->panel=p;
    g_object_set_data_full(G_OBJECT(host),"finger-host",f,finger_free);
    g_signal_connect_after(host,"size-allocate",G_CALLBACK(finger_layout),NULL);
    g_signal_connect_swapped(host,"map",G_CALLBACK(finger_refresh),host);
}
static void finger_scrolled(GtkAdjustment *adjustment,GtkWidget *host) {
    (void)adjustment;
    FingerHost *f=g_object_get_data(G_OBJECT(host),"finger-host");
    if (!f || !g_str_has_prefix(f->panel->profile,"phone-")) return;
    /* Drop stale targets once, coalesce kinetic scrolling into one rebuild. */
    if (f->count && gtk_widget_get_realized(host)) {
        XDeleteProperty(GDK_DISPLAY_XDISPLAY(gtk_widget_get_display(host)),
                GDK_WINDOW_XID(gtk_widget_get_window(host)),f->atom);
        f->count=0;
    }
    if (f->pending) g_source_remove(f->pending);
    f->pending=g_timeout_add(80,finger_publish,f);
}
static void finger_scroll(GtkWidget *host,GtkWidget *scroller) {
    GtkScrolledWindow *s=GTK_SCROLLED_WINDOW(scroller);
    g_signal_connect_object(gtk_scrolled_window_get_hadjustment(s),"value-changed",G_CALLBACK(finger_scrolled),host,0);
    g_signal_connect_object(gtk_scrolled_window_get_vadjustment(s),"value-changed",G_CALLBACK(finger_scrolled),host,0);
}
