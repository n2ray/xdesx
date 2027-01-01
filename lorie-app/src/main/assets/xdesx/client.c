#include <X11/Xlib.h>
#include <X11/Xlib-xcb.h>
#include <X11/Xcursor/Xcursor.h>
#include <X11/Xatom.h>
#include <X11/XKBlib.h>
#include <X11/keysym.h>
#include <X11/Xutil.h>
#include <xkbcommon/xkbcommon.h>
#include <xcb/dri3.h>
#include <arpa/inet.h>
#include <errno.h>
#include <sys/un.h>
#include <sys/random.h>
#include <stddef.h>
#include <limits.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static int event(int fd, unsigned kind, unsigned x, unsigned y) {
    uint32_t msg[] = {htonl(kind), htonl(x), htonl(y)};
    return send(fd, msg, sizeof(msg), MSG_NOSIGNAL) == sizeof(msg);
}
#include "window-wheel.h"
#include "window-resize.h"

/* A different process owns each Android proxy. Their FocusIn messages can
 * arrive at Android out of order. Timestamp before querying X so a sleeping
 * client can't take focus back from a more recent, verified owner. Keep x
 * nonzero on entry, zero on exit, as in the original op 9 protocol. */
static int editor_focus(Display *d, Window win, int fd, int focused) {
    if (!focused) return event(fd,9,0,0);
    struct timespec sample={0};
    clock_gettime(CLOCK_MONOTONIC,&sample);
    Window current;
    int revert;
    if (!XGetInputFocus(d,&current,&revert) || current!=win) return 1;
    uint64_t stamp=(uint64_t)sample.tv_sec*1000000000u+sample.tv_nsec;
    return event(fd,9,1u+(unsigned)(stamp>>32),(unsigned)stamp);
}

static void activate_proxy(Display *d, Window win) {
    XEvent msg = {0};
    msg.xclient = (XClientMessageEvent){.type=ClientMessage,.window=win,
        .message_type=XInternAtom(d,"_NET_ACTIVE_WINDOW",False),.format=32};
    msg.xclient.data.l[0]=2; // launcher activation, also restores an iconic window
    XSendEvent(d,DefaultRootWindow(d),False,SubstructureRedirectMask|SubstructureNotifyMask,&msg);
    XFlush(d);
}

