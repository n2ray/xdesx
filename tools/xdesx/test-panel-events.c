/* Run via test-panel-events.sh in a private working directory and Xvfb.
 * The panel code uses a real abstract Unix socket, GTK, and X11 properties.
 * Supply an active client and show the popup without starting a full WM. */
#define WNCK_I_KNOW_THIS_IS_UNSTABLE
#define XDESX_PANEL_TEST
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
static gboolean capture_mac_launch(char **args) {
    if(g_strcmp0(args[0],"xdesx-window"))return FALSE;
    g_assert_cmpstr(args[1],==,"mac-0123abcd");
    g_assert_cmpstr(args[3],==,"--fixed-1080");
    g_assert_cmpstr(args[4],==,mac_fullscreen?"--fullscreen":NULL);
    mac_launches++;
    return TRUE;
}
#define g_spawn_async(cwd,args,...) (capture_mac_launch(args) || g_spawn_async(cwd,args,__VA_ARGS__))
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

static GtkWidget *trial_page(gboolean layers,GtkComboBox **choice) {
    GtkWidget *page=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWidget *card=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);
    gtk_container_add(GTK_CONTAINER(page),card);
    *choice=GTK_COMBO_BOX(wm_startup(card));
    wm_settings(card,layers);
    return page;
}

static void check_wm_trial(void) {
    GtkComboBox *toggle;
    GtkWidget *page=trial_page(FALSE,&toggle);
    g_assert_null(wm_probe_button);
    g_assert_cmpint(gtk_combo_box_get_active(toggle),==,WM_AUTO);
    /* A missing runtime directory must roll back the selection. */
    gtk_combo_box_set_active(toggle,WM_ONCE);
    g_assert_cmpint(gtk_combo_box_get_active(toggle),==,WM_AUTO);
    gtk_widget_destroy(page);
    g_assert_cmpint(mkdir("run",0700),==,0);
    g_assert_cmpint(mkdir("config",0700),==,0);
    page=trial_page(FALSE,&toggle);
    GtkWidget *box=gtk_bin_get_child(GTK_BIN(page));
    GList *children=gtk_container_get_children(GTK_CONTAINER(box));
    GtkToggleButton *gpu=NULL;
    for(GList *it=children;it;it=it->next)
        if(GTK_IS_CHECK_BUTTON(it->data) && it->data!=enroll_button)gpu=GTK_TOGGLE_BUTTON(it->data);
    g_list_free(children);
    g_assert_nonnull(gpu);
    gtk_toggle_button_set_active(gpu,TRUE);
    g_assert_cmpint(gpu_pending(),==,1);
    g_assert_cmpstr(gpu_once,==,"run/xdesx-wm-b25");
    g_assert_cmpstr(gpu_request,==,"layers,gpu");
    g_assert_false(gtk_widget_get_sensitive(GTK_WIDGET(toggle)));
    gtk_toggle_button_set_active(gpu,FALSE);
    g_assert_true(gtk_widget_get_sensitive(GTK_WIDGET(toggle)));
    g_assert_cmpint(gpu_pending(),==,0);
    g_assert_cmpint(wm_request(),==,WM_AUTO);
    /* A shell trial with tracing belongs to the caller, not the checkbox. */
    g_assert_true(g_file_set_contents(gpu_once,"layers,gpu,trace",-1,NULL));
    gpu_sync(toggle,gpu);
    g_assert_false(gtk_widget_get_sensitive(GTK_WIDGET(gpu)));
    g_assert_false(gtk_widget_get_sensitive(GTK_WIDGET(toggle)));
    g_assert_false(gtk_toggle_button_get_active(gpu));
    g_assert_cmpint(gpu_pending(),==,-1);
    g_assert_cmpint(unlink(gpu_once),==,0);
    gpu_sync(toggle,gpu);
    gtk_combo_box_set_active(toggle,WM_ONCE);
    g_assert_cmpint(wm_request(),==,WM_ONCE);
    gtk_widget_destroy(page);
    page=trial_page(FALSE,&toggle);
    g_assert_cmpint(gtk_combo_box_get_active(toggle),==,WM_ONCE);
    gtk_combo_box_set_active(toggle,WM_ALWAYS);
    g_assert_cmpint(wm_request(),==,WM_ALWAYS);
    g_assert_false(g_file_test(wm_once,G_FILE_TEST_EXISTS));
    gtk_widget_destroy(page);
    page=trial_page(FALSE,&toggle);
    g_assert_cmpint(gtk_combo_box_get_active(toggle),==,WM_ALWAYS);
    gtk_combo_box_set_active(toggle,WM_ONCE);
    g_assert_cmpint(wm_request(),==,WM_ONCE);
    gtk_combo_box_set_active(toggle,WM_COMPAT);
    g_assert_cmpint(wm_request(),==,WM_COMPAT);
    /* An explicit P1 request, even after the page opened, belongs to its creator. */
    g_assert_true(g_file_set_contents(wm_once,"",0,NULL));
    gtk_combo_box_set_active(toggle,WM_ALWAYS);
    g_assert_cmpint(gtk_combo_box_get_active(toggle),==,WM_COMPAT);
    g_assert_false(gtk_widget_get_sensitive(GTK_WIDGET(toggle)));
    struct stat st;
    g_assert_cmpint(stat(wm_once,&st),==,0);
    g_assert_cmpint(st.st_size,==,0);
    g_assert_cmpint(unlink(wm_once),==,0);
    gtk_widget_destroy(page);
    page=trial_page(FALSE,&toggle);
    g_assert_cmpint(wm_request(),==,WM_COMPAT);
    gtk_combo_box_set_active(toggle,WM_AUTO);
    g_assert_cmpint(wm_request(),==,WM_AUTO);
    g_assert_false(g_file_test(wm_block,G_FILE_TEST_EXISTS));
    gtk_widget_destroy(page);
    g_assert_cmpint(rmdir("config"),==,0);

    page=trial_page(TRUE,&toggle);
    gtk_button_clicked(GTK_BUTTON(wm_probe_button));
    g_assert_cmpint(wm_probe_state,==,PROBE_FAILED);
    g_assert_cmpint(mkdir("bin",0700),==,0);
    g_assert_cmpint(symlink("../test-panel-events","bin/xdesx-wm"),==,0);
    gtk_button_clicked(GTK_BUTTON(wm_probe_button));
    g_assert_cmpint(wm_probe_state,==,PROBE_RUNNING);
    gtk_widget_destroy(page);
    g_assert_null(wm_probe_button);
    page=trial_page(TRUE,&toggle);
    g_assert_false(gtk_widget_get_sensitive(wm_probe_button));
    gtk_button_clicked(GTK_BUTTON(wm_probe_button)); /* duplicate request */
    for(int i=0;i<200 && wm_probe_state==PROBE_RUNNING;i++)iterate(10);
    g_assert_cmpint(wm_probe_state,==,PROBE_DONE);
    g_assert_true(gtk_widget_get_sensitive(wm_probe_button));
    g_assert_cmpint(stat("probe",&st),==,0);
    g_assert_cmpint(st.st_size,==,1);
    gtk_button_clicked(GTK_BUTTON(wm_probe_button)); /* second child exits nonzero */
    for(int i=0;i<200 && wm_probe_state==PROBE_RUNNING;i++)iterate(10);
    g_assert_cmpint(wm_probe_state,==,PROBE_FAILED);
    g_assert_true(gtk_widget_get_sensitive(wm_probe_button));
    gtk_widget_destroy(page);
    g_assert_cmpint(rmdir("run"),==,0);
    puts("PASS WM startup choices, cancellation, conflicting marker and asynchronous layer probe across settings reopen");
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
        g_assert_nonnull(g_object_get_data(G_OBJECT(buttons->next->data),"device"));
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
            gtk_widget_destroy(p.mac_manager);
        }
        g_list_free(buttons);g_list_free(items);g_list_free(tiles);g_list_free(rows);
    }
    ui_language=saved;
    g_assert_cmpint(unlink("run/mac-hosts"),==,0);
    g_assert_cmpint(rmdir("run"),==,0);
    puts("PASS Mac Connect, card activation, duplicate suppression, fullscreen and three languages");
}

