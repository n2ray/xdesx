/* Run via test-panel-events.sh in a private working directory and Xvfb.
 * The panel code uses a real abstract Unix socket, GTK, and X11 properties.
 * Supply an active client and show the popup without starting a full WM. */
#define WNCK_I_KNOW_THIS_IS_UNSTABLE
#define XDESX_PANEL_TEST
#include <fcntl.h>
#include <sys/stat.h>
#include <gtk/gtk.h>
#include <libwnck/libwnck.h>
#include <gdk/gdkx.h>
#include <sys/stat.h>
#include <utime.h>

static WnckWindow *test_active;
static Window test_client;
static unsigned queries;
static unsigned mac_launches;
static gboolean mac_fullscreen;
static GString *startup_calls;
static gboolean capture_mac_launch(char **args) {
    if(g_strcmp0(args[0],"xdesx-window"))return FALSE;
    if(startup_calls) {
        for(int i=1;args[i];i++)if(i!=2)g_string_append_printf(startup_calls,"%s ",args[i]);
        return TRUE;
    }
    g_assert_cmpstr(args[1],==,"mac-0123abcd");
    g_assert_cmpstr(args[3],==,"--fixed-1080");
    g_assert_cmpstr(args[4],==,mac_fullscreen?"--fullscreen":NULL);
    mac_launches++;
    return TRUE;
}
#define g_spawn_async(cwd,args,...) (capture_mac_launch(args) || g_spawn_async(cwd,args,__VA_ARGS__))
static WnckWindow *test_fullscreen;
#define wnck_window_is_fullscreen(w) ((w)==test_fullscreen || wnck_window_is_fullscreen(w))
#define wnck_screen_get_active_window(s) test_active
#define wnck_window_get_xid(w) test_client
#define XGetWindowProperty(...) (++queries,XGetWindowProperty(__VA_ARGS__))
#include "../../lorie-app/src/main/assets/xdesx/panel.c"
#undef g_spawn_async

static void iterate(guint ms) {
    gint64 end=g_get_monotonic_time()+ms*1000;
    do {
        while(g_main_context_iteration(NULL,FALSE)) {}
        g_usleep(1000);
    } while(g_get_monotonic_time()<end);
}

// Render the real task button without artwork: the active mark must be
// centred with clear space on both sides, even for an urgent grouped task.
static void check_task_indicator(void) {
    Panel p={.css=gtk_css_provider_new()};
    GdkScreen *screen=gdk_screen_get_default();
    gtk_style_context_add_provider_for_screen(screen,GTK_STYLE_PROVIDER(p.css),GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    for(int dark=0;dark<=1;dark++) for(int scale=100;scale<=300;scale+=(scale<200?25:50)) {
        p.dark=dark; p.scale=scale;
        style_desktop(&p);
        GtkWidget *bar=gtk_window_new(GTK_WINDOW_POPUP),*btn=task_button(&p);
        gtk_widget_set_name(bar,"xdesx-bar");
        gtk_widget_set_size_request(btn,42*scale/100,42*scale/100);
        gtk_container_add(GTK_CONTAINER(bar),btn);
        gtk_widget_show_all(bar);
        for(int state=0;state<3;state++) {
            task_class(btn,"attention",state==1);
            task_class(btn,"active",state!=2);
            iterate(35);
            int w=gtk_widget_get_allocated_width(btn),h=gtk_widget_get_allocated_height(btn);
            cairo_surface_t *surface=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,w,h);
            cairo_t *cr=cairo_create(surface);
            gtk_widget_draw(btn,cr);
            cairo_surface_flush(surface);
            int x0=w,x1=-1,y0=h;
            for(int y=0;y<h;y++) {
                guint32 *row=(guint32*)(cairo_image_surface_get_data(surface)+y*cairo_image_surface_get_stride(surface));
                for(int x=0;x<w;x++) if(row[x]>>24) {
                    x0=MIN(x0,x); x1=MAX(x1,x); y0=MIN(y0,y);
                }
            }
            if(state==2) g_assert_cmpint(x1,==,-1);
            else {
                g_assert_cmpint(x0+x1,==,w-1);
                // Mismatched parity puts both round caps on half pixels.
                int length=(18*scale+50)/100,thickness=(3*scale+50)/100;
                g_assert_cmpint(x0,==,(w-length)/2);
                g_assert_cmpint(h-y0,==,thickness);
                for(int y=y0;y<h;y++) {
                    guint32 *row=(guint32*)(cairo_image_surface_get_data(surface)+y*cairo_image_surface_get_stride(surface));
                    for(int x=x0+thickness;x<=x1-thickness;x++) g_assert_cmpuint(row[x]>>24,==,255);
                }
            }
            cairo_destroy(cr);
            cairo_surface_destroy(surface);
        }
        gtk_widget_destroy(bar);
    }
    gtk_style_context_remove_provider_for_screen(screen,GTK_STYLE_PROVIDER(p.css));
    g_object_unref(p.css);
    puts("PASS centred active task indicator, light and dark, 100-300%");
}

