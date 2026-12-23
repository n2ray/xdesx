/* In an isolated working directory under Xvfb with xdesx-wm. */
#define XDESX_PANEL_TEST
#include <X11/extensions/XTest.h>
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
    g_autofree char *data=g_strdup_printf("%d\n100\nWi-Fi     电量 86%%     Dec 17 Thu\t14:32\n100 100 3 0 1 2 0 0 %d 0 %d 1 0 60 1\nexternal\nStudio 5G\nIME\n\n3 6 15 %d 31\n86%%\n0 0 2026 12 17\tStudio Display\t1920 × 1200 · 60 Hz\n12\t1\tHDMI\tHDMI\tHeadset",scale,lang,dark,fixed);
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
static void check_no_tooltips(GtkWidget *widget,gpointer unused) {
    (void)unused;
    if(GTK_IS_BUTTON(widget)||GTK_IS_LABEL(widget))
        g_assert_false(gtk_widget_get_has_tooltip(widget));
    if(GTK_IS_CONTAINER(widget))
        gtk_container_foreach(GTK_CONTAINER(widget),check_no_tooltips,NULL);
}
static void check_popup(GtkWidget *dock,GtkWidget *popup,int edge) {
    g_assert_true(gtk_widget_get_mapped(popup));
    GdkWindow *w=gtk_widget_get_window(popup);
    int x,y,top;
    gdk_window_get_origin(w,&x,&y);
    gdk_window_get_origin(gtk_widget_get_window(dock),NULL,&top);
    g_assert_cmpint(y,==,top+gtk_widget_get_allocated_height(dock)+edge);
    g_assert_cmpint(x,>=,edge);
    g_assert_cmpint(x+gdk_window_get_width(w),<=,dock_geometry().width-edge);
    g_assert_cmpint(y+gdk_window_get_height(w),<=,dock_geometry().height-edge);
}
static void check_widget_grid(void) {
    // 720px phone desktop at 125%: two 15px margins, seven 90px tiles, six 10px gaps.
    TileAxis phone=tile_axis(690,100,1);
    g_assert_cmpint(phone.steps,==,6);
    g_assert_cmpint(tile_origin(phone,6)+phone.size,==,690);
    const int lengths[]={69,90,137,360,690,717,1014,1416,1896,2536,3816};
    const int cells[]={2,53,80,100,120,140,160,200,240};
    for(guint i=0;i<G_N_ELEMENTS(lengths);i++)for(guint j=0;j<G_N_ELEMENTS(cells);j++){
        int length=lengths[i],cell=cells[j],gap=MAX(1,cell/10);
        for(int span=1;span<=6;span++){
            TileAxis a=tile_axis(length,cell,span);
            g_assert_cmpint(a.size,==,span*cell-gap);
            if(a.size>length){g_assert_cmpint(a.steps,<,0);continue;}
            if(!a.steps){
                g_assert_cmpint(abs(2*tile_origin(a,0)+a.size-length),<=,1);
                g_assert_cmpint(tile_index(a,9999),==,0);
                continue;
            }
            g_assert_cmpint(tile_origin(a,0),==,0);
            g_assert_cmpint(tile_origin(a,a.steps)+a.size,==,length);
            int last=0;
            for(int k=0;k<=a.steps;k++){
                int pos=tile_origin(a,k);
                g_assert_cmpint(tile_index(a,pos),==,k);
                if(k){
                    g_assert_cmpint(pos-last,>=,cell);
                    g_assert_cmpint(pos-last,>=,a.travel/a.steps);
                    g_assert_cmpint(pos-last,<=,(a.travel+a.steps-1)/a.steps);
                }
                last=pos;
            }
        }
    }
    puts("PASS widget grid: flush edges, equal steps, single-slot centering and snap round trip");
}
static void check_board(WidgetBoard *b){
    for(int i=0;i<b->count;i++){
        GdkRectangle s=b->items[i].slot;
        TileAxis ax=tile_axis(b->area.width,b->cell,b->items[i].cols);
        TileAxis ay=tile_axis(b->area.height,b->cell,b->items[i].rows);
        g_assert_cmpint(tile_origin(ax,tile_index(ax,s.x-b->area.x)),==,s.x-b->area.x);
        g_assert_cmpint(tile_origin(ay,tile_index(ay,s.y-b->area.y)),==,s.y-b->area.y);
        g_assert_cmpint(s.x,>=,b->area.x);
        g_assert_cmpint(s.y,>=,b->area.y);
        g_assert_cmpint(s.x+s.width,<=,b->area.x+b->area.width);
        g_assert_cmpint(s.y+s.height,<=,b->area.y+b->area.height);
        for(int j=0;j<i;j++)g_assert_false(gdk_rectangle_intersect(&s,&b->items[j].slot,NULL));
    }
}
static void expect_action(int server,const char *prefix,const char *suffix) {
    settle(60);
    int fd=accept(server,NULL,NULL);
    g_assert_cmpint(fd,>=,0);
    char line[128]={0};
    g_assert_cmpint(read(fd,line,sizeof line-1),>,0);
    close(fd);
    g_assert_true(g_str_has_prefix(line,prefix));
    g_assert_true(g_str_has_suffix(line,suffix));
}
static int action_server(void) {
    int server=socket(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK,0);
    struct sockaddr_un a={.sun_family=AF_UNIX};
    g_snprintf(a.sun_path+1,sizeof(a.sun_path)-1,"desktop-test-%d",getpid());
    g_assert_cmpint(bind(server,(struct sockaddr *)&a,offsetof(struct sockaddr_un,sun_path)+1+strlen(a.sun_path+1)),==,0);
    g_assert_cmpint(listen(server,4),==,0);
    g_setenv("XDESK_MENU",a.sun_path+1,TRUE);
    return server;
}
static void check_scroll(AndroidTile *t) {
    int server=action_server();
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    settle(100);
    XTestFakeMotionEvent(d,-1,t->slot.x+t->slot.width/2,t->slot.y+t->slot.height/2,CurrentTime);
    XTestFakeButtonEvent(d,5,True,CurrentTime);
    XTestFakeButtonEvent(d,5,False,CurrentTime);XSync(d,False);
    expect_action(server,"action widgets-scroll-1-","-down-1000\n");
    GdkEventScroll e={.direction=GDK_SCROLL_SMOOTH,.delta_y=-.25,
        .x=t->slot.width/2.,.y=t->slot.height/2.};
    g_assert_true(tile_scroll(t->window,&e,t));
    g_assert_true(tile_scroll(t->window,&e,t));
    expect_action(server,"action widgets-scroll-1-5000-5000-","-up-500\n");
    g_assert_false(t->pressed);
    e.delta_y=.0004;
    g_assert_true(tile_scroll(t->window,&e,t));
    settle(50);
    g_assert_true(tile_scroll(t->window,&e,t));
    expect_action(server,"action widgets-scroll-1-5000-5000-","-down-1\n");
    e.direction=GDK_SCROLL_LEFT;
    g_assert_false(tile_scroll(t->window,&e,t));
    g_unsetenv("XDESK_MENU");
    close(server);
    puts("PASS X11 wheel and coalesced smooth scroll with normalized position");
}
static void check_wall_page(Panel *p) {
    GtkWidget *page=gtk_stack_get_child_by_name(GTK_STACK(p->stack),"wallpaper");
    GtkEntry *entry=g_object_get_data(G_OBJECT(page),"wall-entry");
    char hex[8];
    g_assert_true(wall_hex("C5D9EC",hex));
    g_assert_cmpstr(hex,==,"#c5d9ec");
    g_assert_false(wall_hex("#fef",hex));
    g_assert_false(wall_hex("ffgg00",hex));
    int n=0;
    for(GSList *i=g_object_get_data(G_OBJECT(page),"wall-buttons");i;i=i->next){
        const char *name=g_object_get_data(G_OBJECT(i->data),"mode");
        if(*name=='#')n++;
    }
    g_assert_cmpint(n,==,8);
    gtk_entry_set_text(entry,"zzzzzz");
    g_signal_emit_by_name(entry,"activate");
    g_assert_true(p->wall_auto);
    gtk_entry_set_text(entry,"32619B");
    g_signal_emit_by_name(entry,"activate");settle(55);
    g_assert_cmpint(p->pixmap_width,==,1);
    g_assert_cmpstr(gtk_entry_get_text(entry),==,"#32619b");
    capture("solid.png");
    wallpaper_set(p,"auto");wait_wall(p);
    puts("PASS wallpaper swatches, validation, apply solid and restore");
}
static void check_widgets(Panel *p) {
    check_widget_grid();
    int fd[2];
    g_assert_cmpint(socketpair(AF_UNIX,SOCK_STREAM,0,fd),==,0);
    GIOChannel *io=g_io_channel_unix_new(fd[0]);
    WidgetBoard *b=p->board=g_new0(WidgetBoard,1);
    guint32 header[]={GUINT32_TO_BE(1),GUINT32_TO_BE(144),GUINT32_TO_BE(144)};
    g_assert_cmpint(write(fd[1],header,5),==,5);
    g_assert_true(widgets_read(io,G_IO_IN,p));
    g_assert_cmpint(b->count,==,0);
    g_assert_cmpint(write(fd[1],(char*)header+5,7),==,7);
    guchar pixels[144*4]={0};
    for(int i=0;i<144;i++){
        g_assert_cmpint(write(fd[1],pixels,sizeof pixels),==,sizeof pixels);
        g_assert_true(widgets_read(io,G_IO_IN,p));
    }
    g_assert_cmpint(b->count,==,1);
    check_scroll(b->items);
    g_assert_cmpint(b->items[0].slot.x+b->items[0].slot.width,==,b->area.x+b->area.width);
    for(int i=2;i<=12;i++)g_assert_true(tile_update(p,i,cairo_image_surface_create(CAIRO_FORMAT_ARGB32,464,304)));
    check_board(b);
    AndroidTile *t=b->items;
    GdkEventButton press={.button=1,.x=8,.y=8,.x_root=t->slot.x+8,.y_root=t->slot.y+8};
    GdkEventMotion move={.state=GDK_BUTTON1_MASK,.x_root=-70,.y_root=3000};
    tile_press(t->window,&press,t);tile_motion(t->window,&move,t);tile_release(t->window,&press,t);
    check_board(b);
    g_assert_cmpint(t->slot.x,==,b->area.x);
    gtk_switch_set_active(flag_switch(p,DESK_LOCK),TRUE);
    int old=t->slot.x;
    move.x_root=9999;
    tile_press(t->window,&press,t);tile_motion(t->window,&move,t);tile_release(t->window,&press,t);
    g_assert_cmpint(t->slot.x,==,old);
    arrange_widgets(NULL,p);
    g_assert_cmpint(t->slot.x,==,old);
    gtk_switch_set_active(flag_switch(p,DESK_LOCK),FALSE);
    arrange_widgets(NULL,p);check_board(b);
    g_assert_cmpint(t->preferred_x,==,G_MAXINT);
    g_assert_false(g_file_test("config/widget-1",G_FILE_TEST_EXISTS));
    Panel saved={0};load_desktop_options(&saved);
    g_assert_cmpuint(saved.flags,==,p->flags);
    int original=p->scale;
    p->scale=300;widgets_layout(p);check_board(b);
    p->scale=original;widgets_layout(p);check_board(b);
    GdkEventScroll pending={.direction=GDK_SCROLL_UP};
    g_assert_true(tile_scroll(t->window,&pending,t));
    guint32 reset[3]={0};
    g_assert_cmpint(write(fd[1],reset,sizeof reset),==,sizeof reset);
    g_assert_true(widgets_read(io,G_IO_IN,p));
    g_assert_cmpint(b->count,==,0);
    settle(30);
    guint32 invalid[]={GUINT32_TO_BE(3),GUINT32_TO_BE(99999),GUINT32_TO_BE(144)};
    g_assert_cmpint(write(fd[1],invalid,sizeof invalid),==,sizeof invalid);
    g_assert_false(widgets_read(io,G_IO_IN,p));
    g_assert_null(p->board);
    g_io_channel_unref(io);close(fd[0]);close(fd[1]);
}
static GtkWidget *find_setting(GtkWidget *w,int *current) {
    if(g_object_get_data(G_OBJECT(w),"setting-current")==current)return w;
    if(!GTK_IS_CONTAINER(w))return NULL;
    GList *children=gtk_container_get_children(GTK_CONTAINER(w));
    GtkWidget *result=NULL;
    for(GList *i=children;i && !result;i=i->next)result=find_setting(i->data,current);
    g_list_free(children);
    return result;
}
static void check_switches(Panel *p) {
    settings_open(NULL,p);settle(200);
    int server=action_server();
    g_assert_true(GTK_IS_COMBO_BOX(find_setting(p->stack,&p->notify_names)));
    int *values[]={&p->remember,&p->reverse};
    const char *verbs[]={"remember","reverse"};
    for(unsigned i=0;i<G_N_ELEMENTS(values);i++){
        GtkWidget *widget=find_setting(p->stack,values[i]);
        g_assert_true(GTK_IS_SWITCH(widget));
        GtkSwitch *w=GTK_SWITCH(widget);
        int initial=*values[i];
        g_assert_cmpint(gtk_switch_get_active(w),==,initial);
        g_assert_cmpint(gtk_switch_get_state(w),==,initial);
        gtk_switch_set_active(w,!initial);
        gtk_switch_set_active(w,initial);
        for(int j=0;j<2;j++){
            g_autofree char *line=g_strdup_printf("action %s-%d\n",verbs[i],j?initial:!initial);
            expect_action(server,line,"\n");
        }
        *values[i]=!initial;
        update_option(p->stack,NULL);
        g_assert_cmpint(gtk_switch_get_active(w),==,!initial);
        g_assert_cmpint(gtk_switch_get_state(w),==,!initial);
        *values[i]=initial;
        update_option(p->stack,NULL);
        g_assert_cmpint(gtk_switch_get_active(w),==,initial);
        g_assert_cmpint(gtk_switch_get_state(w),==,initial);
        g_assert_cmpint(accept(server,NULL,NULL),==,-1);
        g_assert_cmpint(errno,==,EAGAIN);
    }
    g_unsetenv("XDESK_MENU");
    close(server);
    for(unsigned i=0;i<G_N_ELEMENTS(values);i++){
        GtkSwitch *w=GTK_SWITCH(find_setting(p->stack,values[i]));
        gtk_switch_set_active(w,!*values[i]);
        g_assert_cmpint(gtk_switch_get_active(w),==,*values[i]);
        g_assert_cmpint(gtk_switch_get_state(w),==,*values[i]);
    }
    puts("PASS settings switches, action order, silent refresh and offline rollback");
}
static void find_toggle(GtkWidget *w,gpointer data){
    if(GTK_IS_TOGGLE_BUTTON(w))*(GtkWidget**)data=w;
    else if(GTK_IS_CONTAINER(w))gtk_container_forall(GTK_CONTAINER(w),find_toggle,data);
}
static void check_power(void){
    int saved=ui_language;
    const char *labels[]={"Open battery settings","打开电池设置","開啟電池設定"};
    const char *status[]={"Battery optimization is off for xdesx","xdesx 已获电池优化豁免","xdesx 已獲電池最佳化豁免"};
    for(ui_language=1;ui_language<=3;ui_language++){
        LinuxControls c={0};
        GtkWidget *page=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
        g_object_ref_sink(page);
        g_assert_true(g_file_set_contents("run/ubuntu-battery","",-1,NULL));
        battery_card(page,&c);
        gtk_widget_show_all(page);
        g_assert_false(gtk_widget_get_visible(c.battery_button));
        g_assert_cmpstr(gtk_button_get_label(GTK_BUTTON(c.battery_button)),==,labels[ui_language-1]);
        g_assert_cmpstr(g_object_get_data(G_OBJECT(c.battery_button),"notify-action"),==,"battery-exempt");
        for(int i=0;i<3;i++){
            g_assert_true(g_file_set_contents("run/ubuntu-battery",i==1?"1":"0",-1,NULL));
            load_battery(&c);
            gtk_widget_show_all(page);
            g_assert_cmpint(gtk_widget_get_visible(c.battery_button),==,i!=1);
            g_assert_cmpint(gtk_widget_get_visible(c.battery_help),==,i!=1);
            if(i==1)g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(c.battery_status)),==,status[ui_language-1]);
        }
        gtk_widget_destroy(page);
        g_object_unref(page);
    }
    ui_language=saved;
    puts("PASS battery exemption status and actions in three languages");
}

