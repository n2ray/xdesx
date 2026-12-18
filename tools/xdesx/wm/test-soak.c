/* Random window life on test-wm.sh's private Xvfb: programs open, close, crash, minimize, maximize and go fullscreen
 * in any order. After each round the manager must agree with the programs on every window, and at the end it must hold
 * no more of the X server than before. usage: test-soak path-to-wm [rounds] [seed] */
#define _POSIX_C_SOURCE 200809L
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/XRes.h>
#include <dirent.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SLOTS 12
typedef struct { Window w; Display *own; bool shown, iconic, full; } Slot;
static Display *d;
static Window root, anchor;
static pid_t manager;
static Slot slots[SLOTS];
static int width, height, round_no;
static unsigned seed = 1;
static char why[160], last_ops[SLOTS][80];

static void cleanup(void) { if (manager > 0) { kill(manager,SIGKILL); waitpid(manager,NULL,0); } }
static void fail(const char *what, int line) {
    fprintf(stderr,"FAIL test-soak.c:%d round %d seed %u: %s %s\n",line,round_no,seed,what,why);
    exit(1);
}
#define CHECK(x) do { if (!(x)) fail(#x,__LINE__); } while (0)
#define AWAIT(x) do { int n=5000; while (!(x)) { if (!--n || waitpid(manager,NULL,WNOHANG)) fail(#x,__LINE__); \
    nanosleep(&(struct timespec){.tv_nsec=1000000},NULL); } } while (0)

static Atom atom(const char *name) { return XInternAtom(d,name,False); }
static int rnd(int n) { return (int)((unsigned)rand()%(unsigned)n); }

/* Asking about a window that has just gone is part of this test. */
static int ignore(Display *display, XErrorEvent *e) { (void)display; (void)e; return 0; }

static int list(Window w, const char *name, Atom type, unsigned long *out, int max) {
    Atom actual; int format; unsigned long n=0, after; unsigned char *data=NULL;
    if (XGetWindowProperty(d,w,atom(name),0,max,False,type,&actual,&format,&n,&after,&data)!=Success) return 0;
    if (actual!=type || format!=32) n=0;
    if (n) memcpy(out,data,n*sizeof(long));
    if (data) XFree(data);
    return (int)n;
}
static bool in(unsigned long x, const unsigned long *set, int n) {
    for (int i=0;i<n;i++) if (set[i]==x) return true;
    return false;
}
static bool has(Window w, const char *state) {
    unsigned long set[32];
    return in(atom(state),set,list(w,"_NET_WM_STATE",XA_ATOM,set,32));
}
static void request(Window w, const char *type, long a, long b, long c) {
    XEvent e={.xclient={.type=ClientMessage,.window=w,.message_type=atom(type),.format=32,.data.l={a,b,c}}};
    XSendEvent(d,root,False,SubstructureRedirectMask|SubstructureNotifyMask,&e);
}
static bool fills(Window w) {
    XWindowAttributes a; Window unused; int x=0,y=0;
    return XGetWindowAttributes(d,w,&a) && XTranslateCoordinates(d,w,root,0,0,&x,&y,&unused) &&
        !x && !y && a.width==width && a.height==height;
}

#define SAME(x,i) do { if (!(x)) { snprintf(why,sizeof(why),"(window %d: %s; its operations:%s)",i,#x,(i)<0 ? "" : last_ops[i]); \
    return false; } } while (0)