static void check_menu_corners(void) {
    Panel p={.css=gtk_css_provider_new()};
    GdkScreen *screen=gdk_screen_get_default();
    gtk_style_context_add_provider_for_screen(screen,GTK_STYLE_PROVIDER(p.css),GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    for(int dark=1;dark>=0;dark--) for(int scale=100;scale<=150;scale+=50) {
        p.dark=dark; p.scale=scale;
        style_desktop(&p);
        GtkWidget *menu=g_object_ref_sink(gtk_menu_new());
        GtkStyleContext *style=gtk_widget_get_style_context(menu);
        /* Any transparent corner exposes the black backing window without a compositor. */
        cairo_surface_t *surface=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,96,64);
        cairo_t *cr=cairo_create(surface);
        gtk_render_background(style,cr,0,0,96,64);
        gtk_render_frame(style,cr,0,0,96,64);
        cairo_surface_flush(surface);
        for(int y=0;y<64;y+=63) {
            guint32 *row=(guint32*)(cairo_image_surface_get_data(surface)+y*cairo_image_surface_get_stride(surface));
            for(int x=0;x<96;x+=95) g_assert_cmpuint(row[x]>>24,==,255);
        }
        cairo_destroy(cr);
        cairo_surface_destroy(surface);
        gtk_widget_destroy(menu);
        g_object_unref(menu);
    }
    gtk_style_context_remove_provider_for_screen(screen,GTK_STYLE_PROVIDER(p.css));
    g_object_unref(p.css);
}

static GtkWidget *probe_page(void) {
    GtkWidget *page=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWidget *card=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);
    gtk_container_add(GTK_CONTAINER(page),card);
    wm_settings(card);
    return page;
}

static void check_probe(void) {
    GtkWidget *page=probe_page();
    gtk_button_clicked(GTK_BUTTON(wm_probe_button));
    g_assert_cmpint(wm_probe_state,==,PROBE_FAILED);
    g_assert_cmpint(mkdir("bin",0700),==,0);
    g_assert_cmpint(symlink("../test-panel-events","bin/xdesx-wm"),==,0);
    gtk_button_clicked(GTK_BUTTON(wm_probe_button));
    g_assert_cmpint(wm_probe_state,==,PROBE_RUNNING);
    gtk_widget_destroy(page);
    g_assert_null(wm_probe_button);
    page=probe_page();
    g_assert_false(gtk_widget_get_sensitive(wm_probe_button));
    gtk_button_clicked(GTK_BUTTON(wm_probe_button)); /* duplicate request */
    for(int i=0;i<200 && wm_probe_state==PROBE_RUNNING;i++)iterate(10);
    g_assert_cmpint(wm_probe_state,==,PROBE_DONE);
    g_assert_true(gtk_widget_get_sensitive(wm_probe_button));
    struct stat st;
    g_assert_cmpint(stat("probe",&st),==,0);
    g_assert_cmpint(st.st_size,==,1);
    gtk_button_clicked(GTK_BUTTON(wm_probe_button)); /* second child exits nonzero */
    for(int i=0;i<200 && wm_probe_state==PROBE_RUNNING;i++)iterate(10);
    g_assert_cmpint(wm_probe_state,==,PROBE_FAILED);
    g_assert_true(gtk_widget_get_sensitive(wm_probe_button));
    gtk_widget_destroy(page);
    puts("PASS asynchronous layer probe across settings reopen");
}

static void check_mac_connect(void) {
    const char *labels[]={"Connect","连接","連線"};
    int saved=ui_language;
    g_assert_cmpint(mkdir("run",0700),==,0);
    g_assert_true(g_file_set_contents("run/mac-hosts","0123abcd\tTest Mac\texample.invalid\tuser\t0\t1\t0\n",-1,NULL));
    for(int i=0;i<3;i++) {
        ui_language=i+1;
        mac_fullscreen=i==2;
        Panel p={.scale=100+i*50,.mac_open_full=mac_fullscreen,.mac_manager=gtk_window_new(GTK_WINDOW_TOPLEVEL),
            .mac_page=gtk_box_new(GTK_ORIENTATION_VERTICAL,0)};
        gtk_container_add(GTK_CONTAINER(p.mac_manager),p.mac_page);
        g_signal_connect(p.mac_manager,"destroy",G_CALLBACK(mac_manager_closed),&p);
        refresh_mac_settings(&p);
        GList *rows=gtk_container_get_children(GTK_CONTAINER(p.mac_page));
        GtkWidget *grid=g_list_nth_data(rows,1);
        GList *tiles=gtk_container_get_children(GTK_CONTAINER(grid));
        GtkWidget *child=tiles->data;
        GList *items=gtk_container_get_children(GTK_CONTAINER(gtk_bin_get_child(GTK_BIN(child))));
        GtkWidget *actions=g_list_last(items)->data;
        GList *buttons=gtk_container_get_children(GTK_CONTAINER(actions));
        GtkWidget *connect=buttons->data;
        g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(gtk_bin_get_child(GTK_BIN(connect)))),==,labels[i]);
        g_assert_nonnull(g_object_get_data(G_OBJECT(g_list_nth_data(buttons,2)),"device"));
        g_assert_cmpuint(g_list_length(buttons),==,4);
        g_assert_nonnull(g_object_get_data(G_OBJECT(g_list_nth_data(buttons,3)),"device"));
        mac_launches=0;
        gtk_button_clicked(GTK_BUTTON(connect));
        g_assert_cmpuint(mac_launches,==,1);
        if(mac_fullscreen)g_assert_null(p.mac_manager);
        else {
            g_signal_emit_by_name(grid,"child-activated",child);
            g_assert_cmpuint(mac_launches,==,1);
            g_object_set_data(G_OBJECT(child),"mac-connect-ms",NULL);
            g_signal_emit_by_name(grid,"child-activated",child);
            g_assert_cmpuint(mac_launches,==,2);
            mac_fullscreen=TRUE;
            gtk_button_clicked(GTK_BUTTON(g_list_nth_data(buttons,1)));
            g_assert_cmpuint(mac_launches,==,3);
            gtk_widget_destroy(p.mac_manager);
        }
        g_list_free(buttons);g_list_free(items);g_list_free(tiles);g_list_free(rows);
    }
    ui_language=saved;
    g_assert_cmpint(unlink("run/mac-hosts"),==,0);
    g_assert_cmpint(rmdir("run"),==,0);
    puts("PASS Mac Connect, card activation, duplicate suppression, fullscreen and three languages");
}

