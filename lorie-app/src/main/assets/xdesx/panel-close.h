/* xdesx-wm marks a window from the moment it asks it to close until the
 * application answers a ping. Offer to end one that stays silent, or at once
 * one that has no way to be asked (no WM_DELETE_WINDOW). */
static guint close_wait=5000;
typedef struct { Window window; unsigned long stamp; } CloseRequest;
static Atom close_pending;
static CloseRequest close_silent;
static GtkWidget *close_dialog;

static unsigned long close_stamp(Window w) {
    GdkDisplay *display=gdk_display_get_default();
    Atom type=None;int format=0;unsigned long n=0,left,stamp=0;unsigned char *data=NULL;
    gdk_x11_display_error_trap_push(display);
    if(XGetWindowProperty(GDK_DISPLAY_XDISPLAY(display),w,close_pending,0,1,False,XA_CARDINAL,
            &type,&format,&n,&left,&data)==Success && type==XA_CARDINAL && format==32 && n==1)
        stamp=*(unsigned long *)data;
    if(data)XFree(data);
    gdk_x11_display_error_trap_pop_ignored(display);
    return stamp;
}

static gboolean close_supported(Window w) {
    GdkDisplay *display=gdk_display_get_default();
    Display *d=GDK_DISPLAY_XDISPLAY(display);
    Atom *list=NULL,ask=XInternAtom(d,"WM_DELETE_WINDOW",False);int n=0;gboolean found=FALSE;
    gdk_x11_display_error_trap_push(display);
    if(XGetWMProtocols(d,w,&list,&n))for(int i=0;i<n;i++)found|=list[i]==ask;
    if(list)XFree(list);
    gdk_x11_display_error_trap_pop_ignored(display);
    return found;
}

/* The stamp also tells a reused window ID from the one that was asked. */
static gboolean close_waiting(const CloseRequest *r) {
    return r->stamp && close_stamp(r->window)==r->stamp;
}

static void close_answer(GtkWidget *dialog,int answer,gpointer unused) {
    (void)unused;
    GdkDisplay *display=gdk_display_get_default();
    Display *d=GDK_DISPLAY_XDISPLAY(display);
    if(close_waiting(&close_silent)) {
        gdk_x11_display_error_trap_push(display);
        if(answer==GTK_RESPONSE_ACCEPT)XKillClient(d,close_silent.window);
        else XDeleteProperty(d,close_silent.window,close_pending);
        gdk_x11_display_error_trap_pop_ignored(display);
    }
    gtk_widget_destroy(dialog);
}

static gboolean close_check(gpointer data) {
    CloseRequest *r=data;
    if(!close_waiting(r))return G_SOURCE_REMOVE;
    if(close_dialog)return G_SOURCE_CONTINUE; /* one question at a time */
    close_silent=*r;
    /* Learn of its end while the question is open, next to what libwnck selected. */
    GdkDisplay *display=gdk_display_get_default();
    Display *d=GDK_DISPLAY_XDISPLAY(display);
    XWindowAttributes attr;
    gdk_x11_display_error_trap_push(display);
    if(XGetWindowAttributes(d,r->window,&attr))XSelectInput(d,r->window,attr.your_event_mask|StructureNotifyMask);
    gdk_x11_display_error_trap_pop_ignored(display);
    WnckWindow *w=wnck_window_get(r->window);
    close_dialog=gtk_message_dialog_new(NULL,0,GTK_MESSAGE_WARNING,GTK_BUTTONS_NONE,"%s",
        close_supported(r->window)?T("应用没有响应"):T("这个窗口只能强制结束"));
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(close_dialog),"%s\n\n%s",
        w?wnck_window_get_name(w):"",T("强制结束会关闭这个应用的所有窗口，未保存的内容会丢失。"));
    gtk_dialog_add_button(GTK_DIALOG(close_dialog),close_supported(r->window)?T("继续等待"):T("取消"),GTK_RESPONSE_CANCEL);
    gtk_dialog_add_button(GTK_DIALOG(close_dialog),T("强制结束"),GTK_RESPONSE_ACCEPT);
    gtk_dialog_set_default_response(GTK_DIALOG(close_dialog),GTK_RESPONSE_CANCEL);
    g_signal_connect(close_dialog,"response",G_CALLBACK(close_answer),NULL);
    g_signal_connect(close_dialog,"destroy",G_CALLBACK(gtk_widget_destroyed),&close_dialog);
    gtk_widget_show(close_dialog);
    return G_SOURCE_REMOVE;
}

static GdkFilterReturn close_event(GdkXEvent *raw,GdkEvent *unused,gpointer data) {
    (void)unused;(void)data;
    XEvent *e=raw;
    if(e->type==PropertyNotify && e->xproperty.atom==close_pending && e->xproperty.state==PropertyNewValue) {
        CloseRequest r={e->xproperty.window,close_stamp(e->xproperty.window)};
        if(r.stamp)g_timeout_add_full(G_PRIORITY_DEFAULT,close_supported(r.window)?close_wait:0,close_check,g_memdup2(&r,sizeof(r)),g_free);
    } else if(close_dialog &&
            ((e->type==PropertyNotify && e->xproperty.atom==close_pending && e->xproperty.window==close_silent.window) ||
             (e->type==DestroyNotify && e->xdestroywindow.window==close_silent.window)))
        gtk_widget_destroy(close_dialog); /* it answered or ended after all */
    return GDK_FILTER_CONTINUE;
}

static void close_guard(void) {
    close_pending=XInternAtom(GDK_DISPLAY_XDISPLAY(gdk_display_get_default()),"_XDESX_CLOSE_PENDING",False);
    gdk_window_add_filter(NULL,close_event,NULL);
}