/* The same windows in the client list and in the stack, each in the state its program left it in. */
static bool agrees(void) {
    unsigned long clients[64], stack[64], state[2], active;
    int n=list(root,"_NET_CLIENT_LIST",XA_WINDOW,clients,64), want=1;
    SAME(list(root,"_NET_CLIENT_LIST_STACKING",XA_WINDOW,stack,64)==n,-1);
    for (int i=0;i<n;i++) SAME(in(clients[i],stack,n),-1);
    for (int i=0;i<SLOTS;i++) {
        Slot *s=&slots[i];
        if (!s->w) continue;
        SAME(in(s->w,clients,n)==s->shown,i);
        if (!s->shown) continue;
        want++;
        SAME(list(s->w,"WM_STATE",atom("WM_STATE"),state,2)>0,i);
        SAME((state[0]==IconicState)==s->iconic,i);
        SAME(has(s->w,"_NET_WM_STATE_FULLSCREEN")==s->full,i);
        SAME(!s->full || s->iconic || fills(s->w),i);
    }
    SAME(n==want && in(anchor,clients,n),-1);
    if (list(root,"_NET_ACTIVE_WINDOW",XA_WINDOW,&active,1) && active) {
        SAME(in(active,clients,n),-1);
        for (int i=0;i<SLOTS;i++) SAME(slots[i].w!=active || !slots[i].iconic,i);
    }
    *why=0;
    return true;
}
/* Requests of one connection reach the manager in order, so once this one shows, it has seen all before it. */
static void settle(void) {
    static bool above;
    above=!above;
    request(anchor,"_NET_WM_STATE",above,(long)atom("_NET_WM_STATE_ABOVE"),0);
    AWAIT(has(anchor,"_NET_WM_STATE_ABOVE")==above);
}

static void note(Slot *s, const char *op) {
    char *log=last_ops[s-slots];
    if (strlen(log)>60) memmove(log,log+20,strlen(log+20)+1);
    strcat(log,op);
}
static void create(Slot *s) {
    /* Every third program has its own connection, to crash with. */
    s->own=rnd(3) ? NULL : XOpenDisplay(NULL);
    Display *c=s->own ? s->own : d;
    int w=120+rnd(400), h=80+rnd(300);
    s->w=XCreateSimpleWindow(c,root,rnd(width),rnd(height),(unsigned)w,(unsigned)h,0,0,0x336699);
    Atom protocols[]={atom("WM_DELETE_WINDOW"),atom("WM_TAKE_FOCUS")};
    if (rnd(2)) XSetWMProtocols(c,s->w,protocols,1+rnd(2));
    if (!rnd(4)) {
        XSizeHints hints={.flags=PMinSize|PMaxSize,.min_width=w,.max_width=w,.min_height=h,.max_height=h};
        XSetWMNormalHints(c,s->w,&hints);
    }
    Slot *owner=&slots[rnd(SLOTS)];
    if (!rnd(4) && owner->w && owner!=s && owner->shown && !owner->iconic) {
        XSetTransientForHint(c,s->w,owner->w);
        note(s," dialog");
    }
    XStoreName(c,s->w,"soak");
    /* Most windows get the manager's title bar and resize targets, which it must clean up. It wants a class for that. */
    if (rnd(4)) XSetClassHint(c,s->w,&(XClassHint){.res_name="soak",.res_class="Soak"});
    XMapWindow(c,s->w);
    XSync(c,False);
    s->shown=true; s->iconic=s->full=false;
}
static void destroy(Slot *s) {
    if (s->own) {
        /* The next connection may get the same window numbers. Requests still queued for the old window would then
         * reach the new one, which no manager can tell apart, so let them through first. */
        settle();
        XCloseDisplay(s->own);
    } else XDestroyWindow(d,s->w);
    *s=(Slot){0};
    last_ops[s-slots][0]=0;
}
static void act(Slot *s) {
    if (!s->w) { create(s); return; }
    if (!s->shown) { if (rnd(2)) destroy(s); else { note(s," map"); XMapWindow(d,s->w); s->shown=true; s->iconic=s->full=false; } return; }
    if (s->iconic) {
        if (rnd(3)) { note(s," restore"); request(s->w,"_NET_ACTIVE_WINDOW",2,CurrentTime,0); s->iconic=false; } else destroy(s);
        return;
    }
    int op=rnd(8);
    static const char *names[]={" destroy"," full"," full"," max"," move"," focus"," minimize"," raise"};
    note(s,names[op]);
    switch (op) {
    case 0: destroy(s); break;
    case 1: case 2: s->full=!s->full; request(s->w,"_NET_WM_STATE",s->full,(long)atom("_NET_WM_STATE_FULLSCREEN"),0); break;
    case 3: request(s->w,"_NET_WM_STATE",2,(long)atom("_NET_WM_STATE_MAXIMIZED_VERT"),(long)atom("_NET_WM_STATE_MAXIMIZED_HORZ")); break;
    case 4: XMoveResizeWindow(d,s->w,rnd(width),rnd(height),(unsigned)(100+rnd(500)),(unsigned)(80+rnd(400))); break;
    case 5: request(s->w,"_NET_ACTIVE_WINDOW",2,CurrentTime,0); break;
    case 6: XIconifyWindow(d,s->w,DefaultScreen(d)); s->iconic=true; break;
    case 7: XStoreName(d,s->w,rnd(2) ? "soak" : "a much longer title than before, 很长的标题"); XRaiseWindow(d,s->w); break;
    }
}