static void check_enrollment(void) {
    GtkComboBox *combo;
    const char id[]="0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    g_autofree char *path=g_strconcat("config/verified-",id,NULL),*saved=NULL;
    g_assert_cmpint(mkdir("run",0700),==,0);
    g_assert_cmpint(mkdir("config",0700),==,0);
    /* The inner screen, a cast output and a broken digest have nothing to remember. */
    const char *bad[]={NULL,"","../xdesx-wm","0123456789ABCDEF0123456789abcdef0123456789abcdef0123456789abcdef"};
    live_state=2;
    for(guint i=0;i<G_N_ELEMENTS(bad);i++) {
        if(bad[i])g_setenv("XDESX_WM_PROFILE",bad[i],TRUE);else g_unsetenv("XDESX_WM_PROFILE");
        GtkWidget *page=gtk_window_new(GTK_WINDOW_TOPLEVEL),*box=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
        gtk_container_add(GTK_CONTAINER(page),box);
        wm_startup(box);
        g_assert_false(gtk_widget_get_sensitive(enroll_button));
        gtk_widget_destroy(page);
        g_assert_null(enroll_button);
    }
    g_setenv("XDESX_WM_PROFILE",id,TRUE);
    g_assert_true(wm_set_request(WM_ONCE));
    g_assert_cmpint(unlink(wm_once),==,0); /* consumed by the trial now running */
    live_state=0;
    GtkWidget *page=gtk_window_new(GTK_WINDOW_TOPLEVEL),*box=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
    gtk_container_add(GTK_CONTAINER(page),box);
    combo=GTK_COMBO_BOX(wm_startup(box));
    g_assert_false(gtk_widget_get_sensitive(enroll_button)); /* XRender proves nothing */
    live_state=2;
    g_setenv("XDESX_WM_GPU","1",TRUE);enroll_refresh();
    g_assert_false(gtk_widget_get_sensitive(enroll_button)); /* nor does the GPU trial */
    g_unsetenv("XDESX_WM_GPU");enroll_refresh();
    g_assert_true(gtk_widget_get_sensitive(enroll_button));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(enroll_button),TRUE);
    g_assert_true(g_file_get_contents(path,&saved,NULL,NULL));
    g_assert_cmpstr(saved,==,"layers\n");
    struct stat st;
    g_assert_cmpint(stat(path,&st),==,0);
    g_assert_cmpint(st.st_mode&0777,==,0600);
    g_assert_cmpint(wm_request(),==,WM_AUTO);
    g_assert_cmpint(gtk_combo_box_get_active(combo),==,WM_AUTO);
    live_state=0;enroll_refresh();
    g_assert_true(gtk_widget_get_sensitive(enroll_button)); /* can always be withdrawn */
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(enroll_button),FALSE);
    g_assert_false(g_file_test(path,G_FILE_TEST_EXISTS));
    /* A file this setting did not write is neither followed nor removed. */
    g_assert_cmpint(symlink("elsewhere",path),==,0);
    live_state=2;enroll_refresh();
    g_assert_false(gtk_widget_get_sensitive(enroll_button));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(enroll_button),TRUE);
    g_assert_false(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(enroll_button)));
    g_assert_cmpint(lstat(path,&st),==,0);
    g_assert_false(g_file_test("elsewhere",G_FILE_TEST_EXISTS));
    g_assert_cmpint(unlink(path),==,0);
    gtk_widget_destroy(page);
    live_state=0;
    g_unsetenv("XDESX_WM_PROFILE");
    g_assert_cmpint(rmdir("config"),==,0);
    g_assert_cmpint(rmdir("run"),==,0);
    puts("PASS wired output enrollment: identity, proof, privacy, withdrawal and foreign files");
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