static Display *fake_wm(void) {
    Display *d=XOpenDisplay(NULL);
    Atom name=XInternAtom(d,"_NET_SUPPORTING_WM_CHECK",False);
    Window root=DefaultRootWindow(d),check=XCreateSimpleWindow(d,root,-1,-1,1,1,0,0,0);
    XChangeProperty(d,check,name,XA_WINDOW,32,PropModeReplace,(unsigned char *)&check,1);
    XChangeProperty(d,root,name,XA_WINDOW,32,PropModeReplace,(unsigned char *)&check,1);
    XSync(d,False);
    return d;
}

/* Every replacement ends at once here: the worst case. */
static void check_restart(void) {
    g_setenv("XDESX_WM_MODE","layers",TRUE);
    Display *wm=fake_wm();
    wm_guard();
    iterate(400);
    g_assert_false(g_file_test("restarts",G_FILE_TEST_EXISTS));
    XCloseDisplay(wm);
    for(int i=0;i<650 && wm_failures!=4;i++)iterate(10);
    g_assert_cmpuint(wm_failures,==,4);
    g_assert_cmpint(wm_mode,==,WM_PLAIN);
    g_assert_nonnull(wm_notice);
    g_assert_cmpuint(wm_timer,!=,0);
    gtk_dialog_response(GTK_DIALOG(wm_notice),GTK_RESPONSE_ACCEPT);
    wm_retry(NULL,NULL); /* duplicate click while the replacement is starting */
    for(int i=0;i<150 && wm_child;i++)iterate(10);
    g_autofree char *restarts=NULL;
    g_assert_true(g_file_get_contents("restarts",&restarts,NULL,NULL));
    g_assert_cmpstr(restarts,==,"LRPP");
    g_assert_cmpuint(wm_timer,!=,0);
    /* A new owner cancels the cooldown. Losing it after a quiet minute
     * budgets quick retries again, even if the old dialog was dismissed. */
    wm=fake_wm();
    iterate(100);
    g_assert_null(wm_notice);
    g_assert_cmpuint(wm_timer,==,0);
    g_assert_cmpuint(wm_check,!=,None);
    wm_ready_at-=61*G_USEC_PER_SEC;
    XCloseDisplay(wm);
    iterate(100);
    g_assert_cmpuint(wm_failures,==,1);
    wm=fake_wm();
    iterate(400);
    g_assert_cmpuint(wm_timer,==,0);
    g_assert_false(wm_child);
    gdk_window_remove_filter(NULL,wm_event,NULL);
    XCloseDisplay(wm);
    wm_check=None;
    puts("PASS window manager recovery, XRender, plain mode, manual retry, owner watch and cooldown");
}

static void mark_close(Display *d,Window w,unsigned long stamp) {
    XChangeProperty(d,w,close_pending,XA_CARDINAL,32,PropModeReplace,(unsigned char *)&stamp,1);
}

