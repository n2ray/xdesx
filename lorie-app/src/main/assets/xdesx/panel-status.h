/* Transient status panels use the same inset and work area as the launcher. */
static void status_closed(GtkWidget *w,GtkWidget **slot){
    if(*slot==w)*slot=NULL;
}
static GtkWidget *status_body(Panel *p,GtkWidget **slot,GtkWidget *anchor,const char *title) {
    if(*slot && g_object_get_data(G_OBJECT(*slot),"anchor")==anchor){gtk_widget_hide(*slot);return NULL;}
    GtkWidget *others[]={p->detail_popup,p->volume_popup,p->launcher,p->notification_popup,p->quick};
    for(guint i=0;i<G_N_ELEMENTS(others);i++)if(others[i])gtk_widget_hide(others[i]);
    GtkWidget *w=*slot=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    g_signal_connect(w,"destroy",G_CALLBACK(status_closed),slot);
    g_object_set_data(G_OBJECT(w),"anchor",anchor);
    gtk_widget_set_name(w,"xdesx-controls");
    gtk_window_set_title(GTK_WINDOW(w),title);
    GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_AUTOMATIC,GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(w),scroll);
    GtkWidget *body=gtk_box_new(GTK_ORIENTATION_VERTICAL,10*p->scale/100);
    gtk_container_set_border_width(GTK_CONTAINER(body),14*p->scale/100);
    gtk_container_add(GTK_CONTAINER(scroll),body);
    g_signal_connect_after(w,"hide",G_CALLBACK(gtk_widget_destroy),NULL);
    return body;
}
static void status_fit(Panel *p,GtkWidget *w) {
    GtkWidget *anchor=g_object_get_data(G_OBJECT(w),"anchor");
    GdkRectangle area=popup_bounds(p,anchor);
    GtkWidget *scroll=gtk_bin_get_child(GTK_BIN(w)),*content=gtk_bin_get_child(GTK_BIN(scroll));
    int width=MAX(1,MIN(350*p->scale/100,area.width-4)),height;
    gtk_widget_get_preferred_height_for_width(content,width,NULL,&height);
    gtk_widget_set_size_request(scroll,width,MAX(1,MIN(height,area.height-4)));
    popup_position(p,GTK_WINDOW(w),anchor);
}
static void status_present(Panel *p,GtkWidget *w) {
    gtk_widget_show_all(gtk_bin_get_child(GTK_BIN(w)));
    status_fit(p,w);
    panel_popup(p,GTK_WINDOW(w),g_object_get_data(G_OBJECT(w),"anchor"));
}
static void battery_changed(Panel *p) {
    if(!p->detail_popup)return;
    GtkLabel *level=g_object_get_data(G_OBJECT(p->detail_popup),"level");
    if(!level)return;
    char value[24];
    g_snprintf(value,sizeof value,"%d%%",p->battery);
    gtk_label_set_text(level,p->battery>=0?value:"—");
    GtkLabel *state=g_object_get_data(G_OBJECT(p->detail_popup),"state");
    gtk_label_set_text(state,p->battery<0?T("电量未知"):p->charging?T("充电中"):T("正在使用电池"));
}
static void show_battery(GtkWidget *button,Panel *p) {
    GtkWidget *body=status_body(p,&p->detail_popup,button,T("手机电池"));
    if(!body)return;
    gtk_box_pack_start(GTK_BOX(body),panel_heading(p,T("手机电池"),"power"),FALSE,FALSE,0);
    GtkWidget *level=gtk_label_new(NULL),*state=gtk_label_new(NULL);
    g_object_set_data(G_OBJECT(p->detail_popup),"level",level);
    g_object_set_data(G_OBJECT(p->detail_popup),"state",state);
    gtk_style_context_add_class(gtk_widget_get_style_context(level),"charge-level");
    gtk_box_pack_start(GTK_BOX(body),level,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(body),state,FALSE,FALSE,0);
    battery_changed(p);
    gtk_box_pack_start(GTK_BOX(body),ui_toggle(p,T("电量百分比"),DESK_BATTERY),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(body),section_button(p,T("性能与电源"),"power"),FALSE,FALSE,0);
    status_present(p,p->detail_popup);
}
/* GTK's month names come from the process locale. The desktop language can
 * change independently, so build a Monday-first month only while it is open. */