static void check_takeover(Display *d) {
    g_assert_cmpint(mkdir("run",0700),==,0);
    g_assert_cmpint(mkdir("config",0700),==,0);
    g_assert_cmpint(symlink("../test-panel-events","bin/xfwm4"),==,0);
    Atom state=XInternAtom(d,"WM_STATE",False);
    Window hidden[2];
    for(int i=0;i<2;i++) {
        long value[]={i?WithdrawnState:IconicState,None};
        hidden[i]=XCreateSimpleWindow(d,DefaultRootWindow(d),0,0,40,40,0,0,0);
        XChangeProperty(d,hidden[i],state,state,32,PropModeReplace,(unsigned char *)value,2);
    }
    XWindowAttributes attr;
    for(int automatic=0;automatic<2;automatic++) {
        wm_lost=FALSE;
        g_setenv("XDESX_WM_MODE","layers",TRUE);
        g_setenv("XDESX_WM_AUTO",automatic?"1":"0",TRUE);
        Display *wm=fake_wm();
        wm_guard();
        iterate(400);
        g_assert_false(wm_lost);
        g_assert_false(g_file_test("takeover",G_FILE_TEST_EXISTS));
        XCloseDisplay(wm); /* what the X server does for a killed client */
        for(int i=0;i<300 && !g_file_test("takeover",G_FILE_TEST_EXISTS);i++)iterate(10);
        g_assert_true(wm_lost);
        g_assert_cmpint(unlink("takeover"),==,0);
        g_assert_null(g_getenv("XDESX_WM_MODE"));
        g_assert_cmpint(wm_request(),==,automatic?WM_COMPAT:WM_AUTO);
        XGetWindowAttributes(d,hidden[0],&attr);
        g_assert_cmpint(attr.map_state,==,IsViewable);
        XGetWindowAttributes(d,hidden[1],&attr);
        g_assert_cmpint(attr.map_state,==,IsUnmapped);
        XUnmapWindow(d,hidden[0]);
        g_assert_nonnull(wm_notice);
        gtk_dialog_response(GTK_DIALOG(wm_notice),GTK_RESPONSE_CLOSE);
        g_assert_null(wm_notice);
        gdk_window_remove_filter(NULL,wm_event,NULL);
    }
    /* A replacement that already owns the screen is left alone. */
    Display *wm=fake_wm();
    wm_lost=FALSE;
    wm_takeover(NULL);
    g_assert_false(wm_lost);
    XCloseDisplay(wm);
    g_unsetenv("XDESX_WM_AUTO");
    XDestroyWindow(d,hidden[0]);XDestroyWindow(d,hidden[1]);
    g_assert_cmpint(unlink(wm_block),==,0);
    g_assert_cmpint(rmdir("config"),==,0);
    g_assert_cmpint(rmdir("run"),==,0);
    puts("PASS window manager loss: takeover, minimised windows, saved choice and notice");
}

