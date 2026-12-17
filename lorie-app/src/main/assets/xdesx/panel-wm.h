#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

/* Only the known layers markers may be changed by this preference. */
static const char wm_once[]="run/xdesx-wm-once";
static const char wm_always[]="config/xdesx-wm";
static const char wm_block[]="config/xdesx-wm-compat";
enum { WM_COMPAT, WM_ONCE, WM_ALWAYS, WM_AUTO };

static int wm_marker(const char *path) {
    char data[8];
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0)return errno==ENOENT?0:-1;
    ssize_t n=read(fd,data,sizeof(data));
    close(fd);
    return ((n==6 || (n==7 && data[6]=='\n')) && !memcmp(data,"layers",6))?1:-1;
}

static int wm_request(void) {
    int once=wm_marker(wm_once),always=wm_marker(wm_always);
    if(once<0 || always<0 || (once && always))return -1;
    struct stat st;
    int block=lstat(wm_block,&st);
    if((block==0 && (!S_ISREG(st.st_mode) || st.st_size)) || (block<0 && errno!=ENOENT))return -1;
    return once?WM_ONCE:always?WM_ALWAYS:block==0?WM_COMPAT:WM_AUTO;
}

static gboolean wm_set_request(int mode) {
    int old=wm_request();
    if(old<0 || mode<WM_COMPAT || mode>WM_AUTO)return FALSE;
    if(old==mode)return TRUE;
    const char *previous=old==WM_ALWAYS?wm_always:old==WM_ONCE?wm_once:NULL;
    /* A one-shot trial must still return to a compatible desktop. The
     * independent block also protects the phone's recovery choice. */
    gboolean created=FALSE;
    if(mode==WM_ONCE || mode==WM_COMPAT) {
        int fd=open(wm_block,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
        if(fd>=0){close(fd);created=TRUE;}
        else if(errno!=EEXIST)return FALSE;
    }
    const char *target=mode==WM_ONCE?wm_once:mode==WM_ALWAYS?wm_always:NULL;
    if(target) {
        int fd=open(target,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
        if(fd<0)goto failed;
        gboolean ok=write(fd,"layers\n",7)==7;
        if(close(fd)!=0 || !ok){unlink(target);goto failed;}
    }
    if(previous && unlink(previous)!=0){
        if(target)unlink(target);
        goto failed;
    }
    if((mode==WM_AUTO || mode==WM_ALWAYS) && unlink(wm_block)!=0 && errno!=ENOENT)return FALSE;
    return TRUE;
failed:
    if(created)unlink(wm_block);
    return FALSE;
}

static const char *wm_hint(int mode) {
    if(mode<0)return T("无法更改启动设置。请检查是否已有其他启动请求。");
    if(mode==WM_AUTO)return T("仅在已验证的有线外屏上自动启用新桌面。切屏时保留当前窗口。");
    if(mode==WM_ONCE)return T("下次仅试用一次，之后恢复兼容桌面。请先保存工作再退出桌面。");
    if(mode==WM_ALWAYS)return T("下次起使用新桌面。若显示异常，请在手机的更多菜单选择桌面显示恢复。");
    return T("下次启动使用兼容桌面。更改设置不会关闭当前窗口。");
}

static void wm_changed(GtkComboBox *combo,GtkLabel *hint);
static void wm_sync(GtkComboBox *combo,GtkLabel *hint,gboolean ok) {
    int saved=wm_request();
    g_signal_handlers_block_by_func(combo,wm_changed,hint);
    gtk_combo_box_set_active(combo,MAX(0,saved));
    g_signal_handlers_unblock_by_func(combo,wm_changed,hint);
    gtk_widget_set_sensitive(GTK_WIDGET(combo),saved>=0);
    gtk_label_set_text(hint,wm_hint(ok?saved:-1));
}

static void wm_changed(GtkComboBox *combo,GtkLabel *hint) {
    wm_sync(combo,hint,wm_set_request(gtk_combo_box_get_active(combo)));
}

static void wm_mapped(GtkWidget *combo,GtkLabel *hint) {
    /* The phone can reset this preference while Settings remains open. */
    wm_sync(GTK_COMBO_BOX(combo),hint,TRUE);
}

/* Shares the one-start request with DesktopExperiment. Never overwrite or
 * cancel a different diagnostic, or a startup choice saved by the user. */
static const char gpu_once[]="run/xdesx-wm-b14";
static const char gpu_request[]="layers,gpu";

static int gpu_pending(void) {
    char value[sizeof(gpu_request)];
    int fd=open(gpu_once,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd<0) return errno==ENOENT?0:-1;
    struct stat st;
    gboolean owned=!fstat(fd,&st) && S_ISREG(st.st_mode) &&
        read(fd,value,sizeof(value))==(ssize_t)sizeof(gpu_request)-1 &&
        !memcmp(value,gpu_request,sizeof(gpu_request)-1);
    close(fd);
    return owned?1:-1;
}

static void gpu_toggled(GtkToggleButton *button,GtkComboBox *combo);
static void gpu_sync(GtkComboBox *combo,GtkToggleButton *button) {
    int pending=gpu_pending(),mode=wm_request();
    g_signal_handlers_block_by_func(button,gpu_toggled,combo);
    gtk_toggle_button_set_active(button,pending==1);
    g_signal_handlers_unblock_by_func(button,gpu_toggled,combo);
    gtk_widget_set_sensitive(GTK_WIDGET(button),pending==1 || (!pending && mode>=0 && mode!=WM_ONCE));
    gtk_widget_set_sensitive(GTK_WIDGET(combo),!pending && mode>=0);
}

static void gpu_toggled(GtkToggleButton *button,GtkComboBox *combo) {
    if(gtk_toggle_button_get_active(button)) {
        int mode=wm_request();
        if(mode>=0 && mode!=WM_ONCE) {
            int fd=open(gpu_once,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
            if(fd>=0) {
                gboolean ok=write(fd,gpu_request,sizeof(gpu_request)-1)==(ssize_t)sizeof(gpu_request)-1;
                if(close(fd)!=0 || !ok)unlink(gpu_once);
            }
        }
    } else if(gpu_pending()==1) unlink(gpu_once);
    gpu_sync(combo,button);
}

/* The user vouches for the wired output this desktop was started on, after
 * seeing it work. DesktopWindowMode hashes the phone, its Android version, the
 * display and its mode: a change of any of them asks for a new confirmation. */
static GtkWidget *enroll_button,*enroll_hint;
static unsigned long live_state;
static gboolean wm_lost;

static char *enroll_path(void) {
    const char *id=g_getenv("XDESX_WM_PROFILE");
    if(!id || strlen(id)!=64 || strspn(id,"0123456789abcdef")!=64)return NULL;
    return g_strconcat("config/verified-",id,NULL);
}

static void enroll_toggled(GtkToggleButton *button,GtkComboBox *combo);
static void enroll_refresh(void) {
    if(!enroll_button)return;
    g_autofree char *path=enroll_path();
    int saved=path?wm_marker(path):-1;
    /* Only independent layers on the normal path prove what auto would start. */
    gboolean works=live_state==2 && !wm_lost && g_strcmp0(g_getenv("XDESX_WM_GPU"),"1");
    g_signal_handlers_block_matched(enroll_button,G_SIGNAL_MATCH_FUNC,0,0,NULL,enroll_toggled,NULL);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(enroll_button),saved==1);
    g_signal_handlers_unblock_matched(enroll_button,G_SIGNAL_MATCH_FUNC,0,0,NULL,enroll_toggled,NULL);
    gtk_widget_set_sensitive(enroll_button,saved==1 || (!saved && works));
    gtk_label_set_text(GTK_LABEL(enroll_hint),
        saved==1?T("已记住这台外屏。更换外屏、分辨率、刷新率或升级系统后需要重新确认。"):
        !saved && works?T("确认窗口、菜单和全屏都正常后再勾选。只对启动本次桌面时连接的外屏生效。"):
        T("请先在有线外屏上试用新桌面。独立窗口正常启用后，可在这里记住这台外屏。"));
}

static void enroll_toggled(GtkToggleButton *button,GtkComboBox *combo) {
    g_autofree char *path=enroll_path();
    if(path && gtk_toggle_button_get_active(button)) {
        int fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
        if(fd>=0) {
            gboolean ok=write(fd,"layers\n",7)==7;
            if(close(fd)!=0 || !ok)unlink(path);
            /* A one-start trial leaves the compatible choice behind, which
             * would silently defeat the box just ticked. */
            else if(wm_request()==WM_COMPAT)gtk_combo_box_set_active(combo,WM_AUTO);
        }
    } else if(path && wm_marker(path)==1)unlink(path);
    enroll_refresh();
}

static void enroll_closed(GtkWidget *button,gpointer data) {
    (void)data;
    if(enroll_button==button)enroll_button=enroll_hint=NULL;
}

/* A window manager that dies leaves the applications alive on the X server,
 * without frames or focus. The panel outlives it and sees its check window go,
 * so the compatible manager can adopt them without ending the desktop. */
static Window wm_check;
static GtkWidget *wm_notice;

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

/* Minimised windows are unmapped, and a starting window manager only adopts
 * mapped ones. Show them again rather than losing them without a task button. */
static void wm_show_iconic(void) {
    GdkDisplay *display=gdk_display_get_default();
    Display *d=GDK_DISPLAY_XDISPLAY(display);
    Atom name=XInternAtom(d,"WM_STATE",False);
    Window root,parent,*windows=NULL;
    unsigned int count=0;
    gdk_x11_display_error_trap_push(display);
    if(XQueryTree(d,DefaultRootWindow(d),&root,&parent,&windows,&count))for(unsigned int i=0;i<count;i++) {
        Atom type=None;int format=0;unsigned long n=0,left;unsigned char *data=NULL;
        if(XGetWindowProperty(d,windows[i],name,0,2,False,name,&type,&format,&n,&left,&data)==Success &&
                type==name && format==32 && n && *(unsigned long *)data==IconicState)XMapWindow(d,windows[i]);
        if(data)XFree(data);
    }
    if(windows)XFree(windows);
    XSync(d,False);
    gdk_x11_display_error_trap_pop_ignored(display);
}

static gboolean wm_takeover(gpointer unused) {
    (void)unused;
    if(wm_current())return G_SOURCE_REMOVE;
    wm_show_iconic();
    g_autoptr(GSubprocess) child=g_subprocess_new(G_SUBPROCESS_FLAGS_NONE,NULL,"./bin/xfwm4","--compositor=on",NULL);
    g_printerr("xdesx-wm ended, compatible window manager %s\n",child?"started":"unavailable");
    wm_lost=TRUE;
    g_unsetenv("XDESX_WM_MODE");
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    XDeleteProperty(d,DefaultRootWindow(d),XInternAtom(d,"_XDESX_LIVE_STATE",False));
    XFlush(d);
    /* The user never chose this manager by hand: do not start it again by
     * itself. An explicit choice of every start stays as it is. */
    if(!g_strcmp0(g_getenv("XDESX_WM_AUTO"),"1") && wm_request()==WM_AUTO)wm_set_request(WM_COMPAT);
    live_state=0;
    enroll_refresh();
    if(!child)return G_SOURCE_REMOVE;
    wm_notice=gtk_message_dialog_new(NULL,0,GTK_MESSAGE_WARNING,GTK_BUTTONS_CLOSE,"%s",T("已切换到兼容桌面"));
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(wm_notice),"%s",
        T("新窗口管理器意外退出，打开的窗口仍然保留。如果显示异常，请先保存工作，再重新打开桌面。"));
    g_signal_connect(wm_notice,"response",G_CALLBACK(gtk_widget_destroy),NULL);
    g_signal_connect(wm_notice,"destroy",G_CALLBACK(gtk_widget_destroyed),&wm_notice);
    gtk_widget_show(wm_notice);
    return G_SOURCE_REMOVE;
}

static GdkFilterReturn wm_event(GdkXEvent *raw,GdkEvent *unused,gpointer data) {
    (void)unused;(void)data;
    XEvent *e=raw;
    if(wm_check && e->type==DestroyNotify && e->xdestroywindow.window==wm_check) {
        wm_check=None;
        /* Leave a moment for the X server to release what it held. */
        g_timeout_add(300,wm_takeover,NULL);
    }
    return GDK_FILTER_CONTINUE;
}

static void wm_guard(void) {
    GdkDisplay *display=gdk_display_get_default();
    wm_check=wm_current();
    gdk_window_add_filter(NULL,wm_event,NULL);
    gdk_x11_display_error_trap_push(display);
    if(wm_check)XSelectInput(GDK_DISPLAY_XDISPLAY(display),wm_check,StructureNotifyMask);
    /* It can also have ended since session.sh saw it ready. */
    if(gdk_x11_display_error_trap_pop(display) || !wm_check) {
        wm_check=None;
        g_timeout_add(300,wm_takeover,NULL);
    }
}

static GtkWidget *wm_startup(GtkWidget *box) {
    const char *title=T("窗口管理器");
    gtk_box_pack_start(GTK_BOX(box),notification_label(title),FALSE,FALSE,0);
    GtkWidget *combo=settings_combo(gtk_combo_box_text_new());
    atk_object_set_name(gtk_widget_get_accessible(combo),title);
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo),"compat",T("兼容桌面 · xfwm4"));
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo),"once",T("新桌面 · 仅下次启动"));
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo),"always",T("新桌面 · 每次启动"));
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo),"auto",T("自动 · 按外屏选择"));
    gtk_widget_set_halign(combo,GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box),combo,FALSE,FALSE,0);
    GtkWidget *hint=notification_label("");
    gtk_box_pack_start(GTK_BOX(box),hint,FALSE,FALSE,0);
    g_signal_connect(combo,"changed",G_CALLBACK(wm_changed),hint);
    g_signal_connect(combo,"map",G_CALLBACK(wm_mapped),hint);
    wm_mapped(combo,GTK_LABEL(hint));
    enroll_button=gtk_check_button_new_with_label(T("在这台外屏上自动使用新桌面"));
    enroll_hint=notification_label("");
    gtk_box_pack_start(GTK_BOX(box),enroll_button,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(box),enroll_hint,FALSE,FALSE,0);
    g_signal_connect_object(enroll_button,"toggled",G_CALLBACK(enroll_toggled),combo,0);
    g_signal_connect(enroll_button,"destroy",G_CALLBACK(enroll_closed),NULL);
    enroll_refresh();
    GtkWidget *gpu=gtk_check_button_new_with_label(T("统一 GPU 合成（实验，仅下次启动）"));
    gtk_box_pack_start(GTK_BOX(box),gpu,FALSE,FALSE,0);
    g_signal_connect_object(gpu,"toggled",G_CALLBACK(gpu_toggled),combo,0);
    g_signal_connect_object(combo,"changed",G_CALLBACK(gpu_sync),gpu,G_CONNECT_AFTER);
    g_signal_connect_object(combo,"map",G_CALLBACK(gpu_sync),gpu,G_CONNECT_AFTER);
    gpu_sync(GTK_COMBO_BOX(combo),GTK_TOGGLE_BUTTON(gpu));
    if(wm_lost)
        gtk_box_pack_start(GTK_BOX(box),notification_label(T("新窗口管理器意外退出，本次已改用兼容桌面。")),FALSE,FALSE,0);
    else if(g_getenv("XDESX_WM_START_FAILED"))
        gtk_box_pack_start(GTK_BOX(box),notification_label(T("新窗口管理器启动失败，本次已使用兼容桌面。")),FALSE,FALSE,0);
    return combo;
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
    if(live_button)gtk_widget_set_sensitive(live_button,!wm_lost && wm_probe_state!=PROBE_RUNNING);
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
    enroll_refresh();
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

static void wm_settings(GtkWidget *box,gboolean layers) {
    gtk_box_pack_start(GTK_BOX(box),notification_label(T("在「桌面与窗口」中选择下次启动的窗口管理器。")),FALSE,FALSE,0);
    if(!layers)return;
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