static void check_close(Display *d) {
    Display *app=XOpenDisplay(NULL); /* its own connection, so that ending it is visible */
    Window w=XCreateSimpleWindow(app,DefaultRootWindow(app),0,0,40,40,0,0,0);
    XSync(app,False);
    XSelectInput(d,w,PropertyChangeMask);
    close_guard();
    /* It cannot be asked to close: the question comes without the wait. */
    mark_close(d,w,6);iterate(100);
    g_assert_nonnull(close_dialog);
    gtk_dialog_response(GTK_DIALOG(close_dialog),GTK_RESPONSE_CANCEL);iterate(30);
    Atom ask=XInternAtom(app,"WM_DELETE_WINDOW",False);
    XSetWMProtocols(app,w,&ask,1);
    XSync(app,False);
    close_wait=60;
    mark_close(d,w,7);iterate(20);
    XDeleteProperty(d,w,close_pending);iterate(120);
    g_assert_null(close_dialog);
    /* The answer arrives while the question is open. */
    mark_close(d,w,8);iterate(150);
    g_assert_nonnull(close_dialog);
    XDeleteProperty(d,w,close_pending);iterate(30);
    g_assert_null(close_dialog);
    /* Waiting arms the next attempt and leaves the application alone. */
    mark_close(d,w,9);iterate(150);
    gtk_dialog_response(GTK_DIALOG(close_dialog),GTK_RESPONSE_CANCEL);iterate(30);
    g_assert_null(close_dialog);
    g_assert_cmpuint(close_stamp(w),==,0);
    XWindowAttributes attr;
    g_assert_true(XGetWindowAttributes(d,w,&attr));
    mark_close(d,w,10);iterate(150);
    gtk_dialog_response(GTK_DIALOG(close_dialog),GTK_RESPONSE_ACCEPT);iterate(50);
    g_assert_null(close_dialog);
    GdkDisplay *display=gdk_display_get_default();
    gdk_x11_display_error_trap_push(display);
    g_assert_false(XGetWindowAttributes(d,w,&attr));
    gdk_x11_display_error_trap_pop_ignored(display);
    close(ConnectionNumber(app)); /* Xlib would exit on a killed connection */
    gdk_window_remove_filter(NULL,close_event,NULL);
    puts("PASS unresponsive application: answer in time, late answer, wait and force quit");
}

static void count_click(GtkButton *button,unsigned *clicks) { (void)button;++*clicks; }

static void ask(Display *d,unsigned long what,unsigned long window) {
    unsigned long request[]={what,window,30,40};
    XChangeProperty(d,DefaultRootWindow(d),XInternAtom(d,"_XDESX_PANEL_REQUEST",False),XA_CARDINAL,32,
        PropModeReplace,(unsigned char *)request,4);
    iterate(30);
}

static void check_panel_request(Display *d) {
    unsigned clicks=0;
    GtkWidget *button=g_object_ref_sink(gtk_button_new());
    g_signal_connect(button,"clicked",G_CALLBACK(count_click),&clicks);
    gdk_window_add_filter(NULL,panel_request,button);
    ask(d,2,0);
    g_assert_cmpuint(clicks,==,1);
    ask(d,1,0x1234); /* gone before the panel got to it */
    ask(d,9,0);
    XDeleteProperty(d,DefaultRootWindow(d),XInternAtom(d,"_XDESX_PANEL_REQUEST",False));iterate(20);
    g_assert_cmpuint(clicks,==,1);
    /* libwnck takes its windows from these lists, there is no manager here. */
    Window root=DefaultRootWindow(d),w=XCreateSimpleWindow(d,root,0,0,90,60,0,0,0);
    Atom lists[]={XInternAtom(d,"_NET_CLIENT_LIST",False),XInternAtom(d,"_NET_CLIENT_LIST_STACKING",False)};
    XStoreName(d,w,"menu target");
    XMapWindow(d,w);
    for(int i=0;i<2;i++)XChangeProperty(d,root,lists[i],XA_WINDOW,32,PropModeReplace,(unsigned char *)&w,1);
    for(int i=0;i<50 && !wnck_window_get(w);i++)iterate(20);
    g_assert_nonnull(wnck_window_get(w));
    test_client=w;
    /* The notice of a launch: ends with a window of that name, not any other. */
    Panel p={.tasks=g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_HORIZONTAL,0)),
        .task_scroll=g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_HORIZONTAL,0)),
        .separator=g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_HORIZONTAL,0)),
        .starting=g_object_ref_sink(gtk_label_new(NULL))};
    WnckWindow *opened=wnck_window_get(w);
    task_starting(&p,"Calculator");
    g_assert_nonnull(strstr(gtk_label_get_text(GTK_LABEL(p.starting)),"Calculator"));
    g_assert_true(gtk_widget_get_visible(p.starting) && gtk_widget_get_visible(p.task_scroll));
    starting_active(&p,NULL);
    starting_active(&p,opened);
    g_assert_cmpuint(p.starting_timer,!=,0);
    task_starting(&p,"Menu Target");
    starting_active(&p,opened);
    g_assert_cmpuint(p.starting_timer,==,0);
    g_assert_false(gtk_widget_get_visible(p.starting) || gtk_widget_get_visible(p.task_scroll));
    task_starting(&p,"Calculator");
    task_opened(NULL,opened,&p);
    g_assert_cmpuint(p.starting_timer,==,0);
    g_object_unref(p.tasks);g_object_unref(p.task_scroll);g_object_unref(p.separator);g_object_unref(p.starting);
    puts("PASS launch notice until a window opens");
    ask(d,1,w);
    GtkWidget *menu=gtk_grab_get_current();
    g_assert_true(GTK_IS_MENU(menu));
    int x,y;
    gdk_window_get_origin(gtk_widget_get_window(gtk_widget_get_toplevel(menu)),&x,&y);
    g_assert_cmpint(x,==,30);
    g_assert_cmpint(y,==,41); /* under the one pixel asked for */
    gtk_menu_shell_cancel(GTK_MENU_SHELL(menu));iterate(50);
    g_assert_null(gtk_grab_get_current());
    for(int i=0;i<2;i++)XDeleteProperty(d,root,lists[i]);
    XDestroyWindow(d,w);iterate(50);
    test_client=None;
    gdk_window_remove_filter(NULL,panel_request,button);
    gtk_widget_destroy(button);
    g_object_unref(button);
    puts("PASS launcher and window menu requests from the window manager");
}