static void window_icon(Display *d, Window w, const char *title_file) {
    char filename[PATH_MAX], raw[PATH_MAX];
    if (snprintf(filename,sizeof(filename),"%s.icon",title_file)>=(int)sizeof(filename)) return;
    FILE *meta=fopen(filename,"r");
    if (!meta) return;
    int found=fgets(raw,sizeof(raw),meta)!=NULL;
    fclose(meta);
    FILE *image=found?fopen(raw,"rb"):NULL;
    if (!image) return;
    uint32_t pixels[4096];
    if (fread(pixels,sizeof(*pixels),4096,image)==4096) {
        unsigned long icon[4098]={64,64};
        for (int i=0;i<4096;i++) icon[i+2]=ntohl(pixels[i]);
        XChangeProperty(d,w,XInternAtom(d,"_NET_WM_ICON",False),XA_CARDINAL,32,PropModeReplace,(unsigned char*)icon,4098);
    }
    fclose(image);
}
// A Linux launch may map a new window or be handed to an existing process via D-Bus.
// Only match a normal application window carrying this launch's ID/PID; for applications
// that expose neither, allow the active window of an explicitly matching WM_CLASS.
static unsigned char *property(Display *d, Window w, Atom key, Atom type, int format, unsigned long *n) {
    unsigned long rest;
    int actual_format;
    Atom actual_type;
    unsigned char *data=NULL;
    *n=0;
    if (XGetWindowProperty(d,w,key,0,4096,False,type,&actual_type,&actual_format,n,&rest,&data)!=Success
            || actual_format!=format || !*n) {
        if(data) XFree(data);
        *n=0;
        return NULL;
    }
    return data;
}
static unsigned long first_property(Display *d, Window w, Atom key, Atom type) {
    unsigned long n;
    unsigned long *words=(unsigned long*)property(d,w,key,type,32,&n);
    unsigned long value=words?words[0]:0;
    if(words) XFree(words);
    return value;
}
static int match_startup(Display *d, Window w, Atom startup, const char *id) {
    unsigned long n;
    unsigned char *s=property(d,w,startup,AnyPropertyType,8,&n);
    int match=s && n==strlen(id) && !memcmp(s,id,n);
    if(s) XFree(s);
    return match;
}
static int tolerate_closed_window(Display *d,XErrorEvent *e) {
    return 0; // A window may disappear between enumeration and reading its properties.
}
static int fullscreen_linux(const char *id, const char *pid_text, const char *wmclass) {
    unsigned long pid=strtoul(pid_text,NULL,10);
    if(!*id || !pid) return 2;
    Display *d=XOpenDisplay(NULL);
    if(!d) return 1;
    XSetErrorHandler(tolerate_closed_window);
    Window root=DefaultRootWindow(d);
    Atom clients=XInternAtom(d,"_NET_CLIENT_LIST_STACKING",False), active=XInternAtom(d,"_NET_ACTIVE_WINDOW",False);
    Atom startup=XInternAtom(d,"_NET_STARTUP_ID",False), owner=XInternAtom(d,"WM_CLIENT_LEADER",False);
    Atom pid_atom=XInternAtom(d,"_NET_WM_PID",False), type=XInternAtom(d,"_NET_WM_WINDOW_TYPE",False);
    Atom normal=XInternAtom(d,"_NET_WM_WINDOW_TYPE_NORMAL",False), state=XInternAtom(d,"_NET_WM_STATE",False);
    Atom full=XInternAtom(d,"_NET_WM_STATE_FULLSCREEN",False);
    Window target=None;
    for(int pass=0;pass<80 && !target;pass++) {
        unsigned long count;
        Window *list=(Window*)property(d,root,clients,XA_WINDOW,32,&count);
        Window top=first_property(d,root,active,XA_WINDOW), fallback=None;
        for(unsigned long i=count;i>0;i--) {
            Window w=list[i-1], transient;
            Atom kind=first_property(d,w,type,XA_ATOM);
            if((kind && kind!=normal) || XGetTransientForHint(d,w,&transient)) continue;
            if(match_startup(d,w,startup,id) || first_property(d,w,pid_atom,XA_CARDINAL)==pid) { target=w; break; }
            Window leader=first_property(d,w,owner,XA_WINDOW);
            if(leader && match_startup(d,leader,startup,id)) { target=w; break; }
            if(w==top && pass>=12 && *wmclass) {
                XClassHint hint={0};
                if(XGetClassHint(d,w,&hint)) {
                    if((hint.res_name && !strcasecmp(hint.res_name,wmclass)) ||
                            (hint.res_class && !strcasecmp(hint.res_class,wmclass))) fallback=w;
                    if(hint.res_name) XFree(hint.res_name);
                    if(hint.res_class) XFree(hint.res_class);
                }
            }
        }
        if(list) XFree(list);
        if(!target) target=fallback;
        if(!target) usleep(200000);
    }
    if(target) {
        XEvent message={0};
        message.xclient=(XClientMessageEvent){.type=ClientMessage,.window=target,.message_type=state,.format=32};
        message.xclient.data.l[0]=1; // _NET_WM_STATE_ADD, also idempotent for an existing window
        message.xclient.data.l[1]=full;
        message.xclient.data.l[3]=2;
        XSendEvent(d,root,False,SubstructureNotifyMask|SubstructureRedirectMask,&message);
        message.xclient.message_type=active;
        message.xclient.data.l[0]=2;
        message.xclient.data.l[1]=CurrentTime;
        message.xclient.data.l[3]=0;
        XSendEvent(d,root,False,SubstructureNotifyMask|SubstructureRedirectMask,&message);
    }
    XCloseDisplay(d);
    return target?0:1;
}

/* The X window owns the remote sprite. Decorations, other windows and letterbox
 * margins inherit their usual cursor; no cursor pixels enter the video frame. */
