/* A window manager that dies leaves the applications alive on the X server,
 * without frames or focus. The panel outlives it and starts it again, and the
 * new one adopts every window, minimized ones included. One that hangs ends
 * itself (hang() in wm/main.c) and comes back the same way. */
static Window wm_check;
static Atom wm_atom;
static GtkWidget *wm_notice,*wm_button;
static guint wm_failures,wm_timer;
static gint64 wm_ready_at;
static gboolean wm_child;
static enum { WM_LAYERS, WM_RENDER, WM_PLAIN } wm_mode;
static unsigned long live_state;

static Window wm_current(void) {
    GdkDisplay *display=gdk_display_get_default();
    Display *d=GDK_DISPLAY_XDISPLAY(display);

    Window found=DefaultRootWindow(d),last=None;
    gdk_x11_display_error_trap_push(display);
    /* The root's property outlives its owner. A live one points to itself. */
    for(int i=0;i<2 && found;i++) {
        Atom type=None;int format=0;unsigned long n=0,left;unsigned char *data=NULL;
        last=found;
        found=None;
        if(XGetWindowProperty(d,last,wm_atom,0,1,False,XA_WINDOW,&type,&format,&n,&left,&data)==Success &&
                type==XA_WINDOW && format==32 && n==1)found=*(Window *)data;
        if(data)XFree(data);
    }
    gdk_x11_display_error_trap_pop_ignored(display);
    return found==last?found:None;
}

static gboolean wm_restart(gpointer unused);
static void wm_retry(GtkButton *button,gpointer unused) {
    (void)button;(void)unused;
    if(!wm_timer || wm_child || wm_check)return;
    g_clear_handle_id(&wm_timer,g_source_remove);
    wm_restart(NULL);
}

static void wm_response(GtkDialog *dialog,int response,gpointer unused) {
    (void)unused;
    if(response==GTK_RESPONSE_ACCEPT)wm_retry(NULL,NULL);
    else gtk_widget_destroy(GTK_WIDGET(dialog));
}

static void wm_controls(void) {
    if(wm_button)gtk_widget_set_visible(wm_button,wm_timer!=0);
    if(wm_notice)gtk_dialog_set_response_sensitive(GTK_DIALOG(wm_notice),GTK_RESPONSE_ACCEPT,wm_timer!=0);
}

/* DestroyNotify and child exit can arrive in either order. Only one timer or
 * replacement may own recovery. A quiet minute counts only with a real WM. */
static void wm_schedule(void) {
    if(wm_check || wm_child || wm_timer)return;
    static const guint delays[]={300,1000,2500,15000,60000};
    if(wm_failures<G_N_ELEMENTS(delays))wm_failures++;
    guint delay=delays[wm_failures-1];
    g_printerr("xdesx-wm: no owner, retry in %u ms\n",delay);
    wm_timer=g_timeout_add(delay,wm_restart,NULL);
    if(wm_failures==4 && !wm_notice) {
        wm_notice=gtk_message_dialog_new(NULL,0,GTK_MESSAGE_WARNING,GTK_BUTTONS_CLOSE,"%s",T("窗口管理器已停止"));
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(wm_notice),"%s",
            T("应用仍在运行。桌面会自动重试，你也可以立即恢复窗口控制。"));
        gtk_dialog_add_button(GTK_DIALOG(wm_notice),T("恢复窗口管理器"),GTK_RESPONSE_ACCEPT);
        g_signal_connect(wm_notice,"response",G_CALLBACK(wm_response),NULL);
        g_signal_connect(wm_notice,"destroy",G_CALLBACK(gtk_widget_destroyed),&wm_notice);
        gtk_window_set_position(GTK_WINDOW(wm_notice),GTK_WIN_POS_CENTER);
        gtk_widget_show(wm_notice);
    }
    wm_controls();
}

/* Check the owner again before every launch, including a manual retry. A
 * replacement started outside the panel needs the same loss watch. */