static void check_dropdown(Panel *p){
    GtkWidget *combo=find_setting(p->stack,&p->render),*button=NULL;
    g_assert_nonnull(combo);
    find_toggle(combo,&button);
    g_assert_nonnull(button);
    int before=gtk_widget_get_allocated_width(combo);
    gtk_widget_set_state_flags(button,GTK_STATE_FLAG_CHECKED,FALSE);
    settle(160);
    g_assert_cmpint(gtk_widget_get_allocated_width(combo),==,before);
    gtk_widget_unset_state_flags(button,GTK_STATE_FLAG_CHECKED);
}
static void check_linux(Panel *p){
    GtkStack *tabs=g_object_get_data(G_OBJECT(p->stack),"linux-pages");
    const char *names[]={"system","storage","graphics","region","ssh"};
    int saved=ui_language;
    const char *installed[]={"Installed","已安装","已安裝"};
    const char *available[]={"Not installed","未安装","未安裝"};
    const char *paused[]={"Download paused. You can resume it at any time.","下载已暂停，可继续下载","下載已暫停，可繼續下載"};
    for(ui_language=1;ui_language<=3;ui_language++){
        const char *files[]={"available\n@0\n","paused\n@0\n旧文字","error\n@0\nEIO","busy-download\n@1\n42%","ready\n@1024\n已安装"};
        const char *labels[]={available[ui_language-1],paused[ui_language-1],"EIO","42%",installed[ui_language-1]};
        for(unsigned j=0;j<G_N_ELEMENTS(files);j++){
            g_file_set_contents("run/ubuntu-state",files[j],-1,NULL);
            update_ubuntu_controls(p);
            g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(p->ubuntu_status)),==,labels[j]);
        }
    }
    ui_language=saved;
    update_ubuntu_controls(p);
    g_assert_true(gtk_widget_get_visible(p->ubuntu_restart));
    g_assert_false(gtk_widget_get_visible(p->ubuntu_action));
    g_assert_true(gtk_widget_get_sensitive(p->ubuntu_refresh));
    for(unsigned i=0;i<G_N_ELEMENTS(names);i++){
        gtk_stack_set_visible_child_name(tabs,names[i]);settle(55);
        g_assert_cmpstr(gtk_stack_get_visible_child_name(tabs),==,names[i]);
        if(!i)capture("ubuntu.png");
        if(i==4)capture("ssh.png");
        g_autofree char *tab=g_strdup_printf("linux-%s.png",names[i]);
        capture(tab);
    }
    const char *states[]={"missing","busy-download","paused","busy"};
    const char *actions[]={"linux-install","linux-cancel","linux-install","linux-install"};
    for(int i=0;i<4;i++){
        g_autofree char *state=g_strconcat(states[i],"\n@0\nUbuntu",NULL);
        g_file_set_contents("run/ubuntu-state",state,-1,NULL);
        update_ubuntu_controls(p);
        g_assert_cmpstr(g_object_get_data(G_OBJECT(p->ubuntu_action),"action"),==,actions[i]);
        g_assert_true(gtk_widget_get_visible(p->ubuntu_action));
        g_assert_false(gtk_widget_get_visible(p->ubuntu_restart));
        g_assert_false(gtk_widget_get_sensitive(p->ubuntu_manage));
        g_assert_cmpint(gtk_widget_get_sensitive(p->ubuntu_action),==,i!=3);
    }
}
static void check_desktop_menu(Panel *p) {
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    XTestFakeMotionEvent(d,DefaultScreen(d),360,244,0);
    XTestFakeButtonEvent(d,Button3,True,0);
    XTestFakeButtonEvent(d,Button3,False,0);
    XFlush(d);settle(160);
    GtkWidget *menu=gtk_grab_get_current();
    g_assert_true(GTK_IS_MENU(menu));
    GList *items=gtk_container_get_children(GTK_CONTAINER(menu));
    g_assert_cmpuint(g_list_length(items),==,6);
    capture("rightclick.png");
    gtk_menu_shell_activate_item(GTK_MENU_SHELL(menu),g_list_nth_data(items,2),TRUE);
    g_list_free(items);settle(160);
    g_assert_nonnull(p->stack);
    g_assert_cmpstr(gtk_stack_get_visible_child_name(GTK_STACK(p->stack)),==,"wallpaper");
    gtk_switch_set_active(flag_switch(p,DESK_COMPACT),TRUE);
    g_assert_true((p->flags&DESK_COMPACT)!=0);
    gtk_switch_set_active(flag_switch(p,DESK_COMPACT),FALSE);
    gtk_widget_destroy(p->settings);
    puts("PASS right-click wallpaper -> desktop menu -> wallpaper settings");
}
#define TEST_PROVIDER "0123456789abcdef0123456789abcdef"
static void check_picker(Panel *p) {
    picker_open(p,0);
    WidgetPicker *v=p->picker;
    picker_stop(v);
    picker_parse(v,"v1\n"
        "0\t" TEST_PROVIDER "\tmail\tInbox\t4\t2\t4\t4\t2\t2\n"
        "7\t" TEST_PROVIDER "\tcalendar\tAgenda\t3\t2\t2\t5\t1\t4\n"
        "0\t" TEST_PROVIDER "\tcalendar\tMonth\t4\t3\t4\t4\t3\t3\n"
        "0\t" TEST_PROVIDER "\tbad\tOversize\t7\t3\t4\t7\t3\t3\n");
    settle(120);
    g_assert_cmpuint(v->choices->len,==,3);
    g_assert_cmpint(v->installed,==,1);
    g_assert_nonnull(gtk_list_box_get_row_at_index(GTK_LIST_BOX(v->apps),1));
    g_assert_null(gtk_list_box_get_row_at_index(GTK_LIST_BOX(v->apps),2));
    g_assert_cmpstr(v->selection,==,"calendar");
    WidgetChoice *c=g_ptr_array_index(v->choices,0);
    g_assert_nonnull(c->width);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(c->width),6);
    g_assert_cmpint(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(c->width)),==,5);
    capture("picker.png");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(v->added),TRUE);settle(55);
    g_assert_null(gtk_list_box_get_row_at_index(GTK_LIST_BOX(v->apps),1));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(v->added),FALSE);
    gtk_entry_set_text(GTK_ENTRY(v->search),"Month");settle(260);
    GList *cards=gtk_container_get_children(GTK_CONTAINER(v->cards));
    g_assert_cmpuint(g_list_length(cards),==,1);
    g_list_free(cards);
    gtk_entry_set_text(GTK_ENTRY(v->search),"InBoX");settle(260);
    g_assert_cmpstr(v->selection,==,"mail");
    gtk_entry_set_text(GTK_ENTRY(v->search),"missing");settle(260);
    g_assert_null(gtk_list_box_get_row_at_index(GTK_LIST_BOX(v->apps),0));
    gtk_widget_destroy(v->window);
    g_assert_null(p->picker);
    puts("PASS picker groups, filtering, size bounds, validation and cleanup");
}
int main(int argc,char **argv){
    gtk_init(&argc,&argv);
    gboolean narrow=argc>1 && !strcmp(argv[1],"--narrow");
    snapshot(0,0,narrow?125:100,1);
    GtkWidget *dock=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_name(dock,"xdesx-panel");
    gtk_window_set_title(GTK_WINDOW(dock),"xdesx-panel");
    gtk_window_set_decorated(GTK_WINDOW(dock),FALSE);
    gtk_window_set_type_hint(GTK_WINDOW(dock),GDK_WINDOW_TYPE_HINT_DOCK);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(dock),TRUE);
    gtk_window_set_accept_focus(GTK_WINDOW(dock),FALSE);
    Panel *p=construct(dock);
    gtk_widget_show(dock);settle(180);wait_wall(p);
    if(narrow){
        gtk_label_set_text(GTK_LABEL(p->date_label),"Wednesday, December 23");
        gtk_label_set_text(GTK_LABEL(p->clock_label),"11:59 PM");
        gtk_label_set_text(GTK_LABEL(p->percent),"100%");
        dock_layout(p);
        settle(120);
        g_assert_cmpint(gtk_widget_get_allocated_width(dock),<=,536);
        g_assert_true(gtk_widget_get_mapped(p->controls));
        g_assert_true(gtk_widget_get_mapped(p->clock_label));
        g_assert_true(gtk_widget_get_mapped(p->status));
        g_file_set_contents("run/xdesx-model","A very long Android device model name used to exercise ellipsizing",-1,NULL);
        g_file_set_contents("run/apps.tsv","0\tClock\t\tandroid\tclock/Main\n1\tFiles\t\tandroid\tfiles/Main\n",-1,NULL);
        main_menu(p->main_button,p);settle(180);
        check_no_tooltips(p->bar,NULL);
        check_no_tooltips(p->launcher,NULL);
        Launcher *menu=g_object_get_data(G_OBJECT(p->launcher),"launcher");
        GtkWidget *bounds=menu->bounds;
        GtkAdjustment *h=gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(bounds));
        g_assert_cmpfloat(gtk_adjustment_get_upper(h),<=,gtk_adjustment_get_page_size(h)+1);
        GtkWidget *views=menu->views;
        g_assert_true(gtk_widget_get_parent(views)==gtk_widget_get_parent(menu->search));
        capture("narrow.png");
        gtk_widget_hide(p->launcher);settle(60);
        check_switches(p);
        gtk_stack_set_visible_child_name(GTK_STACK(p->stack),"input");
        settle(120);
        capture("narrow-switch.png");
        fit_status(p,1440);
        g_assert_true(gtk_widget_get_visible(p->date_label));
        puts("PASS narrow bar, launcher controls, date restoration");
        return 0;
    }
    g_assert_true(p->wall_auto);
    g_assert_null(p->board);
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(p->percent)),==,"86%");
    g_assert_cmpstr(p->output_info,==,"Studio Display\t1920 × 1200 · 60 Hz");
    Pixmap day=p->wallpaper;
    Window root;
    unsigned width,height,border,depth;
    int x,y;
    XGetGeometry(GDK_DISPLAY_XDISPLAY(gdk_display_get_default()),day,&root,&x,&y,&width,&height,&border,&depth);
    g_assert_cmpuint(width,==,wnck_screen_get_width(p->screen));
    g_assert_cmpuint(height,==,wnck_screen_get_height(p->screen));
    capture("desktop.png");
    g_file_set_contents("run/apps.tsv","0\tMail\t\tandroid\tmail/Main\n1\tCalendar\t\tandroid\tcalendar/Main\n2\tMac\t\tmac\n",-1,NULL);
    check_desktop_menu(p);check_picker(p);
    main_menu(p->main_button,p);settle(180);
    check_no_tooltips(p->bar,NULL);
    check_no_tooltips(p->launcher,NULL);
    check_popup(dock,p->launcher,14);capture("launcher.png");
    Launcher *l=g_object_get_data(G_OBJECT(p->launcher),"launcher");
    GtkToggleButton *toggle=g_object_get_data(G_OBJECT(p->launcher),"view-switch");
    gtk_entry_set_text(GTK_ENTRY(l->search),"Mail");filter_apps(NULL,l);
    gtk_toggle_button_set_active(toggle,TRUE);settle(70);
    g_assert_cmpstr(l->query,==,"mail");
    g_assert_cmpint(gtk_flow_box_get_max_children_per_line(GTK_FLOW_BOX(l->grid)),==,1);
    check_no_tooltips(p->launcher,NULL);
    first_result(NULL,l);settle(80);
    g_assert_null(p->launcher);
    g_assert_nonnull(strstr(gtk_label_get_text(GTK_LABEL(p->starting)),"Mail"));
    starting_done(p);
    main_menu(p->main_button,p);settle(140);
    l=g_object_get_data(G_OBJECT(p->launcher),"launcher");
    g_assert_true(l->list);capture("list.png");
    gtk_widget_hide(p->launcher);settle(80);
    g_assert_true(g_file_set_contents("run/mac-hosts","0123abcd\tOffice laptop\toffice.local\tuser\t0\t0\t0\n",-1,NULL));
    g_assert_null(mac_conflict("0123abcd","Office laptop","office.local","user"));
    g_assert_nonnull(mac_conflict("new","Another","OFFICE.local","user"));
    g_assert_nonnull(mac_conflict("new","Office laptop","other.local","user"));
    g_assert_null(mac_conflict("new","Another","office.local","another"));
    puts("PASS Mac profile identity and duplicate validation");
    mac_manager_open(p,FALSE);settle(140);capture("mac.png");
    gtk_widget_destroy(p->mac_manager);settle(90);
    show_volume(GTK_BUTTON(p->volume),p);settle(140);
    check_popup(dock,p->volume_popup,14);
    capture("volume.png");
    GtkWidget *rows=g_object_get_data(G_OBJECT(p->volume_popup),"routes");
    GList *items=gtk_container_get_children(GTK_CONTAINER(rows));
    g_assert_cmpuint(g_list_length(items),==,3);
    g_assert_cmpstr(g_object_get_data(G_OBJECT(items->next->data),"command"),==,"audio-12-1");
    g_list_free(items);
    GtkButton *mute=g_object_get_data(G_OBJECT(p->volume_popup),"mute");
    gtk_button_clicked(mute);g_assert_cmpfloat(gtk_adjustment_get_value(p->volume_level),==,0);
    gtk_button_clicked(mute);g_assert_cmpfloat(gtk_adjustment_get_value(p->volume_level),==,6);
    gtk_widget_hide(p->volume_popup);settle(70);
    gtk_button_clicked(GTK_BUTTON(p->status));settle(140);
    check_popup(dock,p->detail_popup,14);capture("calendar.png");
    MonthView *month=g_object_get_data(G_OBJECT(p->detail_popup),"calendar");
    g_assert_true(month->year==2026 && month->month==12 && month->day==17);
    gtk_button_clicked(GTK_BUTTON(month->next));
    g_assert_true(month->year==2027 && month->month==1);
    gtk_button_clicked(GTK_BUTTON(month->prev));
    g_assert_true(month->year==2026 && month->month==12);
    month->year=2024;month->month=1;month->day=31;
    calendar_turn(month->next,month);
    g_assert_true(month->month==2 && month->day==29);
    GdkEventKey arrow={.keyval=GDK_KEY_Right};
    calendar_key(NULL,&arrow,month);
    g_assert_true(month->month==3 && month->day==1);
    calendar_today(NULL,month);
    g_assert_true(month->year==2026 && month->month==12 && month->day==17);
    gtk_button_clicked(GTK_BUTTON(month->cells[1]));
    g_assert_cmpint(month->day,==,1);
    gtk_button_clicked(GTK_BUTTON(p->battery_button));settle(140);
    check_popup(dock,p->detail_popup,14);capture("battery.png");
    GtkLabel *charge=g_object_get_data(G_OBJECT(p->detail_popup),"level");
    g_assert_cmpstr(gtk_label_get_text(charge),==,"86%");
    puts("PASS calendar, battery, mute/restore, audio routes");
    show_controls(p->controls,p);settle(160);
    check_popup(dock,p->quick,14);
    g_assert_nonnull(p->quick);
    capture("quick.png");
    gtk_button_clicked(GTK_BUTTON(g_object_get_data(G_OBJECT(p->quick),"battery-tile")));
    g_assert_false(gtk_widget_get_visible(p->percent));
    gtk_button_clicked(GTK_BUTTON(g_object_get_data(G_OBJECT(p->quick),"dnd-tile")));
    gtk_widget_hide(p->quick);
    show_notifications(p->bell,p);settle(130);
    g_assert_nonnull(p->notification_popup);
    g_assert_true(gtk_switch_get_active(flag_switch(p,DESK_DND)));
    check_popup(dock,p->notification_popup,14);
    capture("notices.png");
    gtk_widget_hide(p->notification_popup);
    check_power();
    check_switches(p);
    capture("display.png");
    check_dropdown(p);
    const char *names[]={"display","appearance","wallpaper","linux","windows","input","audio","notifications","power","about"};
    for(unsigned i=0;i<G_N_ELEMENTS(names);i++) {
        gtk_stack_set_visible_child_name(GTK_STACK(p->stack),names[i]);
        settle(70);
        g_assert_cmpstr(gtk_stack_get_visible_child_name(GTK_STACK(p->stack)),==,names[i]);
        if(i==3){
            check_linux(p);
            gtk_stack_set_visible_child_name(g_object_get_data(G_OBJECT(p->stack),"linux-pages"),"system");
            settle(80);
        }
        g_autofree char *file=g_strdup_printf("settings-%s.png",names[i]);
        capture(file);
        if(i==2)capture("wall.png");
        if(i==6)capture("audio.png");
    }
    GtkComboBox *outputs=g_object_get_data(G_OBJECT(p->stack),"outputs");
    g_assert_cmpint(gtk_combo_box_get_active(outputs),==,1);
    g_assert_cmpint(gtk_tree_model_iter_n_children(gtk_combo_box_get_model(outputs),NULL),==,3);
    g_autofree char *saved_routes=p->routes;
    p->routes=g_strdup("13\t-2\tFailed\tSpeaker\tHDMI");
    update_outputs(p);
    g_assert_cmpint(gtk_combo_box_get_active(outputs),==,-1);
    GtkLabel *failure=g_object_get_data(G_OBJECT(p->stack),"output-info");
    g_assert_cmpstr(gtk_label_get_text(failure),==,T("未能切换声音输出，请重新选择设备。"));
    g_free(p->routes);
    p->routes=g_steal_pointer(&saved_routes);
    update_outputs(p);
    check_widgets(p);
    gtk_switch_set_active(flag_switch(p,DESK_NOTICES),FALSE);
    g_assert_false(p->flags&DESK_NOTICES);
    gtk_switch_set_active(flag_switch(p,DESK_NOTICES),TRUE);
    g_assert_cmpuint(day,==,p->wallpaper);
    snapshot(1,1,125,1);refresh(p);settle(220);wait_wall(p);
    g_assert_false(gtk_widget_get_sensitive(p->volume));
    g_assert_cmpuint(day,!=,p->wallpaper);
    gtk_stack_set_visible_child_name(GTK_STACK(p->stack),"audio");
    settle(150);capture("dark.png");
    gtk_stack_set_visible_child_name(GTK_STACK(p->stack),"wallpaper");
    settle(220);
    capture("wall-dark.png");
    check_wall_page(p);
    Pixmap night=p->wallpaper;
    g_file_set_contents("wallpaper-mode","fit",-1,NULL);
    paint_wallpaper(p);wait_wall(p);
    g_assert_cmpuint(p->wallpaper,==,night);
    g_assert_cmpstr(p->painted_mode,==,"auto");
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
    check_popup(dock,p->quick,24);
    g_assert_cmpint(gtk_widget_get_allocated_height(p->quick),<=,wnck_screen_get_height(p->screen));
    gtk_widget_hide(p->quick);
    g_assert_null(p->quick);
    gtk_widget_destroy(dock);
    puts("PASS native controls, notifications, 10 settings pages, widget and wallpaper");
    return 0;
}