static int listen_menu(void) {
    g_autofree char *name=g_uuid_string_random();
    g_assert_true(g_setenv("XDESK_MENU",name,TRUE));
    int listener=socket(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK,0);
    struct sockaddr_un path={.sun_family=AF_UNIX};
    strcpy(path.sun_path+1,name);
    g_assert_cmpint(bind(listener,(void*)&path,offsetof(struct sockaddr_un,sun_path)+1+strlen(name)),==,0);
    g_assert_cmpint(listen(listener,16),==,0);
    return listener;
}

static void expect_action(int listener,const char *expected) {
    int fd=accept(listener,NULL,NULL);
    g_assert_cmpint(fd,>=,0);
    char request[64]={0};
    g_assert_cmpint(recv(fd,request,sizeof(request)-1,MSG_WAITALL),>,0);
    close(fd);
    g_assert_cmpstr(request,==,expected);
}

static void check_fullscreen(Panel *p,int listener) {
    GList *before=gtk_window_list_toplevels();
    test_active=test_fullscreen=(WnckWindow*)g_object_new(G_TYPE_OBJECT,NULL);
    update_fullscreen(p);
    expect_action(listener,"action x-fullscreen-on\n");
    update_fullscreen(p);
    GList *after=gtk_window_list_toplevels();
    g_assert_cmpuint(g_list_length(before),==,g_list_length(after));
    g_list_free(before);
    g_list_free(after);
    test_fullscreen=NULL;
    g_clear_object(&test_active);
    update_fullscreen(p);
    expect_action(listener,"action x-fullscreen-off\n");
    update_fullscreen(p);
    g_assert_cmpint(accept(listener,NULL,NULL),==,-1);
    puts("PASS fullscreen changes notify once and create no overlay");
}

static int accept_list(int listener) {
    int fd=accept(listener,NULL,NULL);
    g_assert_cmpint(fd,>=,0);
    char request[32]={0};
    g_assert_cmpint(recv(fd,request,sizeof(request),MSG_DONTWAIT),==,12);
    g_assert_cmpstr(request,==,"notify-list\n");
    return fd;
}

#define ROW_ID "01807604-46de-4bdd-9614-c51d107cf25b"
static void finish_list(int fd) {
    const char row[]="group\tApp\t" ROW_ID "\t1\tTitle\tPreview\t123456789\t1\t0\t\t0\n";
    g_assert_cmpint(send(fd,row,sizeof(row)-1,MSG_NOSIGNAL),==,sizeof(row)-1);
    close(fd);
    iterate(30);
}

static void check_notifications(Panel *p,int listener) {
    GtkWidget *bar=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    p->bell_art=gtk_button_new();
    gtk_container_add(GTK_CONTAINER(bar),p->bell_art);
    gtk_widget_show_all(bar);
    g_assert_cmpint(mkdir("run",0700),==,0);
    g_assert_true(g_file_set_contents("run/notify-state","1 1 0 0 1",-1,NULL));
    show_notifications(p->bell_art,p);
    NotifyPage *v=g_object_get_data(G_OBJECT(p->notification_popup),"notify-page");
    int fd=accept_list(listener);
    notification_refresh(p);
    g_assert_cmpint(accept(listener,NULL,NULL),==,-1);
    finish_list(fd);
    NotifyGroup *group=g_hash_table_lookup(v->groups,"group");
    g_assert_nonnull(group);
    NotifyRow *row=g_hash_table_lookup(group->by_id,ROW_ID);
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(row->text)),==,"Preview");

    // A late response can arrive before the policy change's file notification.
    notification_refresh(p);
    fd=accept_list(listener);
    g_assert_true(g_file_set_contents("run/notify-state","1 1 1 0 2",-1,NULL));
    finish_list(fd);
    g_assert_cmpuint(g_hash_table_size(v->groups),==,0);
    finish_list(accept_list(listener));
    group=g_hash_table_lookup(v->groups,"group");
    g_assert_nonnull(group);
    row=g_hash_table_lookup(group->by_id,ROW_ID);
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(row->text)),==,"");
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(row->title)),==,T("通知"));

    // A stream that never finishes must not extend the total deadline.
    notification_refresh(p);
    fd=accept_list(listener);
    for(int i=0;i<12 && v->read_watch;i++) {
        g_assert_cmpint(send(fd,"x",1,MSG_NOSIGNAL),==,1);
        iterate(100);
        if(i==0)g_assert_cmpuint(v->incoming->len,==,1);
    }
    g_assert_cmpuint(v->read_watch,==,0);
    g_assert_cmpuint(v->deadline,==,0);
    g_assert_null(v->incoming);
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(v->status)),==,T("暂时无法读取通知"));
    close(fd);

    notification_refresh(p);
    fd=accept_list(listener);
    g_assert_true(g_file_set_contents("run/notify-state","0 0 1 0 3",-1,NULL));
    notification_refresh(p);
    g_assert_cmpuint(g_hash_table_size(v->groups),==,0);
    g_assert_cmpuint(v->read_watch,==,0);
    g_assert_cmpint(recv(fd,(char[1]){0},1,MSG_DONTWAIT),==,0);
    close(fd);
    g_assert_true(g_file_set_contents("run/notify-state","1 1 0 0 4",-1,NULL));
    notification_refresh(p);
    fd=accept_list(listener);
    gtk_widget_destroy(p->notification_popup);
    g_assert_null(p->notification_popup);
    g_assert_cmpint(recv(fd,(char[1]){0},1,MSG_DONTWAIT),==,0);
    close(fd);
    iterate(1050);
    gtk_widget_destroy(bar);
    g_hash_table_unref(p->notify_expanded);
    puts("PASS asynchronous notifications, privacy, deadline, revoke and teardown");
}