static gboolean wm_watch(void) {
    Window owner=wm_current();
    if(!owner)return FALSE;
    GdkDisplay *display=gdk_display_get_default();
    gdk_x11_display_error_trap_push(display);
    XSelectInput(GDK_DISPLAY_XDISPLAY(display),owner,StructureNotifyMask);
    if(gdk_x11_display_error_trap_pop(display))return FALSE;
    wm_check=owner;
    wm_ready_at=g_get_monotonic_time();
    g_clear_handle_id(&wm_timer,g_source_remove);
    if(wm_notice)gtk_widget_destroy(wm_notice);
    wm_controls();
    g_printerr("xdesx-wm: owner 0x%lx ready, retry level %u\n",owner,wm_failures);
    return TRUE;
}

static void wm_exited(GObject *source,GAsyncResult *result,gpointer unused) {
    (void)unused;
    GSubprocess *child=G_SUBPROCESS(source);
    g_autoptr(GError) error=NULL;
    if(!g_subprocess_wait_finish(child,result,&error))
        g_printerr("xdesx-wm: wait failed: %s\n",error->message);
    else if(g_subprocess_get_if_signaled(child))
        g_printerr("xdesx-wm: killed by signal %d\n",g_subprocess_get_term_sig(child));
    else g_printerr("xdesx-wm: exit status %d\n",g_subprocess_get_exit_status(child));
    wm_child=FALSE;
    wm_schedule();
}

static gboolean wm_restart(gpointer unused) {
    (void)unused;
    wm_timer=0;
    if(wm_child || wm_check || wm_watch())return G_SOURCE_REMOVE;
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    XDeleteProperty(d,DefaultRootWindow(d),XInternAtom(d,"_XDESX_LIVE_STATE",False));
    XFlush(d);

    /* Keep decorations and compositing with XRender before dropping the
     * compositor. Never promote a degraded session during a crash loop. */
    if(wm_failures>=3)wm_mode=WM_PLAIN;
    else if(wm_failures==2 && wm_mode==WM_LAYERS)wm_mode=WM_RENDER;
    g_autoptr(GSubprocessLauncher) launch=g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
    if(wm_mode==WM_RENDER)g_subprocess_launcher_setenv(launch,"XDESX_WM_TRIAL","render",TRUE);
    g_autoptr(GError) error=NULL;
    g_autoptr(GSubprocess) child=g_subprocess_launcher_spawn(launch,&error,"./bin/xdesx-wm",
        wm_mode==WM_PLAIN?NULL:"--layers",NULL);
    g_printerr("xdesx-wm: restart mode=%s %s%s\n",wm_mode==WM_PLAIN?"plain":wm_mode==WM_RENDER?"render":"layers",
        child?"pid=":"spawn failed: ",child?g_subprocess_get_identifier(child):error->message);
    wm_child=child!=NULL;
    if(child)g_subprocess_wait_async(child,NULL,wm_exited,NULL);
    else wm_schedule();
    wm_controls();
    return G_SOURCE_REMOVE;
}

static GdkFilterReturn wm_event(GdkXEvent *raw,GdkEvent *unused,gpointer data) {
    (void)unused;(void)data;
    XEvent *e=raw;
    if(wm_check && e->type==DestroyNotify && e->xdestroywindow.window==wm_check) {
        gint64 uptime=g_get_monotonic_time()-wm_ready_at;
        g_printerr("xdesx-wm: lost owner 0x%lx after %" G_GINT64_FORMAT " ms\n",wm_check,uptime/1000);
        if(uptime>=60*G_USEC_PER_SEC)wm_failures=0;
        wm_check=None;
        wm_schedule();
    } else if(!wm_check && e->type==PropertyNotify && e->xproperty.atom==wm_atom &&
            e->xproperty.window==DefaultRootWindow(e->xproperty.display))wm_watch();
    return GDK_FILTER_CONTINUE;
}