static void mark_close(Display *d,Window w,unsigned long stamp) {
    XChangeProperty(d,w,close_pending,XA_CARDINAL,32,PropModeReplace,(unsigned char *)&stamp,1);
}

static void check_close(Display *d) {
    Display *app=XOpenDisplay(NULL); /* its own connection, so that ending it is visible */
    Window w=XCreateSimpleWindow(app,DefaultRootWindow(app),0,0,40,40,0,0,0);
    XSync(app,False);
    XSelectInput(d,w,PropertyChangeMask);
    close_wait=60;
    close_guard();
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

int main(int argc,char **argv) {
    if(argc==2 && !strcmp(argv[1],"--probe-surface")){
        int fd=open("probe",O_WRONLY|O_CREAT|O_APPEND,0600);
        g_assert_cmpint(write(fd,".",1),==,1);
        off_t count=lseek(fd,0,SEEK_END);
        close(fd);
        return count==1?0:1;
    }
    if(argc==2 && !strcmp(argv[1],"--compositor=on"))
        return g_file_set_contents("takeover","",0,NULL)?0:1;
    int listener=listen_menu();
    gtk_init(&argc,&argv);
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    Panel p={.scale=125,.screen=wnck_screen_get_default()};
    check_menu_corners();
    check_wm_trial();
    check_enrollment();
    check_takeover(d);
    check_close(d);
    check_panel_request(d);
    check_mac_connect();
    check_notifications(&p,listener);
    check_anchor(&p,d);
    check_layout(&p,d);
    close(listener);
    return 0;
}
