#include "titlebar-rule.h"
#include "panel-close.h"
// The class group is the Android package or the Linux application's WM_CLASS.
static void task_click(GtkButton *button, Panel *p) {
    GPtrArray *windows=g_object_get_data(G_OBJECT(button),"windows");
    if (!windows->len) return;
    if (windows->len==1) {
        WnckWindow *w=g_ptr_array_index(windows,0);
        if (wnck_window_is_active(w)) wnck_window_minimize(w);
        else activate_window(GTK_WIDGET(button),w);
        return;
    }
    GtkWidget *menu=gtk_menu_new();
    for (guint i=0;i<windows->len;i++) {
        WnckWindow *w=g_ptr_array_index(windows,i);
        g_signal_connect_object(item(menu,wnck_window_get_name(w)),"activate",G_CALLBACK(activate_window),w,0);
    }
    popup(menu,GTK_WIDGET(button));
}
static void toggle_task_fullscreen(GtkMenuItem *entry,WnckWindow *w) {
    gboolean fullscreen=wnck_window_is_fullscreen(w);
    activate_window(GTK_WIDGET(entry),w);
    wnck_window_set_fullscreen(w,!fullscreen);
}
static void move_task(GtkMenuItem *entry,WnckWindow *w) {
    activate_window(GTK_WIDGET(entry),w);
    wnck_window_keyboard_move(w);
}
/* Placement is decided against the WM's current work area, including
 * struts and title bars. Never replay a position cached when a menu opened. */
static void tile_task(GtkMenuItem *entry,WnckWindow *w) {
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    XEvent msg={.xclient={.type=ClientMessage,.format=32,.window=wnck_window_get_xid(w),
        .message_type=XInternAtom(d,"_XDESX_TILE_WINDOW",False)}};
    msg.xclient.data.l[0]=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(entry),"placement"));
    activate_window(GTK_WIDGET(entry),w);
    XSendEvent(d,DefaultRootWindow(d),False,SubstructureRedirectMask,&msg);
    XFlush(d);
}