static void wm_guard(void) {
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    wm_mode=g_strcmp0(g_getenv("XDESX_WM_MODE"),"layers")?WM_PLAIN:
        !g_strcmp0(g_getenv("XDESX_WM_TRIAL"),"render")?WM_RENDER:WM_LAYERS;
    wm_atom=XInternAtom(d,"_NET_SUPPORTING_WM_CHECK",False);
    XWindowAttributes attr;
    if(XGetWindowAttributes(d,DefaultRootWindow(d),&attr))
        XSelectInput(d,DefaultRootWindow(d),attr.your_event_mask|PropertyChangeMask);
    gdk_window_add_filter(NULL,wm_event,NULL);
    if(!wm_watch())wm_schedule();
    else if(g_getenv("XDESX_WM_START_FAILED"))g_printerr("xdesx-wm: initial compositor unavailable\n");
}

/* A probe can outlive the settings window. The panel owns its status, and
 * rebuilding the page must not start a second copy or retain old widgets. */
static enum { PROBE_IDLE, PROBE_RUNNING, PROBE_DONE, PROBE_FAILED } wm_probe_state;
static GtkWidget *wm_probe_button,*wm_probe_hint;
static GtkWidget *live_button,*live_hint,*live_lock;
static Atom live_atom;

static void wm_probe_refresh(void) {
    if(!wm_probe_button)return;
    const char *message;
    switch(wm_probe_state){
    case PROBE_RUNNING: message=T("正在测试 Android 图层…");break;
    case PROBE_DONE: message=T("测试已完成。请确认图形显示和消失是否正常。");break;
    case PROBE_FAILED: message=T("图层测试失败。请查看桌面日志。");break;
    default: message=T("桌面会短暂显示测试图形，用于检查图层显示，不测量性能。");break;
    }
    gboolean busy=live_state!=0;
    gtk_widget_set_sensitive(wm_probe_button,!busy && wm_probe_state!=PROBE_RUNNING);
    if(live_button)gtk_widget_set_sensitive(live_button,wm_mode!=WM_PLAIN && wm_probe_state!=PROBE_RUNNING);
    if(busy)message=T("切换到 XRender 后可运行测试图形。");
    gtk_label_set_text(GTK_LABEL(wm_probe_hint),message);
}

static void wm_probe_finished(GObject *source,GAsyncResult *result,gpointer data) {
    (void)data;
    wm_probe_state=g_subprocess_wait_check_finish(G_SUBPROCESS(source),result,NULL)?PROBE_DONE:PROBE_FAILED;
    wm_probe_refresh();
}

static void wm_probe_start(GtkButton *button,gpointer data) {
    (void)button;(void)data;
    if(wm_probe_state==PROBE_RUNNING)return;
    g_autoptr(GSubprocess) child=g_subprocess_new(G_SUBPROCESS_FLAGS_NONE,NULL,"./bin/xdesx-wm","--probe-surface",NULL);
    wm_probe_state=child?PROBE_RUNNING:PROBE_FAILED;
    wm_probe_refresh();
    if(child)g_subprocess_wait_check_async(child,NULL,wm_probe_finished,NULL);
}

static void wm_probe_closed(GtkWidget *button,gpointer data) {
    (void)data;
    if(wm_probe_button==button)wm_probe_button=wm_probe_hint=NULL;
}

/* Get the actual backend from the WM. Starting an XRender trial or sending
 * a request does not prove that the Android surface accepted the windows. */