/* Counts by kind, so that a leak names itself. */
static int resources(bool compare) {
    static struct { Atom kind; int count; } first[64];
    unsigned long check=0; int n=0, sum=0; XResType *types=NULL;
    CHECK(list(root,"_NET_SUPPORTING_WM_CHECK",XA_WINDOW,&check,1)==1);
    CHECK(XResQueryClientResources(d,check,&n,&types));
    CHECK(n<=64);
    for (int i=0;i<n;i++) {
        int count=(int)types[i].count, was=0;
        sum+=count;
        if (!compare) { first[i].kind=types[i].resource_type; first[i].count=count; continue; }
        for (int j=0;j<64;j++) if (first[j].kind==types[i].resource_type) was=first[j].count;
        if (was!=count) {
            char *name=XGetAtomName(d,types[i].resource_type);
            fprintf(stderr,"%s %d -> %d\n",name,was,count);
            XFree(name);
        }
    }
    XFree(types);
    return sum;
}
static int files(void) {
    char path[64]; int n=0;
    snprintf(path,sizeof(path),"/proc/%d/fd",(int)manager);
    DIR *dir=opendir(path);
    if (!dir) return 0;
    while (readdir(dir)) n++;
    closedir(dir);
    return n;
}
static void clear_all(void) {
    for (int i=0;i<SLOTS;i++) if (slots[i].w) destroy(&slots[i]);
    /* The first round destroys the title bars, the second lets go of their pictures. */
    settle();
    settle();
    AWAIT(agrees());
}

int main(int argc, char **argv) {
    int rounds=argc>2 ? atoi(argv[2]) : 200;
    if (argc>3) seed=(unsigned)strtoul(argv[3],NULL,10);
    srand(seed);
    CHECK(argc>1 && (d=XOpenDisplay(NULL)));
    XSetErrorHandler(ignore);
    root=DefaultRootWindow(d);
    width=DisplayWidth(d,DefaultScreen(d)); height=DisplayHeight(d,DefaultScreen(d));
    int ready[2];
    CHECK(!pipe(ready));
    atexit(cleanup);
    CHECK((manager=fork())>=0);
    if (!manager) {
        close(ConnectionNumber(d));
        dup2(ready[1],3);
        execl(argv[1],argv[1],"--layers","--ready-fd","3",(char *)NULL);
        _exit(127);
    }
    close(ready[1]);
    char word[6];
    CHECK(read(ready[0],word,6)==6);
    anchor=XCreateSimpleWindow(d,root,10,10,200,100,0,0,0);
    XMapWindow(d,anchor);
    AWAIT(agrees());

    /* The first rounds fill the manager's caches; what comes later must not add up. */
    int before=0, files_before=0, ops=0;
    for (round_no=1;round_no<=rounds;round_no++) {
        for (int i=0;i<20;i++,ops++) act(&slots[rnd(SLOTS)]);
        settle();
        AWAIT(agrees());
        if (round_no==rounds/4) { clear_all(); before=resources(false); files_before=files(); }
    }
    clear_all();
    int after=resources(true), files_after=files();
    printf("%d operations, X resources %d -> %d, files %d -> %d\n",ops,before,after,files_before,files_after);
    CHECK(after<=before && files_after<=files_before);
    puts("PASS random open, close, crash, minimize, maximize and fullscreen");
    return 0;
}