static void toggle_titlebar(GtkCheckMenuItem *entry,WnckWindow *w) {
    const char *klass=wnck_window_get_class_group_name(w);
    char *path=desktopTitlebarPath(klass);
    if (!path) return;
    gboolean enabled=gtk_check_menu_item_get_active(entry);
    gboolean saved=enabled ? (g_mkdir_with_parents("config/titlebars",0700)==0 &&
        g_file_set_contents(path,"1",1,NULL)) : unlink(path)==0;
    g_free(path);
    if (!saved) { g_warning("Could not save titlebar preference"); return; }
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    Atom rule=XInternAtom(d,"_XDESX_TITLEBAR_RULE",False);
    unsigned long value=enabled;
    gdk_x11_display_error_trap_push(gdk_display_get_default());
    for (GList *l=wnck_screen_get_windows(wnck_window_get_screen(w));l;l=l->next) {
        WnckWindow *other=l->data;
        if (wnck_window_get_window_type(other)==WNCK_WINDOW_NORMAL &&
            !g_strcmp0(klass,wnck_window_get_class_group_name(other)))
            XChangeProperty(d,wnck_window_get_xid(other),rule,XA_CARDINAL,32,
                PropModeReplace,(unsigned char*)&value,1);
    }
    gdk_x11_display_error_trap_pop_ignored(gdk_display_get_default());
}
static GtkWidget *task_window_menu(WnckWindow *w) {
    GtkWidget *other=wnck_action_menu_new(w);
    if (wnck_window_get_window_type(w)!=WNCK_WINDOW_NORMAL ||
        g_strcmp0(wnck_window_get_class_group_name(w),"XdesxSettings")==0) return other;
    GtkWidget *menu=gtk_menu_new();
    GtkWidget *move=item(menu,T("移动"));
    gtk_widget_set_sensitive(move,(wnck_window_get_actions(w)&WNCK_WINDOW_ACTION_MOVE)!=0);
    g_signal_connect_object(move,"activate",G_CALLBACK(move_task),w,0);
    if(!wnck_window_get_transient(w) && !wnck_window_is_fullscreen(w)){
        const char *names[]={T("恢复原来大小"),T("贴靠左半屏"),T("贴靠右半屏"),
            T("贴靠左上角"),T("贴靠右上角"),T("贴靠左下角"),T("贴靠右下角")};
        GtkWidget *tiles=gtk_menu_new();
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(item(menu,T("贴靠"))),tiles);
        for(int i=1;i<=7;i++){
            int action=i%7;
            GtkWidget *entry=item(action?tiles:menu,names[action]);
            g_object_set_data(G_OBJECT(entry),"placement",GINT_TO_POINTER(action));
            g_signal_connect_object(entry,"activate",G_CALLBACK(tile_task),w,0);
        }
    }
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    Atom type=None; int format; unsigned long count,remaining; unsigned char *key=NULL;
    if (XGetWindowProperty(d,wnck_window_get_xid(w),XInternAtom(d,"_XDESX_KEY",False),0,8,
            False,XA_STRING,&type,&format,&count,&remaining,&key)==Success && type==XA_STRING && format==8 && key && count==32 && remaining==0) {
        char *op=g_strdup_printf("full-%.*s",32,key);
        command(menu,T("全屏"),op);
        g_free(op);
    } else if (wnck_window_get_actions(w)&WNCK_WINDOW_ACTION_FULLSCREEN) {
        GtkWidget *entry=item(menu,wnck_window_is_fullscreen(w)?T("返回窗口"):T("全屏"));
        g_signal_connect_object(entry,"activate",G_CALLBACK(toggle_task_fullscreen),w,0);
    }
    const char *klass=wnck_window_get_class_group_name(w);
    if (type==None && klass && *klass && !g_str_has_prefix(klass,"Xdesx") &&
        !wnck_window_get_transient(w)) {
        char *path=desktopTitlebarPath(klass);
        GtkWidget *entry=gtk_check_menu_item_new_with_label(T("使用系统标题栏"));
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(entry),g_file_test(path,G_FILE_TEST_IS_REGULAR));
        g_free(path);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu),entry);
        gtk_widget_show(entry);
        g_signal_connect_object(entry,"toggled",G_CALLBACK(toggle_titlebar),w,0);
    }
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(item(menu,T("更多窗口操作"))),other);
    if (key) XFree(key);
    return menu;
}
static void toggle_desktop(GtkMenuItem *,Panel *);
static void desktop_apps(GtkMenuItem *entry,Panel *p) {
    if(!p->launcher || !gtk_widget_get_visible(p->launcher))gtk_button_clicked(GTK_BUTTON(p->main_button));
}
static void desktop_section(GtkMenuItem *entry,Panel *p) {
    settings_open(NULL,p);
    gtk_stack_set_visible_child_name(GTK_STACK(p->stack),g_object_get_data(G_OBJECT(entry),"section"));
}
static gboolean desktop_glyph(GtkWidget *w,cairo_t *cr,Panel *p) {
    status_canvas(w,cr,p);
    int icon=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w),"glyph"));
    if(icon==0 || icon==1){
        for(int i=0;i<4;i++)if(icon!=1 || i!=1)cairo_rectangle(cr,2+(i%2)*9,2+(i/2)*9,6.5,6.5);
        if(icon==1){cairo_move_to(cr,11,5);cairo_line_to(cr,18,5);cairo_move_to(cr,14.5,1.5);cairo_line_to(cr,14.5,8.5);}
    }else if(icon==2){
        cairo_rectangle(cr,2,3,16,14);cairo_move_to(cr,2,13);cairo_line_to(cr,7,8);
        cairo_line_to(cr,15,17);cairo_move_to(cr,15,7);cairo_arc(cr,13.5,7,1.5,0,2*G_PI);
    }else{
        cairo_rectangle(cr,2,3,16,12);
        if(icon==3){cairo_move_to(cr,2,7);cairo_line_to(cr,18,7);cairo_move_to(cr,8,7);cairo_line_to(cr,8,15);}
        else {cairo_move_to(cr,10,15);cairo_line_to(cr,10,18);cairo_move_to(cr,6,18);cairo_line_to(cr,14,18);}
    }
    cairo_stroke(cr);
    return FALSE;
}
static GtkWidget *desktop_item(GtkWidget *menu,Panel *p,const char *label,int glyph) {
    GtkWidget *entry=gtk_menu_item_new(),*row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,10),*art=gtk_drawing_area_new();
    gtk_widget_set_size_request(art,20*p->scale/100,20*p->scale/100);
    g_object_set_data(G_OBJECT(art),"glyph",GINT_TO_POINTER(glyph));
    g_signal_connect(art,"draw",G_CALLBACK(desktop_glyph),p);
    gtk_box_pack_start(GTK_BOX(row),art,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(row),gtk_label_new(label),FALSE,FALSE,0);
    gtk_container_add(GTK_CONTAINER(entry),row);
    atk_object_set_name(gtk_widget_get_accessible(entry),label);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu),entry);
    return entry;
}
static GtkWidget *desktop_menu(Panel *p) {
    GtkWidget *menu=gtk_menu_new();
    g_signal_connect(desktop_item(menu,p,T("所有应用"),0),"activate",G_CALLBACK(desktop_apps),p);
    g_signal_connect(desktop_item(menu,p,T("添加小组件"),1),"activate",G_CALLBACK(widget_manager),p);
    GtkWidget *bg=desktop_item(menu,p,T("桌面背景"),2);
    g_object_set_data(G_OBJECT(bg),"section","wallpaper");
    g_signal_connect(bg,"activate",G_CALLBACK(desktop_section),p);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu),gtk_separator_menu_item_new());
    g_signal_connect(desktop_item(menu,p,wnck_screen_get_showing_desktop(p->screen)?T("恢复窗口"):T("显示桌面"),3),
        "activate",G_CALLBACK(toggle_desktop),p);
    GtkWidget *display=desktop_item(menu,p,T("显示设置"),4);
    g_object_set_data(G_OBJECT(display),"section","display");
    g_signal_connect(display,"activate",G_CALLBACK(desktop_section),p);
    return menu;
}
/* xdesx-wm asks for a window's menu at a point, or for the launcher. */
static GdkFilterReturn panel_request(GdkXEvent *raw,GdkEvent *unused,gpointer launcher) {
    (void)unused;
    XEvent *e=raw;
    if (e->type!=PropertyNotify || e->xproperty.state!=PropertyNewValue ||
        e->xproperty.window!=DefaultRootWindow(e->xproperty.display)) return GDK_FILTER_CONTINUE;
    Display *d=e->xproperty.display;
    static Atom request;
    if (!request) request=XInternAtom(d,"_XDESX_PANEL_REQUEST",False);
    if (e->xproperty.atom!=request) return GDK_FILTER_CONTINUE;
    Atom type=None; int format=0; unsigned long n=0,left; unsigned char *data=NULL;
    if (XGetWindowProperty(d,e->xproperty.window,request,0,4,False,XA_CARDINAL,&type,&format,&n,&left,&data)==Success &&
        type==XA_CARDINAL && format==32 && n==4) {
        unsigned long *v=(unsigned long *)data;
        WnckWindow *w=v[0]==1?wnck_window_get(v[1]):NULL;
        Panel *p=v[0]==3?g_object_get_data(G_OBJECT(launcher),"desktop-panel"):NULL;
        if (v[0]==2) gtk_button_clicked(GTK_BUTTON(launcher));
        else if (w || p) {
            GdkWindow *root=gdk_get_default_root_window();
            GdkRectangle at={(int)v[2],(int)v[3],1,1};
            /* GTK takes the device and the time to grab with from an event. */
            g_autoptr(GdkEvent) event=gdk_event_new(GDK_BUTTON_RELEASE);
            event->button.window=g_object_ref(root);
            event->button.time=e->xproperty.time;
            gdk_event_set_device(event,gdk_seat_get_pointer(gdk_display_get_default_seat(gdk_display_get_default())));
            GtkWidget *menu=p?desktop_menu(p):task_window_menu(w);
            g_signal_connect_swapped(menu,"selection-done",G_CALLBACK(gtk_widget_destroy),menu);
            gtk_widget_show_all(menu);
            gtk_menu_popup_at_rect(GTK_MENU(menu),root,&at,GDK_GRAVITY_SOUTH_WEST,GDK_GRAVITY_NORTH_WEST,event);
        }
    }
    if (data) XFree(data);
    return GDK_FILTER_CONTINUE;
}
static void toggle_desktop(GtkMenuItem *entry,Panel *p) {
    wnck_screen_toggle_showing_desktop(p->screen,!wnck_screen_get_showing_desktop(p->screen));
}
static void close_task(GtkMenuItem *entry,WnckWindow *w) {
    (void)entry;
    wnck_window_close(w,gtk_get_current_event_time());
}
static gboolean task_context(GtkWidget *button,GdkEventButton *event,Panel *p) {
    if (event->button!=3) return FALSE;
    GPtrArray *windows=g_object_get_data(G_OBJECT(button),"windows");
    if (!windows->len) return TRUE;
    GtkWidget *menu;
    if (windows->len==1) {
        menu=task_window_menu(g_ptr_array_index(windows,0));
    } else {
        menu=gtk_menu_new();
        for (guint i=0;i<windows->len;i++) {
            WnckWindow *w=g_ptr_array_index(windows,i);
            GtkWidget *entry=item(menu,wnck_window_get_name(w));
            gtk_menu_item_set_submenu(GTK_MENU_ITEM(entry),task_window_menu(w));
        }
        GtkWidget *all=item(menu,T("全部关闭"));
        for (guint i=0;i<windows->len;i++)
            g_signal_connect_object(all,"activate",G_CALLBACK(close_task),g_ptr_array_index(windows,i),0);
    }
    g_signal_connect(item(menu,wnck_screen_get_showing_desktop(p->screen)?T("恢复窗口"):T("显示桌面")),
        "activate",G_CALLBACK(toggle_desktop),p);
    popup(menu,button);
    return TRUE;
}
static gboolean scroll_tasks(GtkWidget *widget,GdkEventScroll *e,gpointer unused) {
    GtkAdjustment *adj=gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(widget));
    double dx=0,dy=0;
    if (!gdk_event_get_scroll_deltas((GdkEvent*)e,&dx,&dy))
        dy=(e->direction==GDK_SCROLL_UP || e->direction==GDK_SCROLL_LEFT)?-1:1;
    gtk_adjustment_set_value(adj,gtk_adjustment_get_value(adj)+(dx?dx:dy)*48);
    return TRUE;
}
static gint task_order(gconstpointer a,gconstpointer b) {
    return wnck_window_get_sort_order((WnckWindow*)a)-wnck_window_get_sort_order((WnckWindow*)b);
}
// The active mark is independent of the button's rounded hover outline.
// Match .task.focused:after (18 x 3 including both caps) at desktop scale.
static gboolean draw_task_indicator(GtkWidget *button,cairo_t *cr,Panel *p) {
    GtkStyleContext *style=gtk_widget_get_style_context(button);
    if (!gtk_style_context_has_class(style,"active")) return FALSE;
    int width=(18*p->scale+50)/100, height=(3*p->scale+50)/100;
    double left=(gtk_widget_get_allocated_width(button)-width)/2.0;
    double y=gtk_widget_get_allocated_height(button)-height/2.0;
    GdkRGBA color;
    gtk_style_context_get_color(style,gtk_style_context_get_state(style),&color);
    gdk_cairo_set_source_rgba(cr,&color);
    cairo_set_line_width(cr,height);
    cairo_set_line_cap(cr,CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr,left+height/2.0,y);
    cairo_line_to(cr,left+width-height/2.0,y);
    cairo_stroke(cr);
    return FALSE;
}
static GtkWidget *task_button(Panel *p) {
    GtkWidget *btn=gtk_button_new();
    gtk_widget_set_focus_on_click(btn,FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(btn),"task");
    g_signal_connect_after(btn,"draw",G_CALLBACK(draw_task_indicator),p);
    return btn;
}
static void task_class(GtkWidget *button,const char *name,gboolean on) {
    GtkStyleContext *style=gtk_widget_get_style_context(button);
    if (on) gtk_style_context_add_class(style,name);
    else gtk_style_context_remove_class(style,name);
}
static void highlight_task(GtkWidget *button,gpointer active) {
    GPtrArray *members=g_object_get_data(G_OBJECT(button),"windows");
    gboolean attention=FALSE;
    for (guint i=0;i<members->len;i++) {
        WnckWindow *w=g_ptr_array_index(members,i);
        attention|=w!=active && wnck_window_needs_attention(w);
    }
    task_class(button,"active",active && g_ptr_array_find(members,active,NULL));
    task_class(button,"attention",attention);
}
static void starting_active(Panel *p,WnckWindow *w);
static void active_task_changed(WnckScreen *screen,WnckWindow *previous,Panel *p) {
    starting_active(p,wnck_screen_get_active_window(screen));
    action("x-active-changed");
    queue_anchor(p);
    update_fullscreen(p);
    gtk_container_foreach(GTK_CONTAINER(p->tasks),highlight_task,wnck_screen_get_active_window(screen));
}
enum { TASK_TITLE=1, TASK_ICON=2 };
// Setting a tooltip on an already visible button queues a display-wide pointer
// query. Read the cached name on hover instead of doing that on every title event.
static gboolean task_tooltip(GtkWidget *button,gint x,gint y,gboolean keyboard,GtkTooltip *tooltip,gpointer unused) {
    gtk_tooltip_set_text(tooltip,g_object_get_data(G_OBJECT(button),"task-title"));
    return TRUE;
}
static void tasks_visible(Panel *p) {
    g_autoptr(GList) tasks=gtk_container_get_children(GTK_CONTAINER(p->tasks));
    gboolean any=tasks || gtk_widget_get_visible(p->starting);
    gtk_widget_set_visible(p->separator,any);
    gtk_widget_set_visible(p->task_scroll,any);
}
/* A launch says so in the task bar until a window opens, or for 20 seconds. */
static gboolean starting_done(gpointer data) {
    Panel *p=data;
    cancel_timer(&p->starting_timer);
    gtk_widget_hide(p->starting);
    tasks_visible(p);
    return G_SOURCE_REMOVE;
}
static void task_starting(Panel *p,const char *name) {
    g_autofree gchar *text=g_strdup_printf("%s %s…",T("正在启动"),name);
    cancel_timer(&p->starting_timer);
    g_object_set_data_full(G_OBJECT(p->starting),"app",g_utf8_casefold(name,-1),g_free);
    gtk_label_set_text(GTK_LABEL(p->starting),text);
    gtk_widget_show(p->starting);
    tasks_visible(p);
    p->starting_timer=g_timeout_add_seconds(20,starting_done,p);
}
/* The launch of an application that is already open may only activate it.
 * ponytail: compares names, the time limit covers applications named otherwise. */
