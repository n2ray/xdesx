/* A window manager that dies leaves the applications alive on the X server,
 * without frames or focus. The panel outlives it and starts it again, and the
 * new one adopts every window, minimized ones included. One that hangs ends
 * itself (hang() in wm/main.c) and comes back the same way. */
static Window wm_check;
static GtkWidget *wm_notice;
static int wm_failures;
static gint64 wm_failed_at;
static gboolean wm_plain;
static unsigned long live_state;

static Window wm_current(void) {
    GdkDisplay *display=gdk_display_get_default();
    Display *d=GDK_DISPLAY_XDISPLAY(display);
    Atom name=XInternAtom(d,"_NET_SUPPORTING_WM_CHECK",False);
    Window found=DefaultRootWindow(d),last=None;
    gdk_x11_display_error_trap_push(display);
    /* The root's property outlives its owner. A live one points to itself. */
    for(int i=0;i<2 && found;i++) {
        Atom type=None;int format=0;unsigned long n=0,left;unsigned char *data=NULL;
        last=found;
        found=None;
        if(XGetWindowProperty(d,last,name,0,1,False,XA_WINDOW,&type,&format,&n,&left,&data)==Success &&
                type==XA_WINDOW && format==32 && n==1)found=*(Window *)data;
        if(data)XFree(data);
    }
    gdk_x11_display_error_trap_pop_ignored(display);
    return found==last?found:None;
}

static void wm_notify(const char *title,const char *text) {
    if(wm_notice)gtk_widget_destroy(wm_notice);
    wm_notice=gtk_message_dialog_new(NULL,0,GTK_MESSAGE_WARNING,GTK_BUTTONS_CLOSE,"%s",title);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(wm_notice),"%s",text);
    g_signal_connect(wm_notice,"response",G_CALLBACK(gtk_widget_destroy),NULL);
    g_signal_connect(wm_notice,"destroy",G_CALLBACK(gtk_widget_destroyed),&wm_notice);
    gtk_widget_show(wm_notice);
}

static void wm_degraded(void) {
    wm_plain=TRUE;
    wm_notify(T("桌面已改用简化显示"),T("窗口管理器多次意外退出。打开的窗口仍然保留，部分菜单可能显示黑边。请先保存工作，再重新打开桌面。"));
}

static gboolean wm_restart(gpointer unused);
static void wm_exited(GObject *source,GAsyncResult *result,gpointer unused) {
    (void)unused;
    g_subprocess_wait_finish(G_SUBPROCESS(source),result,NULL);
    g_timeout_add(300,wm_restart,NULL);
}

/* Twice as it was, then without the compositor, then no more: something that
 * crashes it every time must not keep the desktop flashing. A quiet minute
 * starts the count again. */
static gboolean wm_restart(gpointer unused) {
    (void)unused;
    if(wm_current())return G_SOURCE_REMOVE;
    gint64 now=g_get_monotonic_time();
    if(now-wm_failed_at>60*G_USEC_PER_SEC)wm_failures=0;
    wm_failed_at=now;
    wm_failures++;
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    XDeleteProperty(d,DefaultRootWindow(d),XInternAtom(d,"_XDESX_LIVE_STATE",False));
    XFlush(d);
    if(wm_failures>3) {
        g_printerr("xdesx-wm ended %d times, not started again\n",wm_failures);
        wm_plain=TRUE;
        wm_notify(T("窗口管理器已停止"),T("应用仍在运行，但窗口无法移动或切换。请先保存工作，再重新打开桌面。"));
        return G_SOURCE_REMOVE;
    }
    if(wm_failures==3 && !wm_plain) {
        g_setenv("XDESX_WM_MODE","wm",TRUE);
        wm_degraded();
    }
    const char *layers=g_strcmp0(g_getenv("XDESX_WM_MODE"),"layers")?NULL:"--layers";
    g_autoptr(GSubprocess) child=g_subprocess_new(G_SUBPROCESS_FLAGS_NONE,NULL,"./bin/xdesx-wm",layers,NULL);
    g_printerr("xdesx-wm ended, restart %d %s%s\n",wm_failures,layers?"with layers":"without layers",child?"":" failed");
    if(child)g_subprocess_wait_async(child,NULL,wm_exited,NULL);
    else g_timeout_add(300,wm_restart,NULL);
    return G_SOURCE_REMOVE;
}

static GdkFilterReturn wm_event(GdkXEvent *raw,GdkEvent *unused,gpointer data) {
    (void)unused;(void)data;
    XEvent *e=raw;
    if(wm_check && e->type==DestroyNotify && e->xdestroywindow.window==wm_check) {
        wm_check=None;
        /* Leave a moment for the X server to release what it held. */
        g_timeout_add(300,wm_restart,NULL);
    }
    return GDK_FILTER_CONTINUE;
}

static void wm_guard(void) {
    if(g_getenv("XDESX_WM_START_FAILED"))wm_degraded();
    GdkDisplay *display=gdk_display_get_default();
    wm_check=wm_current();
    gdk_window_add_filter(NULL,wm_event,NULL);
    gdk_x11_display_error_trap_push(display);
    if(wm_check)XSelectInput(GDK_DISPLAY_XDISPLAY(display),wm_check,StructureNotifyMask);
    /* It can also have ended since session.sh saw it ready. */
    if(gdk_x11_display_error_trap_pop(display) || !wm_check) {
        wm_check=None;
        g_timeout_add(300,wm_restart,NULL);
    }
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
    if(live_button)gtk_widget_set_sensitive(live_button,!wm_plain && wm_probe_state!=PROBE_RUNNING);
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
    const char *status=live_state==2 && gpu?T("统一 GPU 合成已启用。"):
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
