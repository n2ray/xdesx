static GtkWidget *mac_field(GtkGrid *grid,int row,const char *name,const char *value) {
    GtkWidget *label=gtk_label_new(name),*entry=gtk_entry_new();
    gtk_widget_set_halign(label,GTK_ALIGN_START);
    gtk_entry_set_text(GTK_ENTRY(entry),value);
    gtk_entry_set_max_length(GTK_ENTRY(entry),200);
    gtk_grid_attach(grid,label,0,row,1,1);gtk_grid_attach(grid,entry,1,row,1,1);
    return entry;
}
static gboolean confirm_mac_remove(GtkWidget *parent,const char *id,const char *name) {
    GtkWidget *confirm=gtk_message_dialog_new(GTK_WINDOW(parent),GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_QUESTION,GTK_BUTTONS_NONE,"%s",T("移除此 Mac 及已保存的凭据？"));
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(confirm),"%s",name);
    gtk_widget_set_name(confirm,"xdesx-settings");
    gtk_dialog_add_buttons(GTK_DIALOG(confirm),T("取消"),GTK_RESPONSE_CANCEL,T("移除"),GTK_RESPONSE_OK,NULL);
    g_object_ref_sink(confirm);
    int answer=run_dialog(GTK_DIALOG(confirm));gtk_widget_destroy(confirm);g_object_unref(confirm);
    if(answer!=GTK_RESPONSE_OK)return FALSE;
    g_autofree char *op=g_strconcat("mac-remove-",id,NULL);
    return action(op);
}
static void remove_mac(GtkButton *button,Panel *p) {
    g_auto(GStrv) v=g_strsplit(g_object_get_data(G_OBJECT(button),"device"),"\t",-1);
    confirm_mac_remove(p->mac_manager,v[0],*v[1]?v[1]:v[2]);
}
/* Validate on Save, never while typing. Allow existing profiles and different accounts on one host. */
static const char *mac_conflict(const char *id,const char *name,const char *host,const char *user){
    g_autofree char *data=NULL;
    if(!g_file_get_contents("run/mac-hosts",&data,NULL,NULL))return NULL;
    g_auto(GStrv) rows=g_strsplit(data,"\n",-1);
    for(int i=0;rows[i];i++){
        g_auto(GStrv) fields=g_strsplit(rows[i],"\t",-1);
        if(g_strv_length(fields)!=7 || !strcmp(fields[0],id))continue;
        if(!g_ascii_strcasecmp(fields[2],host) && !strcmp(fields[3],user))
            return T("此地址和账户已在列表中");
        if(*name && !strcmp(fields[1],name))return T("此名称已被其他设备使用");
    }
    return NULL;
}
static void edit_mac(GtkButton *button,Panel *p) {
    const char *row=g_object_get_data(G_OBJECT(button),"device");
    gchar **v=g_strsplit(row?row:"new\t\t\t\t0\t0\t0","\t",-1);
    GtkWidget *d=gtk_dialog_new_with_buttons(row?T("设备设置"):T("添加 Mac"),GTK_WINDOW(p->mac_manager),GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
        T("取消"),GTK_RESPONSE_CANCEL,T("保存"),GTK_RESPONSE_OK,NULL);
    gtk_widget_set_name(d,"xdesx-settings");
    if(row) gtk_dialog_add_button(GTK_DIALOG(d),T("移除设备"),GTK_RESPONSE_REJECT);
    GtkGrid *grid=GTK_GRID(gtk_grid_new());
    gtk_grid_set_row_spacing(grid,10);gtk_grid_set_column_spacing(grid,12);
    gtk_container_set_border_width(GTK_CONTAINER(grid),18);
    gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(d))),GTK_WIDGET(grid));
    GtkWidget *name=mac_field(grid,0,T("设备名称"),v[1]),*host=mac_field(grid,1,T("Mac 地址"),v[2]),*account=mac_field(grid,2,T("账户"),v[3]);
    // No size here: a Mac always follows the screen's UI size and render % (ScreenShareSizing.window).
    GtkWidget *fixed=gtk_check_button_new_with_label(T("固定 1080p"));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(fixed),atoi(v[5]));
    gtk_widget_set_tooltip_text(fixed,T("下次连接使用 1920×1080 原生桌面，窗口保持 16∶9。"));
    gtk_grid_attach(grid,fixed,1,3,1,1);
    GtkWidget *forget=NULL;
    if(row){
        forget=gtk_check_button_new_with_label(T("清除此设备的已保存凭据"));
        gtk_grid_attach(grid,forget,1,4,1,1);
    }
    GtkWidget *warning=gtk_label_new(NULL);
    gtk_label_set_line_wrap(GTK_LABEL(warning),TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(warning),36);
    gtk_widget_set_no_show_all(warning,TRUE);
    gtk_grid_attach(grid,warning,0,5,2,1);
    gtk_widget_show_all(d);
    for(;;){
        int response=run_dialog(GTK_DIALOG(d));
        if(response==GTK_RESPONSE_REJECT){
            if(!confirm_mac_remove(d,v[0],*v[1]?v[1]:v[2]))continue;
        }
        if(response==GTK_RESPONSE_OK){
            g_autofree char *address=g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(host))));
            g_autofree char *user=g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(account))));
            g_autofree char *label=g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(name))));
            const char *problem=NULL;
            GtkWidget *focus=host;
            if(!*address || strpbrk(address," \t\r\n"))problem=T("请填写不含空格的设备地址");
            else if(!*user || strpbrk(user,"\t\r\n")){problem=T("请填写账户");focus=account;}
            else if(strpbrk(label,"\t\r\n")){problem=T("请检查设备名称");focus=name;}
            else if(strcmp(v[1],label) || strcmp(v[2],address) || strcmp(v[3],user))
                problem=mac_conflict(v[0],label,address,user);
            if(problem){
                gtk_label_set_text(GTK_LABEL(warning),problem);
                gtk_widget_show(warning);
                gtk_widget_grab_focus(focus);
                continue;
            }
            // The fifth field, once the Mac's size, stays in the record as 0 and is not read.
            gchar *record=g_strdup_printf("%s\t%s\t%s\t%s\t0\t%d\t%d%s",v[0],label,address,user,
                gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(fixed)),atoi(v[6])!=0,
                forget && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(forget))?"\t1":"");
            gchar *encoded=g_base64_encode((guchar*)record,strlen(record)),*op=g_strconcat("mac-save-",encoded,NULL);
            gboolean sent=action(op);g_free(op);g_free(encoded);g_free(record);
            if(!sent){gtk_label_set_text(GTK_LABEL(warning),T("未能保存，请重试"));gtk_widget_show(warning);continue;}
        }
        break;
    }
    gtk_widget_destroy(d);g_strfreev(v);
}
static GtkWidget *mac_label(const char *text,const char *style) {
    GtkWidget *label=gtk_label_new(text);
    gtk_label_set_justify(GTK_LABEL(label),GTK_JUSTIFY_CENTER);
    gtk_label_set_line_wrap(GTK_LABEL(label),TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(label),64);
    if(style)gtk_style_context_add_class(gtk_widget_get_style_context(label),style);
    return label;
}
static void connect_card(GtkFlowBox *box,GtkFlowBoxChild *child,Panel *p) {
    const char *session=g_object_get_data(G_OBJECT(child),"session");
    if(session) {
        /* A double click on Connect can also activate the surrounding card. */
        guint now=(guint)(g_get_monotonic_time()/1000);
        gpointer last=g_object_get_data(G_OBJECT(child),"mac-connect-ms");
        if(last && now-GPOINTER_TO_UINT(last)<350)return;
        g_object_set_data(G_OBJECT(child),"mac-connect-ms",GUINT_TO_POINTER(now));
        launch_window(session,GPOINTER_TO_INT(g_object_get_data(G_OBJECT(child),"fixed-1080")),p->mac_open_full);
        if(p->mac_open_full) gtk_widget_destroy(p->mac_manager);
    }
}
static void connect_mac_clicked(GtkButton *button,Panel *p) {
    GtkWidget *child=gtk_widget_get_ancestor(GTK_WIDGET(button),GTK_TYPE_FLOW_BOX_CHILD);
    if(child)connect_card(NULL,GTK_FLOW_BOX_CHILD(child),p);
}
static void fullscreen_card(GtkButton *button,GtkWidget *child) {
    launch_window(g_object_get_data(G_OBJECT(child),"session"),
                  GPOINTER_TO_INT(g_object_get_data(G_OBJECT(child),"fixed-1080")),TRUE);
    GtkWidget *menu=gtk_widget_get_ancestor(GTK_WIDGET(button),GTK_TYPE_POPOVER);
    if(menu)gtk_widget_destroy(menu);
}
static gboolean mac_card_menu(GtkWidget *child,GdkEventButton *e,Panel *p) {
    if(e->button!=3)return FALSE;
    GtkWidget *menu=gtk_popover_new(child), *button=gtk_button_new_with_label(T("直接在外屏全屏打开"));
    GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,2);
    gtk_container_add(GTK_CONTAINER(box),button);
    startup_menu(box,p,g_object_get_data(G_OBJECT(child),"session"));
    gtk_container_add(GTK_CONTAINER(menu),box);
    g_signal_connect(button,"clicked",G_CALLBACK(fullscreen_card),child);
    g_signal_connect(menu,"closed",G_CALLBACK(gtk_widget_destroy),NULL);
    gtk_widget_show_all(menu);
    return TRUE;
}
/* Keep the device rows readable on wide monitors. */
typedef struct {GtkBox parent;Panel *panel;} MacPage;
typedef GtkBoxClass MacPageClass;
G_DEFINE_TYPE(MacPage,mac_page,GTK_TYPE_BOX)
static void mac_page_adjust(GtkWidget *widget,GtkOrientation axis,int *minimum,int *natural,int *pos,int *size) {
    GTK_WIDGET_CLASS(mac_page_parent_class)->adjust_size_allocation(widget,axis,minimum,natural,pos,size);
    if(axis==GTK_ORIENTATION_HORIZONTAL){
        MacPage *page=(MacPage*)widget;
        int limit=760*page->panel->scale/100;
        if(*size>limit){*pos+=(*size-limit)/2;*size=limit;}
    }
}
static void mac_page_class_init(MacPageClass *klass){GTK_WIDGET_CLASS(klass)->adjust_size_allocation=mac_page_adjust;}
static void mac_page_init(MacPage *page){gtk_orientable_set_orientation(GTK_ORIENTABLE(page),GTK_ORIENTATION_VERTICAL);}
static void guide_line(GtkWidget *guide,const char *marker,const char *text){
    GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,12);
    GtkWidget *mark=gtk_label_new(marker);
    gtk_style_context_add_class(gtk_widget_get_style_context(mark),"guide-marker");
    gtk_widget_set_valign(mark,GTK_ALIGN_START);
    GtkWidget *body=gtk_label_new(T(text));
    gtk_label_set_line_wrap(GTK_LABEL(body),TRUE);
    gtk_label_set_xalign(GTK_LABEL(body),0);
    gtk_box_pack_start(GTK_BOX(row),mark,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(row),body,TRUE,TRUE,0);
    gtk_container_add(GTK_CONTAINER(guide),row);
}
static void guide_heading(GtkWidget *guide,const char *text){
    GtkWidget *heading=gtk_label_new(T(text));
    gtk_label_set_xalign(GTK_LABEL(heading),0);
    gtk_style_context_add_class(gtk_widget_get_style_context(heading),"guide-heading");
    gtk_container_add(GTK_CONTAINER(guide),heading);
}
static gboolean mac_symbol(GtkWidget *w,cairo_t *cr,gpointer value){
    int kind=GPOINTER_TO_INT(value);
    double k=MIN(gtk_widget_get_allocated_width(w),gtk_widget_get_allocated_height(w))/20.;
    cairo_translate(cr,(gtk_widget_get_allocated_width(w)-20*k)/2,(gtk_widget_get_allocated_height(w)-20*k)/2);
    cairo_scale(cr,k,k);
    GdkRGBA ink;
    gtk_style_context_get_color(gtk_widget_get_style_context(w),gtk_widget_get_state_flags(w),&ink);
    gdk_cairo_set_source_rgba(cr,&ink);
    cairo_set_line_width(cr,1.6);cairo_set_line_cap(cr,CAIRO_LINE_CAP_ROUND);
    if(kind==0){
        for(int i=0;i<4;i++){
            cairo_move_to(cr,3,7);cairo_line_to(cr,3,3);cairo_line_to(cr,7,3);
            cairo_translate(cr,20,0);cairo_rotate(cr,G_PI_2);
        }
    }else if(kind==1){
        cairo_arc(cr,10,10,5.8,0,2*G_PI);cairo_new_sub_path(cr);cairo_arc(cr,10,10,2,0,2*G_PI);
        cairo_translate(cr,10,10);
        for(int i=0;i<8;i++){cairo_move_to(cr,6,0);cairo_line_to(cr,8,0);cairo_rotate(cr,G_PI_4);}
    }else{
        cairo_rectangle(cr,5,6,10,11);cairo_move_to(cr,3,4);cairo_line_to(cr,17,4);
        cairo_move_to(cr,8,2);cairo_line_to(cr,12,2);
        for(int x=8;x<=12;x+=4){cairo_move_to(cr,x,9);cairo_line_to(cr,x,14);}
    }
    cairo_stroke(cr);return FALSE;
}
static GtkWidget *mac_action(Panel *p,const char *title,int kind){
    GtkWidget *b=gtk_button_new(),*icon=gtk_drawing_area_new();
    gtk_widget_set_size_request(icon,18*p->scale/100,18*p->scale/100);
    g_signal_connect(icon,"draw",G_CALLBACK(mac_symbol),GINT_TO_POINTER(kind));
    gtk_container_add(GTK_CONTAINER(b),icon);
    gtk_widget_set_tooltip_text(b,title);
    atk_object_set_name(gtk_widget_get_accessible(b),title);
    gtk_style_context_add_class(gtk_widget_get_style_context(b),"device-action");
    return b;
}
static void refresh_mac_settings(Panel *p) {
    GtkWidget *page=p->mac_page;
    GList *old=gtk_container_get_children(GTK_CONTAINER(page));
    for(GList *it=old;it;it=it->next)gtk_widget_destroy(it->data);
    g_list_free(old);
    GtkWidget *title=mac_label(p->mac_open_full?T("选择要全屏连接的 Mac"):T("我的 Mac"),"page-title");
    gtk_label_set_xalign(GTK_LABEL(title),0);
    GtkWidget *head=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8),*count=gtk_label_new(NULL);
    gtk_box_pack_start(GTK_BOX(head),title,TRUE,TRUE,0);
    gtk_box_pack_end(GTK_BOX(head),count,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(page),head,FALSE,FALSE,2);
    int saved=0;
    GtkWidget *grid=gtk_flow_box_new();
    gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(grid),1);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(grid),1);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(grid),0);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(grid),12);
    gtk_flow_box_set_activate_on_single_click(GTK_FLOW_BOX(grid),FALSE);
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(grid),GTK_SELECTION_SINGLE);
    g_signal_connect(grid,"child-activated",G_CALLBACK(connect_card),p);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(grid),FALSE);
    gtk_widget_set_halign(grid,GTK_ALIGN_FILL);
    gtk_box_pack_start(GTK_BOX(page),grid,FALSE,FALSE,0);
    gchar *data=NULL;
    g_file_get_contents("run/mac-hosts",&data,NULL,NULL);
    gchar **rows=g_strsplit(data?data:"","\n",-1);
    for(int i=0;rows[i];i++){
        gchar **v=g_strsplit(rows[i],"\t",-1);
        if(g_strv_length(v)==7){
            saved++;
            GtkWidget *child=gtk_flow_box_child_new(),*card=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
            gtk_style_context_add_class(gtk_widget_get_style_context(card),"content-card");
            gtk_style_context_add_class(gtk_widget_get_style_context(card),"device-row");
            gtk_widget_set_hexpand(card,TRUE);
            GtkWidget *icon=control_art(p,"mac");
            gtk_box_pack_start(GTK_BOX(card),icon,FALSE,FALSE,0);
            GtkWidget *labels=gtk_box_new(GTK_ORIENTATION_VERTICAL,3);
            gtk_box_pack_start(GTK_BOX(card),labels,TRUE,TRUE,0);
            g_autofree gchar *detail=g_strdup_printf("%s @ %s",v[3],v[2]);
            const char *info[]={*v[1]?v[1]:v[2],detail};
            for(int n=0;n<2;n++){
                GtkWidget *line=gtk_label_new(info[n]);
                gtk_label_set_ellipsize(GTK_LABEL(line),PANGO_ELLIPSIZE_MIDDLE);
                gtk_label_set_xalign(GTK_LABEL(line),0);
                gtk_label_set_width_chars(GTK_LABEL(line),6);
                gtk_widget_set_tooltip_text(line,info[n]);
                gtk_style_context_add_class(gtk_widget_get_style_context(line),n?"device-host":"card-title");
                gtk_container_add(GTK_CONTAINER(labels),line);
            }
            GtkWidget *actions=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,2);
            gtk_widget_set_valign(actions,GTK_ALIGN_CENTER);
            GtkWidget *connect=gtk_button_new_with_label(T("连接")),*edit=mac_action(p,T("设备设置"),1);
            GtkWidget *full=mac_action(p,T("直接在外屏全屏打开"),0),*remove=mac_action(p,T("移除设备"),2);
            gtk_style_context_add_class(gtk_widget_get_style_context(connect),"device-action");
            g_signal_connect(connect,"clicked",G_CALLBACK(connect_mac_clicked),p);
            g_object_set_data_full(G_OBJECT(edit),"device",g_strdup(rows[i]),g_free);
            g_object_set_data_full(G_OBJECT(remove),"device",g_strdup(rows[i]),g_free);
            g_signal_connect(edit,"clicked",G_CALLBACK(edit_mac),p);
            g_signal_connect(full,"clicked",G_CALLBACK(fullscreen_card),child);
            g_signal_connect(remove,"clicked",G_CALLBACK(remove_mac),p);
            gtk_container_add(GTK_CONTAINER(actions),connect);
            gtk_container_add(GTK_CONTAINER(actions),full);
            gtk_container_add(GTK_CONTAINER(actions),edit);
            gtk_container_add(GTK_CONTAINER(actions),remove);
            gtk_container_add(GTK_CONTAINER(card),actions);
            g_object_set_data(G_OBJECT(child),"fixed-1080",GINT_TO_POINTER(atoi(v[5])));
            g_object_set_data_full(G_OBJECT(child),"session",g_strconcat("mac-",v[0],NULL),g_free);
            g_signal_connect(child,"button-press-event",G_CALLBACK(mac_card_menu),p);
            gtk_widget_set_tooltip_text(child,T("双击连接，或选中后按 Enter。"));
            gtk_container_add(GTK_CONTAINER(child),card);
            gtk_container_add(GTK_CONTAINER(grid),child);
        }
        g_strfreev(v);
    }
    g_strfreev(rows);g_free(data);
    g_autofree char *summary=g_strdup_printf(T("已保存 %d 台设备"),saved);
    gtk_label_set_text(GTK_LABEL(count),summary);
    g_autofree char *caption=g_strconcat("+  ",T("添加 Mac"),NULL);
    GtkWidget *add=gtk_button_new_with_label(caption);
    gtk_label_set_xalign(GTK_LABEL(gtk_bin_get_child(GTK_BIN(add))),0);
    g_signal_connect(add,"clicked",G_CALLBACK(edit_mac),p);
    gtk_container_add(GTK_CONTAINER(grid),add);
    GtkWidget *guide=settings_card(page);
    guide_heading(guide,"在 Mac 上开启屏幕共享");
    guide_line(guide,"1","在 Mac 上打开「系统设置 → 通用 → 共享」。");
    guide_line(guide,"2","开启「屏幕共享」，点详情按钮，允许你的 Mac 账户访问。");
    guide_line(guide,"3","点「添加 Mac」，填写地址和账户。保存后点「连接」。");
    GtkWidget *requirements=settings_card(page);
    guide_heading(requirements,"仅支持高性能屏幕共享");
    guide_line(requirements,"•","Apple 芯片，macOS Sonoma 14 或更新版本。");
    guide_line(requirements,"•","建议使用低延迟有线网络。每台 Mac 同时支持一个高性能会话。");
    gtk_widget_show_all(page);
}
static void mac_manager_closed(GtkWidget *w,Panel *p){p->mac_manager=NULL;p->mac_page=NULL;}
static void mac_manager_open(Panel *p,gboolean fullscreen){
    gboolean changed=p->mac_open_full!=fullscreen;
    p->mac_open_full=fullscreen;
    if(!p->mac_manager){
        p->mac_manager=gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(p->mac_manager),T("Mac 屏幕共享"));
        gtk_window_set_wmclass(GTK_WINDOW(p->mac_manager),"xdesx-sharing","XdesxSharing");
        if(g_file_test("cache/imac-v1.png",G_FILE_TEST_IS_REGULAR))
            gtk_window_set_icon_from_file(GTK_WINDOW(p->mac_manager),"cache/imac-v1.png",NULL);
        gtk_widget_set_name(p->mac_manager,"xdesx-settings");
        gtk_window_set_default_size(GTK_WINDOW(p->mac_manager),MIN(wnck_screen_get_width(p->screen)-24,760*p->scale/100),MIN(wnck_screen_get_height(p->screen)-64,540*p->scale/100));
        GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
        gtk_container_add(GTK_CONTAINER(p->mac_manager),scroll);
        p->mac_page=g_object_new(mac_page_get_type(),"spacing",14,NULL);
        ((MacPage*)p->mac_page)->panel=p;
        gtk_widget_set_halign(p->mac_page,GTK_ALIGN_FILL);
        gtk_widget_set_valign(p->mac_page,GTK_ALIGN_START);
        gtk_container_set_border_width(GTK_CONTAINER(p->mac_page),20);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
        gtk_container_add(GTK_CONTAINER(scroll),p->mac_page);
        g_signal_connect(p->mac_manager,"destroy",G_CALLBACK(mac_manager_closed),p);
        refresh_mac_settings(p);
        gtk_widget_show_all(p->mac_manager);
    }
    else if(changed) refresh_mac_settings(p);
    gtk_window_present(GTK_WINDOW(p->mac_manager));
}