typedef struct {
    Panel *panel;
    GtkWidget *title,*prev,*next,*cells[42];
    int year,month,day;
} MonthView;
static void calendar_render(MonthView *v) {
    static const char *names[]={"January","February","March","April","May","June","July","August","September","October","November","December"};
    g_autofree char *title=ui_language==1?g_strdup_printf("%s %d",names[v->month-1],v->year):
        g_strdup_printf("%d年 %d月",v->year,v->month);
    gtk_label_set_text(GTK_LABEL(v->title),title);
    gtk_widget_set_sensitive(v->prev,v->year>1 || v->month>1);
    gtk_widget_set_sensitive(v->next,v->year<9999 || v->month<12);
    GDate first;
    g_date_clear(&first,1);
    g_date_set_dmy(&first,1,v->month,v->year);
    int offset=g_date_get_weekday(&first)-1,days=g_date_get_days_in_month(v->month,v->year);
    v->day=MIN(v->day,days);
    for(int i=0;i<42;i++){
        GtkWidget *cell=v->cells[i];
        int n=i-offset+1;
        gtk_widget_set_visible(cell,n>=1 && n<=days);
        if(n<1 || n>days)continue;
        char text[8];g_snprintf(text,sizeof text,"%d",n);
        gtk_button_set_label(GTK_BUTTON(cell),text);
        g_autofree char *date=g_strdup_printf("%04d-%02d-%02d",v->year,v->month,n);
        atk_object_set_name(gtk_widget_get_accessible(cell),date);
        GtkStyleContext *style=gtk_widget_get_style_context(cell);
        if(n==v->day)gtk_style_context_add_class(style,"chosen");
        else gtk_style_context_remove_class(style,"chosen");
        gtk_widget_set_can_focus(cell,n==v->day);
    }
}
static void calendar_today(GtkWidget *button,MonthView *v) {
    Panel *p=v->panel;
    GDate date;
    g_date_clear(&date,1);
    if(p->year>0 && p->year<=9999 && g_date_valid_dmy(p->day,p->month,p->year))g_date_set_dmy(&date,p->day,p->month,p->year);
    else g_date_set_time_t(&date,time(NULL));
    v->year=g_date_get_year(&date);v->month=g_date_get_month(&date);v->day=g_date_get_day(&date);
    calendar_render(v);
}
static void calendar_turn(GtkWidget *button,MonthView *v){
    if(!gtk_widget_get_sensitive(button))return;
    v->month+=button==v->prev?-1:1;
    if(v->month==13){v->month=1;v->year++;}
    if(v->month==0){v->month=12;v->year--;}
    calendar_render(v);
}
static void calendar_select(GtkButton *button,MonthView *v){
    int selected=atoi(gtk_button_get_label(button));
    if(selected==v->day)return;
    v->day=selected;
    calendar_render(v);
    gtk_widget_grab_focus(GTK_WIDGET(button));
}
static gboolean calendar_key(GtkWidget *cell,GdkEventKey *event,MonthView *v){
    int step=event->keyval==GDK_KEY_Left?-1:event->keyval==GDK_KEY_Right?1:
             event->keyval==GDK_KEY_Up?-7:event->keyval==GDK_KEY_Down?7:0;
    if(!step)return FALSE;
    int days=g_date_get_days_in_month(v->month,v->year);
    int next=v->day+step;
    if(next<1 || next>days){
        GtkWidget *arrow=next<1?v->prev:v->next;
        if(!gtk_widget_get_sensitive(arrow))return TRUE;
        calendar_turn(arrow,v);
        next+=next<1?g_date_get_days_in_month(v->month,v->year):-days;
    }
    v->day=next;
    calendar_render(v);
    for(int i=0;i<42;i++)if(gtk_widget_get_visible(v->cells[i]) && gtk_widget_get_can_focus(v->cells[i]))
        gtk_widget_grab_focus(v->cells[i]);
    return TRUE;
}
static void launch_calendar(GtkWidget *button,Panel *p) {
    gtk_widget_hide(p->detail_popup);
    open_shortcut(p->status,"run/calendar-apps");
}
static void show_calendar(GtkWidget *button,Panel *p) {
    GtkWidget *body=status_body(p,&p->detail_popup,button,T("日历"));
    if(!body)return;
    MonthView *v=g_new0(MonthView,1);v->panel=p;
    g_object_set_data_full(G_OBJECT(p->detail_popup),"calendar",v,g_free);
    GtkWidget *grid=gtk_grid_new(),*row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4);
    gtk_widget_set_size_request(grid,-1,224*p->scale/100);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid),TRUE);
    gtk_grid_set_row_homogeneous(GTK_GRID(grid),TRUE);
    gtk_widget_set_name(grid,"month-grid");
    v->title=gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(v->title),0);
    gtk_style_context_add_class(gtk_widget_get_style_context(v->title),"card-title");
    v->prev=gtk_button_new_with_label("‹");v->next=gtk_button_new_with_label("›");
    atk_object_set_name(gtk_widget_get_accessible(v->prev),T("上个月"));
    atk_object_set_name(gtk_widget_get_accessible(v->next),T("下个月"));
    g_signal_connect(v->prev,"clicked",G_CALLBACK(calendar_turn),v);
    g_signal_connect(v->next,"clicked",G_CALLBACK(calendar_turn),v);
    GtkWidget *today=gtk_button_new_with_label(T("今天")),*open=gtk_button_new_with_label(T("打开日历"));
    g_signal_connect(today,"clicked",G_CALLBACK(calendar_today),v);
    g_signal_connect(open,"clicked",G_CALLBACK(launch_calendar),p);
    gtk_box_pack_start(GTK_BOX(row),v->title,TRUE,TRUE,0);
    gtk_box_pack_start(GTK_BOX(row),v->prev,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(row),today,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(row),v->next,FALSE,FALSE,0);
    const char *en[]={"Mo","Tu","We","Th","Fr","Sa","Su"},*zh[]={"一","二","三","四","五","六","日"};
    for(int i=0;i<7;i++)gtk_grid_attach(GTK_GRID(grid),gtk_label_new(ui_language==1?en[i]:zh[i]),i,0,1,1);
    for(int i=0;i<42;i++){
        GtkWidget *cell=v->cells[i]=gtk_button_new();
        gtk_widget_set_no_show_all(cell,TRUE);
        gtk_grid_attach(GTK_GRID(grid),cell,i%7,1+i/7,1,1);
        g_signal_connect(cell,"clicked",G_CALLBACK(calendar_select),v);
        g_signal_connect(cell,"key-press-event",G_CALLBACK(calendar_key),v);
    }
    calendar_today(NULL,v);
    gtk_box_pack_start(GTK_BOX(body),row,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(body),grid,TRUE,TRUE,0);
    gtk_box_pack_start(GTK_BOX(body),open,FALSE,FALSE,0);
    status_present(p,p->detail_popup);
}
static void select_route(GtkButton *button,Panel *p){
    const char *cmd=g_object_get_data(G_OBJECT(button),"command");
    if(action(cmd))gtk_widget_hide(p->volume_popup);
    else action("audio-list");
}
static void route_rows(Panel *p,char **fields,int index) {
    GtkWidget *list=g_object_get_data(G_OBJECT(p->volume_popup),"routes");
    GList *rows=gtk_container_get_children(GTK_CONTAINER(list));
    g_list_free_full(rows,(GDestroyNotify)gtk_widget_destroy);
    if(index==-2)gtk_box_pack_start(GTK_BOX(list),notification_label(T("未能切换声音输出，请重新选择设备。")),FALSE,FALSE,0);
    if(!fields)gtk_container_add(GTK_CONTAINER(list),gtk_label_new(T("等待手机提供音频设备")));
    // Generation, selected index, short label, then devices. Index zero is Android's default.
    else for(int i=0;!i || fields[i+2];i++) {
        const char *title=i?fields[i+2]:T("系统默认");
        GtkWidget *button=gtk_button_new(),*row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
        GtkLabel *text=GTK_LABEL(gtk_label_new(title));
        gtk_box_pack_start(GTK_BOX(row),GTK_WIDGET(text),TRUE,TRUE,0);
        gtk_container_add(GTK_CONTAINER(button),row);
        gtk_label_set_ellipsize(text,PANGO_ELLIPSIZE_END);
        gtk_label_set_xalign(text,0);
        gtk_widget_set_tooltip_text(button,title);
        if(i==index){
            gtk_style_context_add_class(gtk_widget_get_style_context(button),"chosen");
            gtk_box_pack_end(GTK_BOX(row),gtk_label_new("✓"),FALSE,FALSE,0);
        }
        g_object_set_data_full(G_OBJECT(button),"command",g_strdup_printf("audio-%u-%d",p->route_generation,i),g_free);
        g_signal_connect(button,"clicked",G_CALLBACK(select_route),p);
        gtk_box_pack_start(GTK_BOX(list),button,FALSE,FALSE,0);
    }
    gtk_widget_show_all(list);
    if(gtk_widget_get_mapped(p->volume_popup))status_fit(p,p->volume_popup);
}
static void toggle_media(GtkButton *button,Panel *p) {
    double level=gtk_adjustment_get_value(p->volume_level);
    if(level>0)p->previous_volume=level;
    gtk_adjustment_set_value(p->volume_level,level>0?0:MAX(1,p->previous_volume));
}
static void media_label(GtkAdjustment *level,GtkButton *button) {
    gtk_button_set_label(button,gtk_adjustment_get_value(level)>0?T("静音"):T("取消静音"));
}
static void show_volume(GtkButton *button,Panel *p) {
    if(!gtk_widget_get_sensitive(p->volume)){
        if(p->quick)gtk_widget_hide(p->quick);
        settings_open(NULL,p);
        gtk_stack_set_visible_child_name(GTK_STACK(p->stack),"audio");
        return;
    }
    GtkWidget *body=status_body(p,&p->volume_popup,p->volume,T("媒体音量"));
    if(!body)return;
    GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6),*title=gtk_label_new(T("媒体音量"));
    gtk_style_context_add_class(gtk_widget_get_style_context(title),"page-title");
    gtk_box_pack_start(GTK_BOX(row),title,FALSE,FALSE,0);
    GtkWidget *mute=gtk_button_new();
    media_label(p->volume_level,GTK_BUTTON(mute));
    g_signal_connect_object(p->volume_level,"value-changed",G_CALLBACK(media_label),mute,0);
    g_signal_connect(mute,"clicked",G_CALLBACK(toggle_media),p);
    g_object_set_data(G_OBJECT(p->volume_popup),"mute",mute);
    gtk_box_pack_end(GTK_BOX(row),mute,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(body),row,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(body),volume_control(p),FALSE,FALSE,0);
    GtkWidget *list=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
    g_object_set_data(G_OBJECT(p->volume_popup),"routes",list);
    gtk_box_pack_start(GTK_BOX(body),gtk_label_new(T("首选音频输出")),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(body),list,FALSE,FALSE,0);
    GtkWidget *note=gtk_label_new(T("实际输出由 Android 和应用决定"));
    gtk_label_set_line_wrap(GTK_LABEL(note),TRUE);
    gtk_box_pack_start(GTK_BOX(body),note,FALSE,FALSE,0);
    update_outputs(p);
    action("audio-list");
    status_present(p,p->volume_popup);
}
