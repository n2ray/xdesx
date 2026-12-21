/* Per-desktop preferences. No polling and no changes to Android DND or permissions. */
enum { DESK_DND=1, DESK_BATTERY=2, DESK_NOTICES=4, DESK_CLOCK=8, DESK_COMPACT=16, DESK_LOCK=32, DESK_MUSIC=64 };
static void settings_open(GtkWidget *,Panel *);
static void notification_refresh(Panel *);
static void clock_layout(Panel *);
static void clock_home(GtkButton *,Panel *);

static void load_desktop_options(Panel *p) {
    g_autofree char *data=NULL;
    p->flags=DESK_BATTERY|DESK_NOTICES|DESK_CLOCK;
    p->clock_x=.91;p->clock_y=.08;
    unsigned flags,x,y;
    if(g_file_get_contents("desktop-options",&data,NULL,NULL) &&
       sscanf(data,"1 %u %u %u",&flags,&x,&y)==3 && x<=10000 && y<=10000) {
        p->flags=flags;p->clock_x=x/10000.;p->clock_y=y/10000.;
    }
}
static void save_desktop_options(Panel *p) {
    char text[64];
    g_snprintf(text,sizeof text,"1 %u %u %u\n",p->flags,(unsigned)round(10000*p->clock_x),(unsigned)round(10000*p->clock_y));
    if(!g_file_set_contents("desktop-options",text,-1,NULL))g_printerr("Cannot save desktop options\n");
}
static void forget_switch(GtkWidget *w,Panel *p) {
    p->switches=g_slist_remove(p->switches,w);
}
static void desktop_switch(GtkSwitch *w,GParamSpec *prop,Panel *p) {
    guint flag=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(w),"flag"));
    gboolean on=gtk_switch_get_active(w);
    if(!!(p->flags&flag)==on)return;
    if(on)p->flags|=flag;else p->flags&=~flag;
    for(GSList *i=p->switches;i;i=i->next)
        if(GPOINTER_TO_UINT(g_object_get_data(i->data,"flag"))==flag)
            gtk_switch_set_active(GTK_SWITCH(i->data),on);
    if(flag==DESK_BATTERY)gtk_widget_set_visible(p->percent,on && p->battery>=0);
    if(flag==DESK_DND || flag==DESK_NOTICES)gtk_widget_queue_draw(p->bell_art);
    if(flag==DESK_NOTICES)notification_refresh(p);
    if(flag==DESK_MUSIC)action(on?"music-on":"music-off");
    if(flag&(DESK_CLOCK|DESK_COMPACT|DESK_LOCK|DESK_MUSIC))clock_layout(p);
    save_desktop_options(p);
}
static GtkWidget *ui_toggle(Panel *p,const char *label,guint flag) {
    GtkWidget *box=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,10);
    GtkWidget *title=gtk_label_new(label),*w=gtk_switch_new();
    gtk_label_set_line_wrap(GTK_LABEL(title),TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(title),PANGO_WRAP_WORD_CHAR);
    gtk_label_set_xalign(GTK_LABEL(title),0);
    gtk_widget_set_valign(w,GTK_ALIGN_CENTER);
    atk_object_set_name(gtk_widget_get_accessible(w),label);
    gtk_switch_set_active(GTK_SWITCH(w),!!(p->flags&flag));
    g_object_set_data(G_OBJECT(w),"flag",GUINT_TO_POINTER(flag));
    p->switches=g_slist_prepend(p->switches,w);
    g_signal_connect(w,"destroy",G_CALLBACK(forget_switch),p);
    g_signal_connect(w,"notify::active",G_CALLBACK(desktop_switch),p);
    gtk_box_pack_start(GTK_BOX(box),title,TRUE,TRUE,0);
    gtk_box_pack_end(GTK_BOX(box),w,FALSE,FALSE,0);
    return box;
}
static void open_section(GtkButton *b,Panel *p) {
    const char *id=g_object_get_data(G_OBJECT(b),"section");
    GtkWidget *popup=gtk_widget_get_toplevel(GTK_WIDGET(b));
    if(popup==p->launcher || popup==p->quick || popup==p->notification_popup)gtk_widget_hide(popup);
    settings_open(NULL,p);
    gtk_stack_set_visible_child_name(GTK_STACK(p->stack),id);
}
static GtkWidget *section_button(Panel *p,const char *title,const char *id) {
    GtkWidget *b=gtk_button_new_with_label(title);
    g_object_set_data(G_OBJECT(b),"section",(gpointer)id);
    g_signal_connect(b,"clicked",G_CALLBACK(open_section),p);
    return b;
}
static GtkWidget *panel_heading(Panel *p,const char *title,const char *id) {
    GtkWidget *box=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
    GtkWidget *heading=gtk_label_new(title),*settings=section_button(p,T("设置"),id);
    int size=18*p->scale/100;
    g_autoptr(GdkPixbuf) gear=gdk_pixbuf_new_from_file_at_scale(settings_icon_path(p),size,size,TRUE,NULL);
    if(gear){
        gtk_button_set_label(GTK_BUTTON(settings),NULL);
        gtk_button_set_image(GTK_BUTTON(settings),gtk_image_new_from_pixbuf(gear));
        gtk_button_set_always_show_image(GTK_BUTTON(settings),TRUE);
        gtk_widget_set_tooltip_text(settings,T("设置"));
        atk_object_set_name(gtk_widget_get_accessible(settings),T("设置"));
    }
    gtk_style_context_add_class(gtk_widget_get_style_context(heading),"page-title");
    gtk_box_pack_start(GTK_BOX(box),heading,FALSE,FALSE,0);
    gtk_box_pack_end(GTK_BOX(box),settings,FALSE,FALSE,0);
    return box;
}
static GtkWidget *volume_control(Panel *p) {
    GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
    GtkWidget *slider=gtk_scale_new(GTK_ORIENTATION_HORIZONTAL,p->volume_level);
    GtkWidget *fixed=gtk_label_new(T("音量由输出设备控制"));
    gtk_scale_set_draw_value(GTK_SCALE(slider),FALSE);
    gtk_scale_set_digits(GTK_SCALE(slider),0);
    gtk_label_set_line_wrap(GTK_LABEL(fixed),TRUE);
    gtk_label_set_xalign(GTK_LABEL(fixed),0);
    atk_object_set_name(gtk_widget_get_accessible(slider),T("媒体音量"));
    gtk_widget_set_no_show_all(slider,TRUE);
    gtk_widget_set_no_show_all(fixed,TRUE);
    g_object_bind_property(p->volume,"sensitive",slider,"visible",G_BINDING_SYNC_CREATE);
    g_object_bind_property(p->volume,"sensitive",fixed,"visible",G_BINDING_SYNC_CREATE|G_BINDING_INVERT_BOOLEAN);
    gtk_box_pack_start(GTK_BOX(box),slider,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(box),fixed,FALSE,FALSE,0);
    return box;
}
static void audio_select(GtkComboBox *combo,Panel *p) {
    int index=gtk_combo_box_get_active(combo);
    if(index<0 || !p->routes)return;
    char command[40];
    g_snprintf(command,sizeof command,"audio-%u-%d",p->route_generation,index);
    if(!action(command))gtk_combo_box_set_active(combo,-1);
}
static void update_outputs(Panel *p) {
    if(!p->quick && !p->settings)return;
    g_auto(GStrv) fields=p->routes?g_strsplit(p->routes,"\t",-1):NULL;
    gboolean known=fields && g_strv_length(fields)>=3;
    int index=known?atoi(fields[1]):-1;
    p->route_generation=known?(guint)g_ascii_strtoull(fields[0],NULL,10):0;
    if(p->quick){
        GtkWidget *out=g_object_get_data(G_OBJECT(p->quick),"audio");
        gtk_button_set_label(GTK_BUTTON(out),known?fields[2]:T("声音输出"));
        GtkLabel *label=GTK_LABEL(gtk_bin_get_child(GTK_BIN(out)));
        gtk_label_set_max_width_chars(label,14);
        gtk_label_set_ellipsize(label,PANGO_ELLIPSIZE_END);
    }
    if(!p->settings)return;
    GtkComboBoxText *combo=g_object_get_data(G_OBJECT(p->stack),"outputs");
    if(!combo)return;
    g_signal_handlers_block_by_func(combo,audio_select,p);
    gtk_combo_box_text_remove_all(combo);
    gtk_combo_box_text_append_text(combo,T("系统默认"));
    if(known)for(int i=3;fields[i];i++)gtk_combo_box_text_append_text(combo,fields[i]);
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo),MAX(0,index));
    gtk_widget_set_sensitive(GTK_WIDGET(combo),known);
    GtkLabel *status=g_object_get_data(G_OBJECT(p->stack),"output-info");
    gtk_label_set_text(status,!known?T("等待手机提供音频设备"):index<0?T("首选设备未连接，暂用系统默认输出"):T("实际输出由 Android 和应用决定"));
    g_signal_handlers_unblock_by_func(combo,audio_select,p);
}
static void audio_page_selected(GtkStack *stack,GParamSpec *prop,Panel *p) {
    if(!g_strcmp0(gtk_stack_get_visible_child_name(stack),"audio")) {
        update_outputs(p);
        action("audio-list");
    }
}
static gboolean draw_controls(GtkWidget *w,cairo_t *cr,Panel *p) {
    status_canvas(w,cr,p);
    for(int i=0;i<3;i++){
        double x=i==1?13:7,y=4+6*i;
        cairo_move_to(cr,2,y);cairo_line_to(cr,x-1.6,y);
        cairo_move_to(cr,x+1.6,y);cairo_line_to(cr,18,y);
        cairo_move_to(cr,x,y-1.6);cairo_line_to(cr,x,y+1.6);
    }
    cairo_stroke(cr);
    return FALSE;
}
static void tile_color(GtkSwitch *w,GParamSpec *prop,GtkWidget *box) {
    GtkStyleContext *style=gtk_widget_get_style_context(box);
    if(gtk_switch_get_active(w))gtk_style_context_add_class(style,"chosen");
    else gtk_style_context_remove_class(style,"chosen");
}
static GtkWidget *quick_tile(Panel *p,const char *label,guint flag) {
    GtkWidget *box=ui_toggle(p,label,flag);
    gtk_orientable_set_orientation(GTK_ORIENTABLE(box),GTK_ORIENTATION_VERTICAL);
    gtk_style_context_add_class(gtk_widget_get_style_context(box),"content-card");
    GList *items=gtk_container_get_children(GTK_CONTAINER(box));
    GtkWidget *toggle=g_list_last(items)->data;
    gtk_widget_set_halign(toggle,GTK_ALIGN_START);
    g_signal_connect(toggle,"notify::active",G_CALLBACK(tile_color),box);
    tile_color(GTK_SWITCH(toggle),NULL,box);
    g_list_free(items);
    return box;
}
static void quick_closed(GtkWidget *w,Panel *p){if(p->quick==w)p->quick=NULL;}
static void size_controls(Panel *p) {
    GtkWidget *scroll=gtk_bin_get_child(GTK_BIN(p->quick));
    GtkWidget *content=gtk_bin_get_child(GTK_BIN(scroll));
    GdkRectangle area=dock_geometry();
    int width=MIN(area.width,380*p->scale/100),height=0;
    gtk_widget_get_preferred_height_for_width(content,MAX(1,width-4),NULL,&height);
    int limit=MAX(1,area.height-PANEL_TOP*p->scale/100-12);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll),limit);
    gtk_widget_set_size_request(scroll,width,MIN(height,limit));
}
static void show_controls(GtkWidget *button,Panel *p) {
    if(p->quick){gtk_widget_hide(p->quick);return;}
    if(p->notification_popup)gtk_widget_hide(p->notification_popup);
    if(p->volume_popup)gtk_widget_hide(p->volume_popup);
    if(p->launcher)gtk_widget_hide(p->launcher);
    GtkWidget *w=p->quick=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(w),T("控制中心"));
    gtk_widget_set_name(w,"xdesx-controls");
    g_signal_connect(w,"destroy",G_CALLBACK(quick_closed),p);
    GtkWidget *body=gtk_box_new(GTK_ORIENTATION_VERTICAL,12*p->scale/100);
    gtk_container_set_border_width(GTK_CONTAINER(body),16*p->scale/100);
    GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll),TRUE);
    gtk_container_add(GTK_CONTAINER(w),scroll);
    gtk_container_add(GTK_CONTAINER(scroll),body);
    gtk_box_pack_start(GTK_BOX(body),panel_heading(p,T("控制中心"),"display"),FALSE,FALSE,0);
    GtkWidget *tiles=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8*p->scale/100);
    gtk_box_set_homogeneous(GTK_BOX(tiles),TRUE);
    gtk_box_pack_start(GTK_BOX(tiles),quick_tile(p,T("桌面免打扰"),DESK_DND),TRUE,TRUE,0);
    gtk_box_pack_start(GTK_BOX(tiles),quick_tile(p,T("电量百分比"),DESK_BATTERY),TRUE,TRUE,0);
    gtk_box_pack_start(GTK_BOX(body),tiles,FALSE,FALSE,0);
    GtkWidget *card=gtk_box_new(GTK_ORIENTATION_VERTICAL,6);
    gtk_style_context_add_class(gtk_widget_get_style_context(card),"content-card");
    gtk_box_pack_start(GTK_BOX(body),card,FALSE,FALSE,0);
    GtkWidget *line=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
    GtkWidget *label=gtk_label_new(T("媒体音量"));
    gtk_box_pack_start(GTK_BOX(line),label,FALSE,FALSE,0);
    GtkWidget *audio=section_button(p,T("声音输出"),"audio");
    g_object_set_data(G_OBJECT(w),"audio",audio);
    gtk_box_pack_end(GTK_BOX(line),audio,FALSE,FALSE,0);
    gtk_label_set_line_wrap(GTK_LABEL(label),TRUE);
    gtk_box_pack_start(GTK_BOX(card),line,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(card),volume_control(p),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(body),section_button(p,T("触摸板设置"),"input"),FALSE,FALSE,0);
    update_outputs(p);
    action("audio-list");
    gtk_widget_show_all(scroll);
    size_controls(p);
    panel_popup(GTK_WINDOW(w),button);
    g_signal_connect_after(w,"hide",G_CALLBACK(gtk_widget_destroy),NULL);
}
