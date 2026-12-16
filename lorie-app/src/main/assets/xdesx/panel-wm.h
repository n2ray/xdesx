#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

/* This request belongs to the next start. Leave a developer's P1 or unknown
 * marker alone, even if it appeared while Settings was open. */
static const char wm_once[]="run/xdesx-wm-once";
static int wm_request(void) {
    char data[8];
    int fd=open(wm_once,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0)return errno==ENOENT?0:-1;
    ssize_t n=read(fd,data,sizeof(data));
    close(fd);
    return ((n==6 || (n==7 && data[6]=='\n')) && !memcmp(data,"layers",6))?1:-1;
}

static gboolean wm_set_request(gboolean on) {
    if(!on)return wm_request()==1 && unlink(wm_once)==0;
    int fd=open(wm_once,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    if(fd<0)return FALSE;
    gboolean ok=write(fd,"layers\n",7)==7;
    if(close(fd)!=0 || !ok){
        unlink(wm_once);
        return FALSE;
    }
    return TRUE;
}

static const char *wm_hint(void) {
    return T("功能尚不完整。请保存工作后手动退出桌面。下次启动仅试用一次，再次启动将恢复原桌面。");
}

static gboolean wm_toggled(GtkSwitch *toggle,gboolean on,GtkLabel *hint) {
    if(wm_set_request(on)){
        gtk_label_set_text(hint,wm_hint());
        return FALSE;
    }
    int saved=wm_request();
    g_signal_handlers_block_by_func(toggle,wm_toggled,hint);
    gtk_switch_set_active(toggle,saved==1);
    gtk_switch_set_state(toggle,saved==1);
    g_signal_handlers_unblock_by_func(toggle,wm_toggled,hint);
    gtk_widget_set_sensitive(GTK_WIDGET(toggle),saved>=0);
    gtk_label_set_text(hint,T("无法更改试用设置。请检查是否已有其他启动请求。"));
    return TRUE;
}

/* A probe can outlive the settings window. The panel owns its status, and
 * rebuilding the page must not start a second copy or retain old widgets. */
static enum { PROBE_IDLE, PROBE_RUNNING, PROBE_DONE, PROBE_FAILED } wm_probe_state;
static GtkWidget *wm_probe_button,*wm_probe_hint;
static GtkWidget *live_button,*live_hint;
static Atom live_atom;
static unsigned long live_state;


static void wm_probe_refresh(void) {
    if(!wm_probe_button)return;
    const char *message;
    switch(wm_probe_state){
    case PROBE_RUNNING: message=T("正在测试 Android 图层…");break;
    case PROBE_DONE: message=T("测试已完成。请确认图形显示和消失是否正常。");break;
    case PROBE_FAILED: message=T("图层测试失败。请查看桌面日志。");break;
    default: message=T("桌面会短暂显示测试图形，用于检查图层显示，不测量性能。");break;
    }
    gboolean busy=live_state==1 || live_state==2;
    gtk_widget_set_sensitive(wm_probe_button,!busy && wm_probe_state!=PROBE_RUNNING);
    if(live_button)gtk_widget_set_sensitive(live_button,wm_probe_state!=PROBE_RUNNING);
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
    gtk_button_set_label(GTK_BUTTON(live_button),busy?T("切换到 XRender"):T("启用 Android 独立窗口"));
    const char *status=live_state==2?T("已启用 Android 独立窗口。移动静止窗口时复用画面。"):
        live_state==1?T("正在连接 Android 图层…"):
        live_state==3?T("已回到 XRender。请收起键盘并恢复默认缩放后重试。"):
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
    e.xclient.data.l[0]=live_state==1 || live_state==2?0:1;
    XSendEvent(d,root,False,SubstructureRedirectMask,&e);
    XFlush(d);
}

static void live_closed(GtkWidget *widget,gpointer data) {
    gdk_window_remove_filter(NULL,live_event,widget);
    if(widget==live_button){
        live_button=live_hint=NULL;
        live_state=0;
    }
}

static void wm_settings(GtkWidget *box,gboolean layers) {
    GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,12);
    const char *title=T("下次启动试用新窗口管理器");
    gtk_box_pack_start(GTK_BOX(row),notification_label(title),TRUE,TRUE,0);
    GtkWidget *toggle=gtk_switch_new();
    gtk_widget_set_valign(toggle,GTK_ALIGN_CENTER);
    atk_object_set_name(gtk_widget_get_accessible(toggle),title);
    int saved=wm_request();
    gtk_switch_set_active(GTK_SWITCH(toggle),saved==1);
    gtk_widget_set_sensitive(toggle,saved>=0);
    gtk_box_pack_end(GTK_BOX(row),toggle,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(box),row,FALSE,FALSE,0);
    GtkWidget *hint=notification_label(saved<0?T("无法更改试用设置。请检查是否已有其他启动请求。"):wm_hint());
    gtk_box_pack_start(GTK_BOX(box),hint,FALSE,FALSE,0);
    g_signal_connect(toggle,"state-set",G_CALLBACK(wm_toggled),hint);
    if(!layers)return;
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    live_atom=XInternAtom(d,"_XDESX_LIVE_STATE",False);
    XWindowAttributes attr;
    if(XGetWindowAttributes(d,DefaultRootWindow(d),&attr))
        XSelectInput(d,DefaultRootWindow(d),attr.your_event_mask|PropertyChangeMask);
    live_button=gtk_button_new();
    live_hint=notification_label("");
    gtk_widget_set_halign(live_button,GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box),live_button,FALSE,FALSE,0);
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