static void starting_active(Panel *p,WnckWindow *w) {
    if (!w || !p->starting_timer) return;
    const char *app=g_object_get_data(G_OBJECT(p->starting),"app");
    const char *names[]={wnck_window_get_name(w),wnck_window_get_class_group_name(w)};
    for (int i=0;i<2;i++) {
        g_autofree gchar *name=g_utf8_casefold(names[i]?names[i]:"",-1);
        if (*name && (strstr(app,name) || strstr(name,app))) { starting_done(p); return; }
    }
}
static void refresh_task(GtkWidget *btn,gpointer data) {
    guint changes=GPOINTER_TO_UINT(g_object_steal_data(G_OBJECT(btn),"task-changes"));
    if (!changes) return;
    Panel *p=data;
    GPtrArray *members=g_object_get_data(G_OBJECT(btn),"windows");
    if (!members->len) return;
    WnckWindow *w=g_ptr_array_index(members,0);
    if (changes & TASK_TITLE) {
        g_autofree gchar *group_title=NULL;
        if (members->len>1)
            group_title=g_strdup_printf("%s (%u)",wnck_class_group_get_name(wnck_window_get_class_group(w)),members->len);
        const char *title=group_title?group_title:wnck_window_get_name(w);
        if(!title)title="";
        if (g_strcmp0(g_object_get_data(G_OBJECT(btn),"task-title"),title)) {
            g_object_set_data_full(G_OBJECT(btn),"task-title",g_strdup(title),g_free);
            atk_object_set_name(gtk_widget_get_accessible(btn),title);
            if (gtk_widget_get_state_flags(btn)&GTK_STATE_FLAG_PRELIGHT)
                gtk_widget_trigger_tooltip_query(btn);
        }
    }
    if (changes & TASK_ICON) {
        GtkWidget *image=g_object_get_data(G_OBJECT(btn),"image");
        GdkPixbuf *original=wnck_window_get_icon(w);
        g_autoptr(GdkPixbuf) icon=NULL;
        if (original) {
            int side=MAX(16,(24*p->scale+50)/100);
            int ow=gdk_pixbuf_get_width(original),oh=gdk_pixbuf_get_height(original);
            icon=gdk_pixbuf_scale_simple(original,ow>=oh?side:MAX(1,side*ow/oh),oh>=ow?side:MAX(1,side*oh/ow),GDK_INTERP_HYPER);
        }
        if(icon) gtk_image_set_from_pixbuf(GTK_IMAGE(image),icon);
        else gtk_image_set_from_icon_name(GTK_IMAGE(image),"application-x-executable",GTK_ICON_SIZE_BUTTON);
    }
}
// Group membership changes only on a structural rebuild. Never allocate a
// label or lay out a task again in response to a window title change.
static GtkWidget *task_face(GtkWidget *image,guint count,int scale) {
    if(count<2)return image;
    GtkWidget *overlay=gtk_overlay_new();
    gtk_container_add(GTK_CONTAINER(overlay),image);
    char text[2]={count<10 ? (char)('0'+count) : 0,0};
    GtkWidget *badge=gtk_label_new(text);
    gtk_widget_set_name(badge,count<10 ? "task-count" : "task-dot");
    int side=((count<10 ? 16 : 8)*scale+50)/100;
    gtk_widget_set_size_request(badge,side,side);
    gtk_widget_set_halign(badge,GTK_ALIGN_END);
    gtk_widget_set_valign(badge,GTK_ALIGN_START);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay),badge);
    gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay),badge,TRUE);
    return overlay;
}
static void attach_task_image(GtkWidget *btn,gpointer data) {
    Panel *p=data;
    GPtrArray *members=g_object_get_data(G_OBJECT(btn),"windows");
    GtkWidget *image=gtk_image_new();
    int slot=(PANEL_TASK_ICON*p->scale+50)/100;
    gtk_widget_set_size_request(image,slot,slot);
    g_object_set_data(G_OBJECT(btn),"image",image);
    gtk_container_add(GTK_CONTAINER(btn),task_face(image,members->len,p->scale));
    refresh_task(btn,p);
}
static gboolean rebuild_tasks(gpointer data) {
    Panel *p=data;
    p->tasks_idle=0;
    if (!p->tasks_rebuild) {
        gtk_container_foreach(GTK_CONTAINER(p->tasks),refresh_task,p);
        return G_SOURCE_REMOVE;
    }
    p->tasks_rebuild=FALSE;
    gtk_container_foreach(GTK_CONTAINER(p->tasks),(GtkCallback)gtk_widget_destroy,NULL);
    GHashTable *groups=g_hash_table_new(g_direct_hash,g_direct_equal);
    GList *sorted=g_list_sort(g_list_copy(wnck_screen_get_windows(p->screen)),task_order);
    for (GList *l=sorted;l;l=l->next) {
        WnckWindow *w=l->data;
        if (wnck_window_is_skip_tasklist(w)) continue;
        WnckClassGroup *group=wnck_window_get_class_group(w);
        gpointer id=(group && *wnck_class_group_get_id(group))?(gpointer)group:(gpointer)w;
        GtkWidget *btn=g_hash_table_lookup(groups,id);
        if (!btn) {
            btn=task_button(p);
            GPtrArray *members=g_ptr_array_new_with_free_func(g_object_unref);
            g_object_set_data_full(G_OBJECT(btn),"windows",members,(GDestroyNotify)g_ptr_array_unref);
            gtk_widget_set_has_tooltip(btn,TRUE);
            g_signal_connect(btn,"query-tooltip",G_CALLBACK(task_tooltip),NULL);
            g_object_set_data(G_OBJECT(btn),"task-changes",GUINT_TO_POINTER(TASK_TITLE|TASK_ICON));
            g_signal_connect(btn,"clicked",G_CALLBACK(task_click),p);
            g_signal_connect(btn,"button-press-event",G_CALLBACK(task_context),p);
            gtk_box_pack_start(GTK_BOX(p->tasks),btn,FALSE,FALSE,0);
            g_hash_table_insert(groups,id,btn);
        }
        GPtrArray *members=g_object_get_data(G_OBJECT(btn),"windows");
        g_ptr_array_add(members,g_object_ref(w));
    }
    g_hash_table_unref(groups);
    g_list_free(sorted);
    gtk_container_foreach(GTK_CONTAINER(p->tasks),attach_task_image,p);
    gtk_container_foreach(GTK_CONTAINER(p->tasks),highlight_task,wnck_screen_get_active_window(p->screen));
    gtk_widget_show_all(p->tasks);
    tasks_visible(p);
    return G_SOURCE_REMOVE;
}
static void schedule_tasks(Panel *p) {
    p->tasks_rebuild=TRUE;
    if (!p->tasks_idle) p->tasks_idle=g_idle_add(rebuild_tasks,p);
}
// A structural change supersedes pending per-button updates in this idle cycle.
typedef struct { WnckWindow *window; guint changed; gboolean found; } TaskChange;
static void mark_task(GtkWidget *btn,gpointer data) {
    TaskChange *change=data;
    if (change->found) return;
    GPtrArray *members=g_object_get_data(G_OBJECT(btn),"windows");
    if (!members->len) return;
    if (change->changed==TASK_ICON ? g_ptr_array_index(members,0)!=change->window :
        !g_ptr_array_find(members,change->window,NULL)) return;
    guint flags=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(btn),"task-changes"));
    g_object_set_data(G_OBJECT(btn),"task-changes",GUINT_TO_POINTER(flags|change->changed));
    change->found=TRUE;
}
static void update_task(Panel *p,WnckWindow *w,guint changed) {
    if (p->tasks_rebuild) return;
    TaskChange change={w,changed,FALSE};
    gtk_container_foreach(GTK_CONTAINER(p->tasks),mark_task,&change);
    if (change.found && !p->tasks_idle) p->tasks_idle=g_idle_add(rebuild_tasks,p);
}
static void task_name_changed(WnckWindow *w,Panel *p) {
    update_task(p,w,TASK_TITLE);
}
static void task_icon_changed(WnckWindow *w,Panel *p) {
    update_task(p,w,TASK_ICON);
}
// libwnck owns the windows. Holding a reference until the next idle rebuild
// can finalize one after its class group was destroyed on a WM restart.
// Release on window-closed, before libwnck tears down the class group.
static void forget_task_window(GtkWidget *button,gpointer window) {
    GPtrArray *members=g_object_get_data(G_OBJECT(button),"windows");
    g_ptr_array_remove(members,window);
}
static void task_list_changed(WnckScreen *s,WnckWindow *w,Panel *p) {
    gtk_container_foreach(GTK_CONTAINER(p->tasks),forget_task_window,w);
    update_fullscreen(p);
    schedule_tasks(p);
}
static void task_state(WnckWindow *w,WnckWindowState changed,WnckWindowState state,Panel *p) {
    if (changed & WNCK_WINDOW_STATE_SKIP_TASKLIST) schedule_tasks(p);
    if (changed & (WNCK_WINDOW_STATE_DEMANDS_ATTENTION|WNCK_WINDOW_STATE_URGENT))
        gtk_container_foreach(GTK_CONTAINER(p->tasks),highlight_task,wnck_screen_get_active_window(p->screen));
}
static void task_opened(WnckScreen *s,WnckWindow *w,Panel *p) {
    (void)s;
    if (p->starting_timer && !wnck_window_is_skip_tasklist(w)) starting_done(p);
}
static void watch_task(WnckScreen *s,WnckWindow *w,Panel *p) {
    g_signal_connect(w,"name-changed",G_CALLBACK(task_name_changed),p);
    g_signal_connect(w,"icon-changed",G_CALLBACK(task_icon_changed),p);
    g_signal_connect_swapped(w,"class-changed",G_CALLBACK(schedule_tasks),p);
    g_signal_connect(w,"geometry-changed",G_CALLBACK(anchor_geometry),p);
    g_signal_connect(w,"state-changed",G_CALLBACK(task_state),p);
    schedule_tasks(p);
}