static void check_anchor(Panel *p,Display *d) {
    test_client=XCreateSimpleWindow(d,DefaultRootWindow(d),20,40,120,80,0,0,0);
    test_active=(WnckWindow*)g_object_new(G_TYPE_OBJECT,NULL);
    p->anchor_atom=XInternAtom(d,"_XDESX_INSERTION_RECT",False);
    p->accessible_anchor_atom=XInternAtom(d,"_XDESX_ACCESSIBLE_INSERTION_RECT",False);
    queries=0;
    queue_anchor(p);iterate(5);
    g_assert_cmpuint(queries,==,2);
    anchor_geometry(test_active,p);iterate(5);
    g_assert_cmpuint(queries,==,2);
    GdkPoint click={3,4};
    g_object_set_data(G_OBJECT(test_active),"xdesx-last-click",&click);
    anchor_geometry(test_active,p);iterate(5);
    g_assert_cmpint(p->anchor_x,==,23);
    XEvent event={.xproperty={.type=PropertyNotify,.window=test_client,.atom=p->anchor_atom}};
    long rect[]={7,11,14};
    XChangeProperty(d,test_client,p->anchor_atom,XA_INTEGER,32,PropModeReplace,(unsigned char*)rect,3);
    anchor_event(&event,NULL,p);iterate(5);
    g_assert_cmpuint(queries,==,3);
    g_assert_cmpint(p->anchor_x,==,27);
    g_assert_cmpint(p->anchor_h,==,14);
    XMoveWindow(d,test_client,42,61);
    anchor_geometry(test_active,p);iterate(5);
    g_assert_cmpuint(queries,==,3);
    g_assert_cmpint(p->anchor_x,==,49);
    g_assert_cmpint(p->anchor_y,==,72);
    XDeleteProperty(d,test_client,p->anchor_atom);
    anchor_event(&event,NULL,p);iterate(5);
    g_assert_cmpuint(queries,==,5);
    g_assert_cmpint(p->anchor_x,==,45);
    XDestroyWindow(d,test_client);
    g_clear_object(&test_active);
    queue_anchor(p);iterate(5);
    g_assert_cmpint(p->anchor_h,==,0);
    puts("PASS positive and negative caret cache, move, invalidation and click fallback");
}

static gboolean respond_to_color(gpointer response) {
    g_autoptr(GList) all=gtk_window_list_toplevels();
    for (GList *l=all;l;l=l->next) {
        if (!GTK_IS_COLOR_CHOOSER_DIALOG(l->data)) continue;
        GtkColorChooser *picker=GTK_COLOR_CHOOSER(l->data);
        g_assert_false(gtk_color_chooser_get_use_alpha(picker));
        GdkRGBA color=wallpaper_color("#2167b9");
        gtk_color_chooser_set_rgba(picker,&color);
        gtk_dialog_response(GTK_DIALOG(l->data),GPOINTER_TO_INT(response));
        return G_SOURCE_REMOVE;
    }
    g_error("Color chooser missing");
}

