/* In an isolated working directory under Xvfb with xdesx-wm. */
#define XDESX_PANEL_TEST
#include "../../lorie-app/src/main/assets/xdesx/panel.c"

static void settle(int ms) {
    gint64 until=g_get_monotonic_time()+ms*1000;
    do{
        while(g_main_context_iteration(NULL,FALSE)){}
        g_usleep(2000);
    }while(g_get_monotonic_time()<until);
}
static void capture(const char *file) {
    if(!g_getenv("XDESX_TEST_SHOTS"))return;
    GdkWindow *root=gdk_get_default_root_window();
    g_autoptr(GdkPixbuf) shot=gdk_pixbuf_get_from_window(root,0,0,gdk_window_get_width(root),gdk_window_get_height(root));
    g_assert_true(gdk_pixbuf_save(shot,file,"png",NULL,NULL));
}
static void snapshot(int dark,int fixed,int scale,int lang) {
    g_autofree char *data=g_strdup_printf("%d\n100\nWi-Fi     电量 86%%     Dec 17 Thu\t14:32\n100 100 3 0 1 2 0 0 %d 0 %d 1 0 60 1\nexternal\nStudio 5G\nIME\n\n3 6 15 %d 31\n86%%\n0 0\n12\t1\tHDMI\tHDMI\tHeadset",scale,lang,dark,fixed);
    g_assert_true(g_file_set_contents("run/panel-state",data,-1,NULL));
}
static GtkSwitch *flag_switch(Panel *p,guint flag) {
    for(GSList *i=p->switches;i;i=i->next)
        if(GPOINTER_TO_UINT(g_object_get_data(i->data,"flag"))==flag)return GTK_SWITCH(i->data);
    g_error("switch missing");
}
static void wait_wall(Panel *p) {
    for(int i=0;i<100 && (p->wall_request || p->wallpaper_timer || !p->wallpaper);i++)settle(25);
    g_assert_cmpuint(p->wallpaper,!=,0);
    g_assert_null(p->wall_request);
}
int main(int argc,char **argv){
    gtk_init(&argc,&argv);
    snapshot(0,0,100,1);
    GtkWidget *dock=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_name(dock,"xdesx-panel");
    gtk_window_set_title(GTK_WINDOW(dock),"xdesx-panel");
    gtk_window_set_decorated(GTK_WINDOW(dock),FALSE);
    gtk_window_set_type_hint(GTK_WINDOW(dock),GDK_WINDOW_TYPE_HINT_DOCK);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(dock),TRUE);
    gtk_window_set_accept_focus(GTK_WINDOW(dock),FALSE);
    Panel *p=construct(dock);
    gtk_widget_show(dock);settle(180);wait_wall(p);
    g_assert_true(p->wall_auto);
    g_assert_nonnull(p->clock_window);
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(p->percent)),==,"86%");
    Pixmap day=p->wallpaper;
    Window root;
    unsigned width,height,border,depth;
    int x,y;
    XGetGeometry(GDK_DISPLAY_XDISPLAY(gdk_display_get_default()),day,&root,&x,&y,&width,&height,&border,&depth);
    g_assert_cmpuint(width,==,wnck_screen_get_width(p->screen));
    g_assert_cmpuint(height,==,wnck_screen_get_height(p->screen));
    capture("desktop.png");
    show_controls(p->controls,p);settle(160);
    g_assert_nonnull(p->quick);
    capture("quick.png");
    gtk_switch_set_active(flag_switch(p,DESK_BATTERY),FALSE);
    g_assert_false(gtk_widget_get_visible(p->percent));
    gtk_switch_set_active(flag_switch(p,DESK_DND),TRUE);
    gtk_widget_hide(p->quick);
    show_notifications(p->bell,p);settle(130);
    g_assert_nonnull(p->notification_popup);
    g_assert_true(gtk_switch_get_active(flag_switch(p,DESK_DND)));
    capture("notices.png");
    gtk_widget_hide(p->notification_popup);
    settings_open(NULL,p);settle(200);
    capture("display.png");
    const char *names[]={"display","appearance","wallpaper","linux","windows","input","audio","notifications","power","about"};
    for(unsigned i=0;i<G_N_ELEMENTS(names);i++) {
        gtk_stack_set_visible_child_name(GTK_STACK(p->stack),names[i]);
        settle(70);
        g_assert_cmpstr(gtk_stack_get_visible_child_name(GTK_STACK(p->stack)),==,names[i]);
        if(i==2)capture("wall.png");
        if(i==6)capture("audio.png");
    }
    GtkComboBox *outputs=g_object_get_data(G_OBJECT(p->stack),"outputs");
    g_assert_cmpint(gtk_combo_box_get_active(outputs),==,1);
    g_assert_cmpint(gtk_tree_model_iter_n_children(gtk_combo_box_get_model(outputs),NULL),==,3);
    gtk_switch_set_active(flag_switch(p,DESK_COMPACT),TRUE);
    int h=p->clock_height;
    gtk_switch_set_active(flag_switch(p,DESK_COMPACT),FALSE);
    g_assert_cmpint(h,<,p->clock_height);
    GdkEventButton press={.button=1,.x=8,.y=8};
    GdkEventMotion move={.state=GDK_BUTTON1_MASK,.x=70,.y=41,.x_root=-70,.y_root=3000};
    clock_press(p->clock_window,&press,p);
    clock_motion(p->clock_window,&move,p);
    clock_release(p->clock_window,&press,p);
    g_assert_cmpfloat(p->clock_x,==,0);
    g_assert_cmpfloat(p->clock_y,==,1);
    gtk_switch_set_active(flag_switch(p,DESK_LOCK),TRUE);
    clock_press(p->clock_window,&press,p);
    g_assert_false(clock_motion(p->clock_window,&move,p));
    clock_home(NULL,p);
    Panel saved={0};load_desktop_options(&saved);
    g_assert_cmpuint(saved.flags,==,p->flags);
    gtk_switch_set_active(flag_switch(p,DESK_CLOCK),FALSE);
    g_assert_null(p->clock_window);
    gtk_switch_set_active(flag_switch(p,DESK_CLOCK),TRUE);
    g_assert_cmpint(p->media_state,==,31);
    gtk_switch_set_active(flag_switch(p,DESK_MUSIC),TRUE);
    g_assert_cmpint(p->clock_height,>,p->clock_face);
    gtk_switch_set_active(flag_switch(p,DESK_CLOCK),FALSE);
    g_assert_nonnull(p->clock_window);
    g_assert_cmpint(p->clock_face,==,0);
    gtk_switch_set_active(flag_switch(p,DESK_CLOCK),TRUE);
    gtk_switch_set_active(flag_switch(p,DESK_NOTICES),FALSE);
    g_assert_false(p->flags&DESK_NOTICES);
    gtk_switch_set_active(flag_switch(p,DESK_NOTICES),TRUE);
    g_assert_cmpuint(day,==,p->wallpaper);
    snapshot(1,1,125,1);refresh(p);settle(220);wait_wall(p);
    g_assert_false(gtk_widget_get_sensitive(p->volume));
    g_assert_cmpuint(day,!=,p->wallpaper);
    gtk_stack_set_visible_child_name(GTK_STACK(p->stack),"audio");
    settle(150);capture("dark.png");
    Pixmap night=p->wallpaper;
    g_file_set_contents("wallpaper-mode","fit",-1,NULL);
    paint_wallpaper(p);wait_wall(p);
    g_assert_cmpuint(p->wallpaper,==,night);
    g_file_set_contents("wallpaper-mode","light",-1,NULL);
    paint_wallpaper(p);
    g_file_set_contents("wallpaper-mode","#13579b",-1,NULL);
    paint_wallpaper(p);settle(150);
    g_assert_false(p->wall_auto);
    gtk_stack_set_visible_child_name(GTK_STACK(p->stack),"display");
    settle(80);
    g_assert_cmpint(p->pixmap_width,==,1);
    g_assert_cmpint(p->pixmap_height,==,1);
    gtk_widget_destroy(p->settings);
    g_assert_null(p->switches);
    // A pre-1.2 upgrade keeps the low-memory 1x1 background, even at 300%.
    snapshot(0,0,300,1);refresh(p);settle(150);
    show_controls(p->controls,p);settle(120);
    g_assert_cmpint(gtk_widget_get_allocated_height(p->quick),<=,wnck_screen_get_height(p->screen));
    gtk_widget_hide(p->quick);
    g_assert_null(p->quick);
    gtk_widget_destroy(dock);
    puts("PASS native controls, notifications, 10 settings pages, widget and wallpaper");
    return 0;
}