static void live_refresh(void) {
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    Atom type;
    int format;
    unsigned long n,left;
    unsigned char *data=NULL;
    live_state=0;
    if(XGetWindowProperty(d,DefaultRootWindow(d),live_atom,0,1,False,XA_CARDINAL,
            &type,&format,&n,&left,&data)==Success && type==XA_CARDINAL && format==32 && n==1)
        live_state=*(unsigned long *)data;
    if(data)XFree(data);
    gboolean busy=live_state==1 || live_state==2;
    gtk_widget_set_visible(live_lock,live_state==3);
    gboolean gpu=!g_strcmp0(g_getenv("XDESX_WM_GPU"),"1");
    gtk_button_set_label(GTK_BUTTON(live_button),busy?T("切换到 XRender"):
        gpu?T("启用统一 GPU 合成"):T("启用 Android 独立窗口"));
    const char *status=wm_mode==WM_PLAIN?T("桌面已改用简化显示"):
        live_state==2 && gpu?T("统一 GPU 合成已启用。"):
        live_state==2?T("已启用 Android 独立窗口。移动静止窗口时复用画面。"):
        live_state==1?T("正在连接 Android 图层…"):
        live_state==3?T("暂用 XRender。显示或窗口资源恢复后会自动重试，也可手动重试。"):
        T("当前由 XRender 合成桌面。");
    gtk_label_set_text(GTK_LABEL(live_hint),status);
    wm_probe_refresh();
}

static GdkFilterReturn live_event(GdkXEvent *raw,GdkEvent *unused,gpointer data) {
    XEvent *e=raw;
    if(e->type==PropertyNotify && e->xproperty.atom==live_atom &&
            e->xproperty.window==DefaultRootWindow(e->xproperty.display))live_refresh();
    return GDK_FILTER_CONTINUE;
}

static void live_switch(GtkButton *button,gpointer unused) {
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    Window root=DefaultRootWindow(d);
    XEvent e={.xclient={.type=ClientMessage,.window=root,.message_type=live_atom,.format=32}};
    e.xclient.data.l[0]=GTK_WIDGET(button)==live_lock || live_state==1 || live_state==2?0:1;
    XSendEvent(d,root,False,SubstructureRedirectMask,&e);
    XFlush(d);
}

static void live_closed(GtkWidget *widget,gpointer data) {
    gdk_window_remove_filter(NULL,live_event,widget);
    if(widget==live_button){
        live_button=live_hint=live_lock=NULL;
        live_state=0;
    }
}

static void wm_settings(GtkWidget *box) {
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    live_atom=XInternAtom(d,"_XDESX_LIVE_STATE",False);
    XWindowAttributes attr;
    if(XGetWindowAttributes(d,DefaultRootWindow(d),&attr))
        XSelectInput(d,DefaultRootWindow(d),attr.your_event_mask|PropertyChangeMask);
    live_button=gtk_button_new();
    live_lock=gtk_button_new_with_label(T("本次保持 XRender"));
    gtk_widget_set_no_show_all(live_lock,TRUE);
    gtk_widget_set_halign(live_lock,GTK_ALIGN_START);
    g_signal_connect(live_lock,"clicked",G_CALLBACK(live_switch),NULL);
    live_hint=notification_label("");
    gtk_widget_set_halign(live_button,GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box),live_button,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(box),live_lock,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(box),live_hint,FALSE,FALSE,0);
    g_signal_connect(live_button,"clicked",G_CALLBACK(live_switch),NULL);
    g_signal_connect(live_button,"destroy",G_CALLBACK(live_closed),NULL);
    gdk_window_add_filter(NULL,live_event,live_button);
    wm_probe_button=gtk_button_new_with_label(T("测试 Android 图层"));
    gtk_widget_set_halign(wm_probe_button,GTK_ALIGN_START);
    wm_probe_hint=notification_label("");
    gtk_box_pack_start(GTK_BOX(box),wm_probe_button,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(box),wm_probe_hint,FALSE,FALSE,0);
    g_signal_connect(wm_probe_button,"clicked",G_CALLBACK(wm_probe_start),NULL);
    g_signal_connect(wm_probe_button,"destroy",G_CALLBACK(wm_probe_closed),NULL);
    live_refresh();
}