static void check_layout(Panel *p,Display *d) {
    Placement t={.x=3,.y=4,.w=500,.h=300,.hash="app"};
    t.screens=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,g_free);
    remember_geometry(&t,"display",0);
    const char *path="config/layout/display/app";
    struct utimbuf fixed={10,10};
    g_assert_cmpint(utime(path,&fixed),==,0);
    remember_geometry(&t,"display",0);
    struct stat s;
    g_assert_cmpint(stat(path,&s),==,0);
    g_assert_cmpint(s.st_mtime,==,10);
    remember_geometry(&t,"display",1);
    g_autofree char *line=NULL;
    g_assert_true(g_file_get_contents(path,&line,NULL,NULL));
    g_assert_cmpstr(line,==,"3 4 500 300 1");
    g_hash_table_unref(t.screens);

    GdkRGBA fallback=wallpaper_color("#zzzzzz");
    g_assert_cmpfloat(fallback.red,==,wallpaper_color(NULL).red);
    g_autoptr(GtkWidget) choose=g_object_ref_sink(gtk_button_new());
    g_object_set_data(G_OBJECT(choose),"mode","color");
    g_assert_true(g_file_set_contents("wallpaper-mode","blue",-1,NULL));
    g_idle_add(respond_to_color,GINT_TO_POINTER(GTK_RESPONSE_CANCEL));
    wallpaper_choice(GTK_BUTTON(choose),p);
    g_autofree char *mode=NULL;
    g_assert_true(g_file_get_contents("wallpaper-mode",&mode,NULL,NULL));
    g_assert_cmpstr(mode,==,"blue");
    g_idle_add(respond_to_color,GINT_TO_POINTER(GTK_RESPONSE_OK));
    wallpaper_choice(GTK_BUTTON(choose),p);
    g_autofree char *saved=NULL;
    g_assert_true(g_file_get_contents("wallpaper-mode",&saved,NULL,NULL));
    g_assert_cmpstr(saved,==,"#2167b9");
    paint_wallpaper(p);
    Window root;
    int x,y;
    unsigned width,height,border,depth;
    g_assert_true(XGetGeometry(d,p->wallpaper,&root,&x,&y,&width,&height,&border,&depth));
    g_assert_cmpuint(width,==,1);
    g_assert_cmpuint(height,==,1);
    XImage *pixel=XGetImage(d,p->wallpaper,0,0,1,1,AllPlanes,ZPixmap);
    g_assert_nonnull(pixel);
    g_assert_cmphex(XGetPixel(pixel,0,0),==,0x2167b9);
    XDestroyImage(pixel);
    g_assert_true(g_file_set_contents("wallpaper-mode","default",-1,NULL));
    puts("PASS solid wallpaper uses one pixel and retains the selected RGB");
    paint_wallpaper(p);
    Pixmap initial=p->wallpaper;
    g_assert_cmpuint(initial,!=,0);
    queue_wallpaper(p,FALSE);queue_wallpaper(p,FALSE);iterate(100);
    g_assert_cmpuint(p->wallpaper,==,initial);
    queue_wallpaper(p,TRUE);queue_wallpaper(p,FALSE);iterate(100);
    g_assert_cmpuint(p->wallpaper,!=,initial);
    XFreePixmap(d,p->wallpaper);
    puts("PASS redundant layout writes, maximization and wallpaper coalescing");
}

static unsigned tiles(Launcher *l,int category,const char *name) {
    unsigned n=0;
    GList *rows=gtk_container_get_children(GTK_CONTAINER(l->grid));
    for(GList *i=rows;i;i=i->next){
        GtkWidget *tile=gtk_bin_get_child(GTK_BIN(i->data));
        n+=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(tile),"category"))==category &&
            (!name || !g_strcmp0(g_object_get_data(G_OBJECT(tile),"app-id"),name));
    }
    g_list_free(rows);
    return n;
}
/* An app installed or removed while the launcher is open. */
static void check_catalog(Panel *p) {
    g_mkdir_with_parents("run",0700);
    Launcher l={.panel=p,.grid=gtk_flow_box_new(),.favorites=g_key_file_new()};
    g_object_ref_sink(l.grid);
    g_assert_true(g_file_set_contents("run/ubuntu-apps","Files\tfiles\t\n",-1,NULL));
    add_linux_tiles(&l);
    g_assert_true(g_file_set_contents("run/apps.tsv","0\tA\tx\tandroid\ta/.A\n1\tB\tx\tandroid\tb/.B\n2\tMac\tx\tmac\n",-1,NULL));
    g_assert_true(load_apps(&l));
    g_assert_cmpuint(tiles(&l,1,NULL),==,2);
    g_assert_true(g_file_set_contents("run/apps.tsv","1\tB\tx\tandroid\tb/.B\n3\tC\tx\tandroid\tc/.C\n2\tMac\tx\tmac\n",-1,NULL));
    g_assert_true(load_apps(&l));
    g_assert_cmpuint(tiles(&l,1,NULL),==,2);
    g_assert_cmpuint(tiles(&l,1,"0"),==,0);
    g_assert_cmpuint(tiles(&l,1,"3"),==,1);
    g_assert_cmpuint(tiles(&l,2,NULL),==,1);
    g_assert_cmpuint(tiles(&l,3,NULL),==,1);
    gtk_widget_destroy(l.grid);
    g_object_unref(l.grid);
    g_key_file_unref(l.favorites);
    g_assert_cmpint(unlink("run/apps.tsv")|unlink("run/ubuntu-apps")|rmdir("run"),==,0);
    puts("PASS launcher follows installed and removed apps");
}

static GtkWidget *nth_child(GtkWidget *parent,int index) {
    g_autoptr(GList) rows=gtk_container_get_children(GTK_CONTAINER(parent));
    return g_list_nth_data(rows,index);
}