struct picture_cursor {
    Cursor shape;
    int left,top,right,bottom,applied;
};
static void cursor_at(Display *d,Window win,struct picture_cursor *c,int x,int y) {
    int inside=c->shape && x>=c->left && x<c->right && y>=c->top && y<c->bottom;
    if(inside==c->applied)return;
    XDefineCursor(d,win,inside?c->shape:None);
    c->applied=inside;
    XFlush(d);
}
static void read_picture_cursor(int fd,uint32_t bytes,Display *d,Window win,struct picture_cursor *c) {
    uint32_t hdr[8];
    if(bytes<sizeof(hdr) || recv(fd,hdr,sizeof(hdr),MSG_WAITALL)!=sizeof(hdr))return;
    for(int i=0;i<8;i++)hdr[i]=ntohl(hdr[i]);
    unsigned width=hdr[4],height=hdr[5];
    if(width>512 || height>512 || bytes!=sizeof(hdr)+4*width*height)return;
    Cursor next=None;
    if(width && height){
        if(hdr[6]>=width || hdr[7]>=height)return;
        XcursorImage *im=XcursorImageCreate(width,height);
        if(!im)return;
        size_t len=width*height*sizeof(*im->pixels);
        if(recv(fd,im->pixels,len,MSG_WAITALL)==(ssize_t)len){
            im->xhot=hdr[6];im->yhot=hdr[7];
            for(unsigned i=0;i<width*height;i++)im->pixels[i]=ntohl(im->pixels[i]);
            next=XcursorImageLoadCursor(d,im);
        }
        XcursorImageDestroy(im);
        if(!next)return;
    }
    Cursor old=c->shape;
    c->shape=next;c->applied=-1;
    c->left=(int)hdr[0];c->top=(int)hdr[1];c->right=(int)hdr[2];c->bottom=(int)hdr[3];
    Window root,child;
    int rx,ry,x,y;unsigned mask;
    if(!XQueryPointer(d,win,&root,&child,&rx,&ry,&x,&y,&mask))x=y=INT_MIN;
    cursor_at(d,win,c,x,y);
    if(old)XFreeCursor(d,old);
}

/* Android frames come on one stream per window. ImageReader cycles through a few buffers: each is
 * imported once, and copied straight into the window. Android keeps the
 * last shown image until the next frame is acknowledged, so Expose copies it again. */
#include "window-buffers.h"
static struct android_buffer buffers[8];
static int nbuffers, shown=-1;
static struct resize_hold resize_hold;
static void forget_buffers(Display *d) {
    for (int i=0;i<nbuffers;i++) XFreePixmap(d,buffers[i].pix);
    nbuffers=0; shown=-1;
}
/* A message is op, width, height, id (two words): 1 shows buffer id, 2 imports the AHardwareBuffer handle
 * that follows as id and shows it, 3 forgets every buffer, 4 trims all but the last acknowledged id.
 * A shown frame gives *fence, a sync_file the X
 * server signals when its GPU is done with everything so far, this copy included; the ack waits for it.
 * Nonzero: the stream is unusable. */
static int android_frame(Display *d,xcb_connection_t *conn,Window win,GC gc,int stream,int *fence,int w,int h) {
    uint32_t msg[5];
    if (recv(stream,msg,sizeof(msg),MSG_WAITALL)!=sizeof(msg)) return 1;
    unsigned op=ntohl(msg[0]);
    int fw=(int)ntohl(msg[1]), fh=(int)ntohl(msg[2]), b=0;
    uint64_t id=(uint64_t)ntohl(msg[3])<<32 | ntohl(msg[4]);
    if (op==3) { forget_buffers(d); return 0; }
    if (op==4) { trim_android_buffers(d,buffers,&nbuffers,&shown,id); return 0; }
    while (b<nbuffers && buffers[b].id!=id) b++;
    if (op==2) {
        if (b<nbuffers || nbuffers==8 || fw<=0 || fh<=0 || fw>32767 || fh>32767) return 1;
        xcb_pixmap_t pix=xcb_generate_id(conn);
        int fd=dup(stream); // the X server reads the handle from it; XCB closes it
        if (fd<0) return 1;
        xcb_generic_error_t *error=xcb_request_check(conn,xcb_dri3_pixmap_from_buffers_checked(conn,pix,win,1,fw,fh,
            fw*4,0,0,0,0,0,0,0,24,32,0x58443333,&fd));
        if (error) { fprintf(stderr,"DRI3 import failed: %d\n",error->error_code); free(error); return 1; }
        struct timeval none={0}; // the X server set a receive timeout on the shared socket
        setsockopt(stream,SOL_SOCKET,SO_RCVTIMEO,&none,sizeof(none));
        buffers[nbuffers++]=(struct android_buffer){id,pix,fw,fh};
    } else if (op!=1 || b==nbuffers || buffers[b].w!=fw || buffers[b].h!=fh) return 1;
    /* A resize and a submitted Android frame travel on independent sockets.
     * Drain old-size frames and their fences without replacing the snapshot. */
    shown=fw==w && fh==h ? b : -1;
    if (shown>=0) {
        XCopyArea(d,buffers[b].pix,win,gc,0,0,fw,fh,0,0);
        release_resize(d,win,&resize_hold);
    }
    XFlush(d); // the copy must reach the server before the xcb request whose fence covers it
    xcb_dri3_buffers_from_pixmap_reply_t *reply=xcb_dri3_buffers_from_pixmap_reply(conn,
        xcb_dri3_buffers_from_pixmap(conn,buffers[b].pix),NULL);
    if (!reply) { fprintf(stderr,"X server gave no release fence\n"); return 1; }
    int *fds=xcb_dri3_buffers_from_pixmap_reply_fds(conn,reply);
    for (int i=1;i<reply->nfd;i++) close(fds[i]);
    *fence=reply->nfd?fds[0]:-1;
    free(reply);
    return *fence<0;
}

static int resize_preflight(const char *menu,const char *id,const char *title,const char *identity,const char *key) {
    char config[PATH_MAX], revision[40];
    const char *titles=strrchr(title,'/');
    if(!titles || strchr(identity,'/')) return 0;
    int n=snprintf(config,sizeof(config),"%.*s/../config/android-dpi/%s",(int)(titles-title),title,identity);
    if(n<0 || n>=(int)sizeof(config)) return 0;
    FILE *f=fopen(config,"r");
    if(!f) return errno==ENOENT;
    int revised=fscanf(f,"%*d %*d %39s",revision)==1;
    fclose(f);
    if(!revised) return 1;
    int fd=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    if(fd<0) return 0;
    struct sockaddr_un addr={.sun_family=AF_UNIX};
    strcpy(addr.sun_path+1,menu);
    char request[80], reply=0;
    n=snprintf(request,sizeof(request),"resize-open %s %s\n",id,key);
    if(connect(fd,(void*)&addr,offsetof(struct sockaddr_un,sun_path)+1+strlen(menu))==0 &&
            send(fd,request,n,MSG_NOSIGNAL)==n) (void)read(fd,&reply,1);
    close(fd);
    return reply=='2'?2:reply=='1';
}

int main(int argc, char **argv) {
    if(argc==5 && !strcmp(argv[1],"--linux-fullscreen")) return fullscreen_linux(argv[2],argv[3],argv[4]);
    if (argc == 2 && strcmp(argv[1], "--check-display") == 0) {
        Display *probe = XOpenDisplay(NULL);
        if (!probe) return 1;
        XCloseDisplay(probe);
        return 0;
    }
    if (argc < 3 || argc > 5) return 2;
    int fixed1080=0, fullscreen=0, windowed=0;
    for (int i=3; i<argc; i++) {
        if (!strcmp(argv[i],"--fixed-1080") && !strncmp(argv[1],"mac-",4)) fixed1080=1;
        else if (!strcmp(argv[i],"--fullscreen") && !windowed) fullscreen=1;
        else if (!strcmp(argv[i],"--windowed") && !fullscreen) windowed=1;
        else return 2;
    }
    const char *menu = getenv("XDESK_MENU"), *tmp = getenv("TMPDIR");
    unsigned char random[16];
    char key[33], path[108], request[160];
    if (!menu || !tmp || strlen(menu)>95 || strlen(argv[1])>12 || getrandom(random,sizeof(random),0)!=16) return 1;
    for (int i=0;i<16;i++) snprintf(key+2*i,3,"%02x",random[i]);
    if (snprintf(path,sizeof(path),"%s/xdesx-%s",tmp,key)>=(int)sizeof(path)) return 1;
    Display *d = XOpenDisplay(NULL);
    if (!d) return 1;
    unsigned num_mask = XkbKeysymToModifiers(d, XK_Num_Lock);
    unsigned scroll_mask = XkbKeysymToModifiers(d, XK_Scroll_Lock);
    int w = 800, h = fixed1080 ? 450 : 560;
    // A running app moves into this window: open at its size, and never restart it.
    const char *size_wanted = getenv("XDESX_SIZE");
    int tw, th, takeover = size_wanted && sscanf(size_wanted,"%dx%d",&tw,&th)==2 && tw>0 && th>0 && tw<=8192 && th<=8192;
    if (takeover) { w = tw; h = th; }
    Window win = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, w, h, 0, 0, 0); // the origin: the WM places it
    // Keep the overlap even before ConfigureNotify reaches this client.
    XSetWindowAttributes gravity={.bit_gravity=NorthWestGravity};
    XChangeWindowAttributes(d,win,CWBitGravity,&gravity);
    char identity[256]="xdesx.app",metadata[PATH_MAX];
    snprintf(metadata,sizeof(metadata),"%s.class",argv[2]);
    FILE *identity_file=fopen(metadata,"r");
    if (!identity_file) return 1;
    int have_identity = fgets(identity,sizeof(identity),identity_file) != NULL;
    fclose(identity_file);
    if (!have_identity) return 1;
    // Reserve the package before asking Android to create its task. The X server
    // releases the selection when this client exits, including failed launches.
    Atom activate = XInternAtom(d, "_XDESX_ACTIVATE", False);
    const int mac_session = !strncmp(identity,"xdesx.mac.",10);
    int restart=1;
    if(!takeover && argv[1][0]>='0' && argv[1][0]<='9'){
        restart=resize_preflight(menu,argv[1],argv[2],identity,key);
        if(!restart) return 1;
    }
    if (strcmp(identity,"xdesx.mac") != 0) {
        char name[sizeof(identity) + 32];
        snprintf(name,sizeof(name),"_XDESX_ANDROID_PACKAGE_%s",identity);
        Atom selection = XInternAtom(d,name,False);
        if(restart==2){
            for(int i=0;i<100 && XGetSelectionOwner(d,selection)!=None;i++) usleep(50000);
            if(XGetSelectionOwner(d,selection)!=None) return 1;
        }
        XGrabServer(d);
        Window owner = XGetSelectionOwner(d,selection);
        if (owner == None) {
            XSetSelectionOwner(d,selection,win,CurrentTime);
        } else {
            XEvent msg = {0};
            msg.xclient = (XClientMessageEvent){.type=ClientMessage,.window=owner,.message_type=activate,.format=32};
            msg.xclient.data.l[0]=fullscreen;
            XSendEvent(d,owner,False,NoEventMask,&msg);
        }
        XUngrabServer(d);
        XFlush(d);
        if (owner != None) { XCloseDisplay(d); return 0; }
    }
    struct sockaddr_un addr={.sun_family=AF_UNIX};
    strcpy(addr.sun_path,path);
    int listener=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    if (listener<0 || bind(listener,(void*)&addr,sizeof(addr)) || listen(listener,4)) return 1;
    int notify=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    memset(addr.sun_path,0,sizeof(addr.sun_path));
    strcpy(addr.sun_path+1,menu);
    const char *mode=fullscreen?"hdmi:":"";
    if(windowed && !strncmp(argv[1],"mac-",4)) mode="win:"; // override the saved Mac fullscreen preference
    int size=snprintf(request,sizeof(request),"%s %s%s\n",key,mode,argv[1]);
    if (notify<0 || connect(notify,(void*)&addr,offsetof(struct sockaddr_un,sun_path)+1+strlen(menu)) ||
            write(notify,request,size)!=size) { unlink(path); return 1; }
    close(notify);
    struct pollfd start = { listener, POLLIN, 0 };
    if (poll(&start, 1, 30000) <= 0) { unlink(path); return 1; }
    int ctrl = accept(listener, NULL, NULL);
    if (ctrl < 0) return 1;
    char title[512]="Android";
    FILE *label=fopen(argv[2],"r");
    if (label) { if (!fgets(title,sizeof(title),label)) strcpy(title,"Android"); fclose(label); }
    XChangeProperty(d,win,XInternAtom(d,"_XDESX_KEY",False),XA_STRING,8,PropModeReplace,(unsigned char*)key,32);
    XClassHint hint={identity,identity};
    XSetClassHint(d,win,&hint);
    window_icon(d,win,argv[2]);
    XStoreName(d, win, title);
    XChangeProperty(d, win, XInternAtom(d,"_NET_WM_NAME",False),XInternAtom(d,"UTF8_STRING",False),
                    8, PropModeReplace,(unsigned char *)title,strlen(title));
    if (windowed || getenv("XDESX_QUIET")) { // the user did not open it: it asks not to take the focus
        unsigned long never=0;
        XChangeProperty(d,win,XInternAtom(d,"_NET_WM_USER_TIME",False),XA_CARDINAL,32,PropModeReplace,(unsigned char *)&never,1);
    }
    char *names[]={"WM_DELETE_WINDOW","_XDESX_NATIVE_FULLSCREEN","WM_PROTOCOLS","WM_STATE"};
    Atom atoms[4];
    if (!XInternAtoms(d,names,4,False,atoms)) return 1;
    Atom del=atoms[0],full=atoms[1],wm=atoms[2],wm_state=atoms[3],protocols[]={del,full};
    XSetWMProtocols(d,win,protocols,2);
    int minimized=0, deferred_focus=0;
    struct picture_cursor cursor={0};
    XSelectInput(d, win, ExposureMask | EnterWindowMask | FocusChangeMask | PropertyChangeMask | StructureNotifyMask | PointerMotionMask | ButtonPressMask | ButtonReleaseMask | KeyPressMask | KeyReleaseMask);
    struct window_wheel wheel={0};
    int smooth=select_window_wheel(d,win,&wheel);
    uint32_t initial_aspect[2];
    if(recv(ctrl,initial_aspect,sizeof(initial_aspect),MSG_WAITALL)!=sizeof(initial_aspect))return 1;
    int aw=fixed1080?16:(int)ntohl(initial_aspect[0]);
    int ah=fixed1080?9:(int)ntohl(initial_aspect[1]);
    if(aw>0 && ah>0 && aw<=32767 && ah<=32767){
        XSizeHints hints={0};
        hints.flags=PAspect;
        if(fixed1080){hints.flags|=PResizeInc;hints.width_inc=16;hints.height_inc=9;}
        hints.min_aspect.x=hints.max_aspect.x=aw;
        hints.min_aspect.y=hints.max_aspect.y=ah;
        XSetWMNormalHints(d,win,&hints);
    }
    // Identify this proxy over the control socket. Mix in the process-specific
    // key so a reused XID cannot silently inherit a previous proxy's lease.
    uint32_t nonce=(uint32_t)random[0]<<24 | (uint32_t)random[1]<<16 |
                   (uint32_t)random[2]<<8 | (uint32_t)random[3];
    if (!initial_aspect[0] && (int32_t)ntohl(initial_aspect[1])==-14 &&
            !event(ctrl,14,(uint32_t)win ^ nonce,0)) return 1;
    // Negotiate once, before the first resize creates the ImageReader.
    if (XInternAtom(d,"_XDESX_CPU_FRAMES",True)!=None && !event(ctrl,15,1,0)) return 1;
    // Reserve the X identity, but let the window manager place the window only when first shown.
    int awaiting_return=fullscreen;
    if (awaiting_return) {
        if (!event(ctrl,1,w,h)) return 1;
    } else XMapWindow(d, win);
    XFlush(d);
    xcb_connection_t *conn = XGetXCBConnection(d);
    XGCValues no_exposures = {.graphics_exposures = False};
    GC gc = XCreateGC(d, win, GCGraphicsExposures, &no_exposures);
    int mapped=0, stream=-1, fence=-1;
    struct pollfd fds[] = {{ConnectionNumber(d), POLLIN, 0}, {listener, POLLIN, 0}, {ctrl, POLLIN, 0},
                           {-1, POLLIN, 0}, {-1, POLLIN, 0}}; // the frame stream, the pending release fence
    for (;;) {
        while (XPending(d)) {
            XEvent e;
            XNextEvent(d, &e);
            if (smooth && e.type==GenericEvent && e.xcookie.extension==wheel.opcode && XGetEventData(d,&e.xcookie)) {
                XIDeviceEvent *input=e.xcookie.data;
                if (input->evtype==XI_Motion) cursor_at(d,win,&cursor,(int)input->event_x,(int)input->event_y);
                int ok=window_wheel_event(ctrl,&wheel,input);
                XFreeEventData(d,&e.xcookie);
                if (!ok) return 1;
                continue;
            }
            if (e.xany.window==win && (e.type==FocusIn || e.type==FocusOut)) {
                int entering=e.type==FocusIn, mode=e.xfocus.mode;
                if ((!entering && mode==NotifyGrab) || (entering && mode==NotifyUngrab)) {
                    // A grab under a held mouse button is a drag of the window: no use for the keyboard.
                    Window r,child; int rx,ry,wx,wy; unsigned held=0;
                    XQueryPointer(d,DefaultRootWindow(d),&r,&child,&rx,&ry,&wx,&wy,&held);
                    if (!event(ctrl,11,!entering,(held&(Button1Mask|Button2Mask|Button3Mask))!=0)) return 1;
                    if (entering && deferred_focus) {
                        deferred_focus=0;
                        if (!editor_focus(d,win,ctrl,1)) return 1;
                    }
                } else if ((mode==NotifyNormal || mode==NotifyWhileGrabbed) &&
                        e.xfocus.detail!=NotifyInferior) {
                    // Alt+Tab can preview multiple X windows before the grab ends.
                    // Raise an Android task and its IME only for the final owner.
                    deferred_focus=entering && mode==NotifyWhileGrabbed;
                    if (!deferred_focus && !editor_focus(d,win,ctrl,entering)) return 1;
                }
            }
            if (e.type==ClientMessage && e.xclient.message_type==activate && e.xclient.format==32) {
                activate_proxy(d,win);
                if (e.xclient.data.l[0]==1 && !event(ctrl,10,0,0)) return 1;
            }
            if (e.type==ClientMessage && e.xclient.message_type==wm && e.xclient.format==32) {
                if ((Atom)e.xclient.data.l[0]==del) {
                    // The control and frame sockets have independent readers.
                    // Remove the window immediately, but keep the frame socket
                    // alive until Android has observed CLOSE and closed control.
                    XDestroyWindow(d,win);
                    XFlush(d);
                    if (!event(ctrl,0,0,0)) return 1;
                    struct pollfd closing={ctrl,0,0}; // HUP only; bound an unresponsive peer
                    return poll(&closing,1,1000)>0 ? 0 : 1;
                }
                if ((Atom)e.xclient.data.l[0]==full && !event(ctrl,7,0,0)) return 1;
            }
            if (e.type==PropertyNotify && e.xproperty.atom==wm_state) {
                Atom type; int format; unsigned long count, remaining; unsigned char *data=NULL;
                if (XGetWindowProperty(d,win,wm_state,0,2,False,wm_state,&type,&format,&count,&remaining,&data)==Success && format==32 && count) {
                    int hidden=((long*)data)[0]==IconicState;
                    if (hidden!=minimized && !event(ctrl,8,hidden,0)) return 1;
                    minimized=hidden;
                }
                if(data) XFree(data);
            }
            if (!mapped && e.type==MapNotify) {
                XWindowAttributes attr;
                if (!XGetWindowAttributes(d,win,&attr)) return 1;
                w=attr.width;h=attr.height;mapped=1;
                if (!event(ctrl,1,w,h)) return 1;
            }
            if (mapped && e.type == ConfigureNotify && (w != e.xconfigure.width || h != e.xconfigure.height)) {
                // A pointer event in between must still use the corresponding size.
                while (XEventsQueued(d,QueuedAlready)) {
                    XEvent next;
                    XPeekEvent(d,&next);
                    if (next.type!=ConfigureNotify || next.xconfigure.window!=win) break;
                    XNextEvent(d,&e);
                }
                if (w==e.xconfigure.width && h==e.xconfigure.height) continue;
                hold_resize(d,win,&resize_hold,shown>=0?buffers[shown].pix:None,w,h,
                            e.xconfigure.width,e.xconfigure.height);
                w = e.xconfigure.width; h = e.xconfigure.height;
                shown=-1;
                if (!event(ctrl, 1, w, h)) return 1;
            }
            if (e.type==Expose && shown>=0)
                XCopyArea(d,buffers[shown].pix,win,gc,e.xexpose.x,e.xexpose.y,e.xexpose.width,e.xexpose.height,
                          e.xexpose.x,e.xexpose.y);
            if (e.type==EnterNotify) {
                cursor_at(d,win,&cursor,e.xcrossing.x,e.xcrossing.y);
                if (smooth) wheel_baseline(d,&wheel);
            }
            if (e.type==MotionNotify)cursor_at(d,win,&cursor,e.xmotion.x,e.xmotion.y);
            if (e.type == MotionNotify && !event(ctrl,6,e.xmotion.x,e.xmotion.y)) return 1;
            if (e.type == ButtonPress || e.type == ButtonRelease) {
                unsigned b=e.xbutton.button;
                if (b<=7 && !event(ctrl,(e.type==ButtonPress?16:32)+b,e.xbutton.x,e.xbutton.y)) return 1;
            }
            if (e.type == MappingNotify) {
                XRefreshKeyboardMapping(&e.xmapping);
                num_mask = XkbKeysymToModifiers(d, XK_Num_Lock);
                scroll_mask = XkbKeysymToModifiers(d, XK_Scroll_Lock);
            }
            if (e.type == KeyPress || e.type == KeyRelease) {
                unsigned consumed;
                KeySym sym = NoSymbol;
                // A VNC keysym names the actual symbol, including the active group, Shift and AltGr.
                XkbLookupKeySym(d, e.xkey.keycode, e.xkey.state, &consumed, &sym);
                // Match the fullscreen sender's Unicode encoding for legacy X11
                // text keysyms. Keep Latin-1, dead keys, keypad and modifiers intact.
                if (mac_session && sym > 0xff && sym < 0xfd00) {
                    uint32_t cp = xkb_keysym_to_utf32(sym);
                    if (cp > 0xff) sym = 0x01000000u | cp;
                }
                unsigned locks = !!(e.xkey.state & LockMask)
                    | (!!(e.xkey.state & num_mask) << 1) | (!!(e.xkey.state & scroll_mask) << 2);
                unsigned scan_and_locks = (e.xkey.keycode - 8) | (locks << 16);
                if (!event(ctrl, e.type == KeyPress ? 4 : 5, scan_and_locks, sym)) return 1;
            }
        }
        if (poll(fds, 5, -1) < 0) { if (errno == EINTR) continue; return 1; }
        if (fds[2].revents & POLLIN) {
            uint32_t aspect[2];
            if (recv(ctrl, aspect, sizeof(aspect), MSG_WAITALL) != sizeof(aspect)) return 0;
            int aw = ntohl(aspect[0]), ah = ntohl(aspect[1]);
            if (aw == -1 && ah == 0) {
                if (awaiting_return) {
                    awaiting_return=0;
                    XMapWindow(d,win);
                }
                activate_proxy(d,win);
                continue;
            }
            if (aw > 0 && aw < ah && ah <= 32767) {
                XSizeHints hints = {0};
                hints.flags = PAspect;
                hints.min_aspect.x = hints.max_aspect.x = aw;
                hints.min_aspect.y = hints.max_aspect.y = ah;
                XSetWMNormalHints(d, win, &hints);
                int width = ((long)h * aw + ah / 2) / ah;
                if (width > 0 && width != w) XResizeWindow(d, win, width, h);
                XFlush(d);
            }
        }
        if ((fds[2].revents & (POLLERR|POLLHUP|POLLNVAL)) || (fds[0].revents & (POLLERR|POLLHUP))) return 0;
        if (fds[4].revents) { // Android may reuse the buffers shown before the last frame
            close(fence);
            fence=fds[4].fd=-1;
            fds[3].fd=stream; // listen for the next frame again
            // Legacy senders accept any one-byte ACK. This client also accepts op 4.
            if (send(stream,"\2",1,MSG_NOSIGNAL)!=1) return 1;
        }
        if (fds[3].revents && fence<0) { // one frame at a time: Android waits for the ack
            if (android_frame(d,conn,win,gc,stream,&fence,w,h)) return 1;
            fds[4].fd=fence;
            if (fence>=0) fds[3].fd=-1; // a hangup or early data would wake poll at once until the fence signals
        }
        if (!(fds[1].revents & POLLIN)) continue;
        int peer = accept(listener, NULL, NULL);
        uint32_t header[2];
        if (peer < 0 || recv(peer, header, sizeof(header), MSG_WAITALL) != sizeof(header)) return 1;
        uint32_t kind = ntohl(header[0]);
        if (kind == 0) read_picture_cursor(peer,ntohl(header[1]),d,win,&cursor);
        if (kind == 0xffffffffu && ntohl(header[1]) == 1 && stream < 0) {
            stream = fds[3].fd = peer; // the frame stream, for this window's life
            continue;
        }
        close(peer);
    }
}