static void check_startup(int listener) {
    const char *mac="mac-0123abcd", *work="mail/.Start@10";
    const char *linux_id="linux-0123456789abcdef0123456789abcdef";
    g_mkdir_with_parents("run",0700);
    g_mkdir_with_parents("config",0700);
    g_file_set_contents("run/mac-hosts","0123abcd\tTest Mac\texample.invalid\tuser\t0\t1\t0\n",-1,NULL);
    g_file_set_contents("run/apps.tsv","0\tMail\tx\tandroid\tmail/.Start\n1\tWork\tx\tandroid\tmail/.Start@10\n",-1,NULL);
    g_file_set_contents("run/ubuntu-apps","Files\t0123456789abcdef0123456789abcdef\t\n",-1,NULL);
    Panel p={.scale=100,.stack=gtk_stack_new()};
    GtkWidget *view=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
    gtk_container_add(GTK_CONTAINER(p.stack),view);
    startup_settings(&p,view);
    GtkWidget *list=g_object_get_data(G_OBJECT(p.stack),"startup-list");
    GtkWidget *menu=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
    startup_menu(menu,&p,work);
    startup_menu(menu,&p,mac);
    startup_menu(menu,&p,"mail/.Start");
    for(int i=0;i<3;i++)gtk_button_clicked(GTK_BUTTON(nth_child(menu,i)));
    gtk_widget_destroy(menu);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(nth_child(nth_child(list,2),0)),FALSE);
    gtk_combo_box_set_active(GTK_COMBO_BOX(nth_child(nth_child(list,1),1)),1);
    gtk_combo_box_set_active(GTK_COMBO_BOX(nth_child(nth_child(list,0),1)),1);
    g_autoptr(GKeyFile) saved=startup_load();
    g_assert_true(g_key_file_get_boolean(saved,work,"full",NULL));
    g_assert_false(g_key_file_get_boolean(saved,mac,"full",NULL));
    g_assert_true(g_key_file_get_boolean(saved,"mail/.Start","paused",NULL));
    g_assert_true(gtk_widget_get_visible(g_object_get_data(G_OBJECT(list),"notice")));
    g_assert_cmpint(gtk_combo_box_get_active(GTK_COMBO_BOX(nth_child(nth_child(list,1),1))),==,0);
    gtk_button_clicked(GTK_BUTTON(nth_child(nth_child(list,2),2)));
    g_autoptr(GKeyFile) updated=startup_load();
    g_assert_false(g_key_file_has_group(updated,"mail/.Start"));

    startup_calls=g_string_new(NULL);
    for(int pass=0;pass<20;pass++) {
        p.startup=startup_load();
        p.output_info=NULL;
        startup_check(&p); // no output
        g_assert_cmpuint(startup_calls->len,==,0);
        unlink("run/apps.tsv");
        p.output_info="TV";
        startup_check(&p); // late catalog
        g_assert_cmpuint(p.startup_timer,>,0);
        g_file_set_contents("run/apps.tsv","5\tWork\tx\tandroid\tmail/.Start@10\n",-1,NULL);
        startup_check(&p);
        g_assert_cmpstr(startup_calls->str,==,"mac-0123abcd --fixed-1080 --windowed ");
        p.startup_interrupted=pass%2;
        startup_finish(&p);
        startup_check(&p); // repeat notifications and reconnect cannot reopen
        g_assert_cmpstr(startup_calls->str,==,pass%2?"mac-0123abcd --fixed-1080 --windowed ":
            "mac-0123abcd --fixed-1080 --windowed 5 --fullscreen ");
        g_string_truncate(startup_calls,0);
    }
    p.startup_interrupted=FALSE;
    p.startup=g_key_file_new();
    g_key_file_set_boolean(p.startup,linux_id,"full",TRUE);
    startup_check(&p);
    expect_action(listener,"action linux-full-0123456789abcdef0123456789abcdef\n");
    g_assert_cmpuint(startup_calls->len,==,0);
    g_string_free(startup_calls,TRUE);
    startup_calls=NULL;
    gtk_widget_destroy(p.stack);
    unlink(STARTUP_FILE);
    unlink("run/apps.tsv");unlink("run/mac-hosts");unlink("run/ubuntu-apps");rmdir("run");
    puts("PASS startup edits, profile identity, windowed Mac, delayed catalog, fullscreen handoff and 20 sessions");
}

int main(int argc,char **argv) {
    if(argc==2 && !strcmp(argv[1],"--probe-surface")){
        int fd=open("probe",O_WRONLY|O_CREAT|O_APPEND,0600);
        g_assert_cmpint(write(fd,".",1),==,1);
        off_t count=lseek(fd,0,SEEK_END);
        close(fd);
        return count==1?0:1;
    }
    if(g_str_has_suffix(argv[0],"/xdesx-wm")){
        int fd=open("restarts",O_WRONLY|O_CREAT|O_APPEND,0600);
        const char *mode=argc==1?"P":strcmp(argv[1],"--layers")?"?":
            !g_strcmp0(g_getenv("XDESX_WM_TRIAL"),"render")?"R":"L";
        return write(fd,mode,1)==1?1:2;
    }
    int listener=listen_menu();
    gtk_init(&argc,&argv);
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    Panel p={.scale=125,.screen=wnck_screen_get_default(),.flags=DESK_NOTICES};
    check_fullscreen(&p,listener);
    check_task_indicator();
    check_menu_corners();
    check_probe();
    check_restart();
    check_close(d);
    check_panel_request(d);
    check_mac_connect();
    check_catalog(&p);
    check_startup(listener);
    check_notifications(&p,listener);
    check_anchor(&p,d);
    check_layout(&p,d);
    close(listener);
    return 0;
}
