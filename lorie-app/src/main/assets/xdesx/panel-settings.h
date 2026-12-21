#include "panel-combo.h"
#include "panel-wm.h"

/* Draw the category marks with Cairo so the bundled desktop needs no icon theme. */
static gboolean category_mark(GtkWidget *widget,cairo_t *cr,gpointer data) {
    const char *id=data;
    double size=MIN(gtk_widget_get_allocated_width(widget),gtk_widget_get_allocated_height(widget));
    cairo_translate(cr,(gtk_widget_get_allocated_width(widget)-size)/2,(gtk_widget_get_allocated_height(widget)-size)/2);
    cairo_scale(cr,size/32,size/32);
    GdkRGBA color;
    gtk_style_context_get_color(gtk_widget_get_style_context(widget),GTK_STATE_FLAG_NORMAL,&color);
    gdk_cairo_set_source_rgba(cr,&color);
    cairo_set_line_width(cr,2.4);cairo_set_line_join(cr,CAIRO_LINE_JOIN_ROUND);cairo_set_line_cap(cr,CAIRO_LINE_CAP_ROUND);
    if(!strcmp(id,"display") || !strcmp(id,"mac")){
        cairo_rectangle(cr,4,5,24,17);cairo_move_to(cr,16,22);cairo_line_to(cr,16,27);
        cairo_move_to(cr,10,27);cairo_line_to(cr,22,27);
        if(!strcmp(id,"mac")){cairo_move_to(cr,11,16);cairo_line_to(cr,19,10);cairo_line_to(cr,19,15);}
    }else if(!strcmp(id,"appearance")){
        cairo_arc(cr,16,16,11,0,2*G_PI);cairo_stroke(cr);
        cairo_arc(cr,16,16,11,-G_PI/2,G_PI/2);cairo_fill(cr);
    }else if(!strcmp(id,"wallpaper")){
        cairo_rectangle(cr,4,6,24,20);cairo_move_to(cr,5,24);cairo_line_to(cr,13,15);cairo_line_to(cr,18,20);cairo_line_to(cr,22,16);cairo_line_to(cr,27,22);
        cairo_new_sub_path(cr);cairo_arc(cr,21,11,2,0,2*G_PI);
    }else if(!strcmp(id,"windows")){
        cairo_rectangle(cr,5,5,17,15);cairo_stroke(cr);cairo_rectangle(cr,11,12,16,14);
    }else if(!strcmp(id,"input")){
        cairo_arc(cr,16,12,8,G_PI,2*G_PI);cairo_arc(cr,16,20,8,0,G_PI);cairo_close_path(cr);
        cairo_move_to(cr,16,8);cairo_line_to(cr,16,13);
    }else if(!strcmp(id,"audio")){
        cairo_move_to(cr,4,12);cairo_line_to(cr,9,12);cairo_line_to(cr,16,6);
        cairo_line_to(cr,16,26);cairo_line_to(cr,9,20);cairo_line_to(cr,4,20);cairo_close_path(cr);
        cairo_new_sub_path(cr);cairo_arc(cr,16,16,7,-.8,.8);
        cairo_new_sub_path(cr);cairo_arc(cr,16,16,12,-.8,.8);
    }else if(!strcmp(id,"notifications")){
        cairo_move_to(cr,5,23);cairo_curve_to(cr,11,18,6,6,16,6);cairo_curve_to(cr,26,6,21,18,27,23);cairo_close_path(cr);
        cairo_move_to(cr,14,27);cairo_line_to(cr,18,27);
    }else if(!strcmp(id,"linux")){
        cairo_rectangle(cr,3,6,26,20);cairo_move_to(cr,8,12);cairo_line_to(cr,12,16);cairo_line_to(cr,8,20);
        cairo_move_to(cr,16,20);cairo_line_to(cr,23,20);
    }else if(!strcmp(id,"power")){
        cairo_rectangle(cr,3,9,23,14);cairo_move_to(cr,29,13);cairo_line_to(cr,29,19);
        cairo_move_to(cr,15,11);cairo_line_to(cr,11,17);cairo_line_to(cr,17,16);cairo_line_to(cr,14,21);
    }else{
        cairo_arc(cr,16,16,11,0,2*G_PI);cairo_move_to(cr,16,15);cairo_line_to(cr,16,22);
        cairo_move_to(cr,16,10);cairo_line_to(cr,16,11);
    }
    cairo_stroke(cr);return FALSE;
}
static GtkWidget *settings_card(GtkWidget *page) {
    GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,10);
    gtk_style_context_add_class(gtk_widget_get_style_context(box),"content-card");
    gtk_box_pack_start(GTK_BOX(page),box,FALSE,FALSE,0);
    return box;
}
/* Both presentations read the same option model. Measure the actual row with
 * the active GTK font and theme; the dropdown sets the minimum window width. */
enum { CHOICE_LABEL, CHOICE_VALUE, CHOICE_ACTION };
typedef struct {GtkStack parent; GtkWidget *strip,*combo; int *current; gboolean updating;} SettingChoices;
typedef GtkStackClass SettingChoicesClass;
G_DEFINE_TYPE(SettingChoices,setting_choices,GTK_TYPE_STACK)

static void choices_width(GtkWidget *widget,gint *minimum,gint *natural) {
    SettingChoices *c=(SettingChoices*)widget;
    gtk_widget_get_preferred_width(c->combo,minimum,natural);
    if(c->strip){
        gint strip_width;
        gtk_widget_get_preferred_width(c->strip,NULL,&strip_width);
        *natural=MAX(*natural,strip_width);
    }
}
static void choices_width_for_height(GtkWidget *widget,gint height,gint *minimum,gint *natural) {
    choices_width(widget,minimum,natural);
}
static void choices_allocate(GtkWidget *widget,GtkAllocation *area) {
    SettingChoices *c=(SettingChoices*)widget;
    if(c->strip){
        gint needed;
        gtk_widget_get_preferred_width(c->strip,NULL,&needed);
        GtkWidget *next=area->width>=needed?c->strip:c->combo;
        GtkWidget *old=gtk_stack_get_visible_child(GTK_STACK(c));
        if(old!=next){
            GtkWidget *window=gtk_widget_get_toplevel(widget);
            GtkWidget *focus=GTK_IS_WINDOW(window)?gtk_window_get_focus(GTK_WINDOW(window)):NULL;
            gboolean had_focus=focus && old && (focus==old || gtk_widget_is_ancestor(focus,old));
            gtk_stack_set_visible_child(GTK_STACK(c),next);
            if(had_focus){
                GtkWidget *target=c->combo;
                if(next==c->strip){
                    GList *buttons=gtk_container_get_children(GTK_CONTAINER(c->strip));
                    target=g_list_nth_data(buttons,MAX(0,gtk_combo_box_get_active(GTK_COMBO_BOX(c->combo))));
                    g_list_free(buttons);
                }
                if(target)gtk_widget_grab_focus(target);
            }
        }
    }
    GTK_WIDGET_CLASS(setting_choices_parent_class)->size_allocate(widget,area);
}
static void setting_choices_class_init(SettingChoicesClass *klass) {
    GtkWidgetClass *widget=GTK_WIDGET_CLASS(klass);
    widget->get_preferred_width=choices_width;
    widget->get_preferred_width_for_height=choices_width_for_height;
    widget->size_allocate=choices_allocate;
}
static void setting_choices_init(SettingChoices *c) {
    gtk_stack_set_transition_type(GTK_STACK(c),GTK_STACK_TRANSITION_TYPE_NONE);
}

static void sync_choices(SettingChoices *c,int index) {
    c->updating=TRUE;
    gtk_combo_box_set_active(GTK_COMBO_BOX(c->combo),index);
    if(c->strip){
        GList *buttons=gtk_container_get_children(GTK_CONTAINER(c->strip));
        int i=0;
        for(GList *it=buttons;it;it=it->next,i++){
            GtkStyleContext *css=gtk_widget_get_style_context(it->data);
            if(i==index){
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(it->data),TRUE);
                gtk_style_context_add_class(css,"chosen");
            }else gtk_style_context_remove_class(css,"chosen");
        }
        g_list_free(buttons);
    }
    c->updating=FALSE;
}
static void choice_changed(GtkWidget *source,SettingChoices *c) {
    if(c->updating)return;
    int index;
    if(source==c->combo)index=gtk_combo_box_get_active(GTK_COMBO_BOX(source));
    else{
        if(!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(source)))return;
        index=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(source),"option-index"));
    }
    GtkTreeModel *model=gtk_combo_box_get_model(GTK_COMBO_BOX(c->combo));
    GtkTreeIter it;
    if(!gtk_tree_model_iter_nth_child(model,&it,NULL,index))return;
    gchar *op=NULL;
    gtk_tree_model_get(model,&it,CHOICE_ACTION,&op,-1);
    sync_choices(c,index);
    g_object_set_data_full(G_OBJECT(source),"action",op,g_free);
    selected(source,NULL);
}
static void update_option(GtkWidget *widget,gpointer unused) {
    if(G_TYPE_CHECK_INSTANCE_TYPE(widget,setting_choices_get_type())){
        SettingChoices *c=(SettingChoices*)widget;
        GtkTreeModel *model=gtk_combo_box_get_model(GTK_COMBO_BOX(c->combo));
        GtkTreeIter it;
        int i=0,value;
        for(gboolean found=gtk_tree_model_get_iter_first(model,&it);found;found=gtk_tree_model_iter_next(model,&it),i++){
            gtk_tree_model_get(model,&it,CHOICE_VALUE,&value,-1);
            if(value==*c->current){sync_choices(c,i);break;}
        }
    }else if(GTK_IS_CONTAINER(widget))gtk_container_foreach(GTK_CONTAINER(widget),update_option,NULL);
}
static GtkWidget *choice_card(GtkWidget *page,const char *label,const char *verb,const int *values,const char **names,
                              const char **actions,int n,int *current) {
    GtkWidget *card=g_object_get_data(G_OBJECT(page),"option-group");
    if(!card)card=settings_card(page);
    else if(g_object_get_data(G_OBJECT(card),"has-row"))
        gtk_box_pack_start(GTK_BOX(card),gtk_separator_new(GTK_ORIENTATION_HORIZONTAL),FALSE,FALSE,0);
    g_object_set_data(G_OBJECT(card),"has-row",GINT_TO_POINTER(1));
    GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
    gtk_box_pack_start(GTK_BOX(card),row,FALSE,FALSE,0);
    GtkWidget *title=gtk_label_new(label);
    gtk_label_set_line_wrap(GTK_LABEL(title),TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(title),PANGO_WRAP_WORD_CHAR);
    gtk_label_set_xalign(GTK_LABEL(title),0);
    gtk_widget_set_halign(title,GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(title),"card-title");
    gtk_box_pack_start(GTK_BOX(row),title,TRUE,TRUE,0);
    SettingChoices *c=g_object_new(setting_choices_get_type(),NULL);
    c->current=current;
    GtkListStore *model=gtk_list_store_new(3,G_TYPE_STRING,G_TYPE_INT,G_TYPE_STRING);
    c->combo=settings_combo(gtk_combo_box_new_with_model(GTK_TREE_MODEL(model)));
    GtkCellRenderer *text=gtk_cell_renderer_text_new();
    g_object_set(text,"ellipsize",PANGO_ELLIPSIZE_END,"max-width-chars",28,NULL);
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(c->combo),text,TRUE);
    gtk_cell_layout_add_attribute(GTK_CELL_LAYOUT(c->combo),text,"text",CHOICE_LABEL);
    atk_object_set_name(gtk_widget_get_accessible(c->combo),label);
    gtk_widget_set_halign(c->combo,GTK_ALIGN_START);
    gtk_stack_add_named(GTK_STACK(c),c->combo,"menu");
    GtkRadioButton *previous=NULL;
    if(n==2 && !actions){
        c->strip=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
        gtk_widget_set_halign(c->strip,GTK_ALIGN_START);
        gtk_stack_add_named(GTK_STACK(c),c->strip,"buttons");
    }
    for(int i=0;i<n;i++) {
        g_autofree gchar *op=actions?g_strdup(actions[i]):g_strdup_printf("%s-%d",verb,values[i]);
        GtkTreeIter it;
        gtk_list_store_insert_with_values(model,&it,-1,CHOICE_LABEL,names[i],CHOICE_VALUE,values[i],CHOICE_ACTION,op,-1);
        if(c->strip){
            GtkWidget *b=gtk_radio_button_new_with_label_from_widget(previous,names[i]);
            previous=GTK_RADIO_BUTTON(b);
            gtk_toggle_button_set_mode(GTK_TOGGLE_BUTTON(b),FALSE);
            g_object_set_data(G_OBJECT(b),"option-index",GINT_TO_POINTER(i));
            g_signal_connect(b,"toggled",G_CALLBACK(choice_changed),c);
            gtk_box_pack_start(GTK_BOX(c->strip),b,FALSE,FALSE,0);
        }
    }
    g_object_unref(model);
    g_signal_connect(c->combo,"changed",G_CALLBACK(choice_changed),c);
    gtk_box_pack_start(GTK_BOX(row),GTK_WIDGET(c),FALSE,FALSE,0);
    update_option(GTK_WIDGET(c),NULL);
    return card;
}
static void setting_row(GtkWidget *page,const char *label,const char *verb,const int *values,const char **names,int n,int *current) {
    choice_card(page,label,verb,values,names,NULL,n,current);
}
static void select_settings_page(GtkListBox *list,GtkListBoxRow *row,Panel *p) {
    if(row)gtk_stack_set_visible_child_name(GTK_STACK(p->stack),g_object_get_data(G_OBJECT(row),"page-id"));
}
static void sync_sidebar(GtkStack *stack,GParamSpec *spec,GtkListBox *list) {
    const char *id=gtk_stack_get_visible_child_name(stack);
    for(int i=0; ;i++){
        GtkListBoxRow *row=gtk_list_box_get_row_at_index(list,i);
        if(!row)break;
        if(!g_strcmp0(id,g_object_get_data(G_OBJECT(row),"page-id"))){
            gtk_list_box_select_row(list,row);break;
        }
    }
}
static GtkWidget *page(Panel *p,const char *id,const char *title) {
    GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,12);
    gtk_container_set_border_width(GTK_CONTAINER(box),18);
    GtkWidget *heading=gtk_label_new(title);
    gtk_widget_set_halign(heading,GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(heading),"page-title");
    gtk_box_pack_start(GTK_BOX(box),heading,FALSE,FALSE,4);
    GtkWidget *row=gtk_list_box_row_new();
    GtkWidget *item=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8*p->scale/100);
    GtkWidget *mark=gtk_drawing_area_new();
    gtk_widget_set_size_request(mark,18*p->scale/100,18*p->scale/100);
    g_signal_connect(mark,"draw",G_CALLBACK(category_mark),(gpointer)id);
    gtk_box_pack_start(GTK_BOX(item),mark,FALSE,FALSE,0);
    GtkWidget *caption=gtk_label_new(title);
    gtk_label_set_line_wrap(GTK_LABEL(caption),TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(caption),PANGO_WRAP_WORD_CHAR);
    gtk_label_set_xalign(GTK_LABEL(caption),0);
    gtk_box_pack_start(GTK_BOX(item),caption,TRUE,TRUE,0);
    gtk_container_add(GTK_CONTAINER(row),item);
    g_object_set_data(G_OBJECT(row),"page-id",(gpointer)id);
    gtk_stack_add_titled(GTK_STACK(p->stack),box,id,title);
    gtk_container_add(GTK_CONTAINER(p->sidebar),row);
    return box;
}
static void bring_back(GtkButton *b,Panel *p) {
    int y=p->scale*PANEL_TOP/100+12;
    for(GList *l=wnck_screen_get_windows(p->screen);l;l=l->next) {
        WnckWindow *w=l->data;
        if(wnck_window_is_skip_tasklist(w)||wnck_window_is_maximized(w)||wnck_window_is_fullscreen(w)) continue;
        int x,wy,width,height; wnck_window_get_geometry(w,&x,&wy,&width,&height);
        int nx=CLAMP(x,0,MAX(0,wnck_screen_get_width(p->screen)-width));
        int ny=CLAMP(wy,y,MAX(y,wnck_screen_get_height(p->screen)-height));
        if(nx!=x||ny!=wy) wnck_window_set_geometry(w,WNCK_WINDOW_GRAVITY_STATIC,WNCK_WINDOW_CHANGE_X|WNCK_WINDOW_CHANGE_Y,nx,ny,width,height);
    }
}
#include "panel-mac.h"
#include "panel-linux.h"
/* The optional small-text font (UiFont): run/ui-font says none, busy <percent>, ready or error. */
static void update_ui_font(Panel *p) {
    if(!p->font_status)return;
    g_autofree gchar *state=NULL;
    g_file_get_contents("run/ui-font",&state,NULL,NULL);
    if(state)g_strstrip(state);
    gboolean ready=!g_strcmp0(state,"ready"), busy=state && g_str_has_prefix(state,"busy ");
    g_autofree gchar *line=busy?g_strdup_printf(T("正在下载：%s%%"),state+5):
        g_strdup(ready?T("已安装。重新打开桌面和 Linux 程序后生效。"):!g_strcmp0(state,"error")?T("下载失败，请检查网络后重试。"):T("未安装"));
    gtk_label_set_text(GTK_LABEL(p->font_status),line);
    gtk_button_set_label(GTK_BUTTON(p->font_button),ready?T("删除字体"):T("下载（约 25 MB）"));
    g_object_set_data_full(G_OBJECT(p->font_button),"op",g_strdup(ready?"font-remove":"font-get"),g_free);
    gtk_widget_set_sensitive(p->font_button,!busy);
}
static void font_clicked(GtkButton *b,gpointer unused) {
    const char *op=g_object_get_data(G_OBJECT(b),"op");
    if(op)action(op);
}
static void update_storage(Panel *p) {
    g_autofree gchar *state=NULL;
    gboolean known=g_file_get_contents("run/ubuntu-storage",&state,NULL,NULL);
    gboolean granted=known && !g_strcmp0(state,"1");
    gtk_label_set_text(GTK_LABEL(p->storage_status),!known?T("正在读取授权状态"):granted?T("已开启"):T("未开启"));
    gtk_button_set_label(GTK_BUTTON(p->storage_button),granted?T("修改授权"):T("开启授权"));
}
static void update_ubuntu_controls(Panel *p) {
    gchar *state=NULL;
    g_file_get_contents("run/ubuntu-state",&state,NULL,NULL);
    gboolean ready=state && g_str_has_prefix(state,"ready\n");
    gboolean busy=state && g_str_has_prefix(state,"busy\n");
    gboolean downloading=state && g_str_has_prefix(state,"busy-download\n");
    gboolean paused=state && g_str_has_prefix(state,"paused\n");
    const char *status=state?strchr(state,'\n'):NULL;
    guint64 bytes=0;
    if (status && status[1]=='@') {
        bytes=g_ascii_strtoull(status+2,NULL,10);
        status=strchr(status+2,'\n');
    }
    gchar *size=g_format_size(bytes);
    gchar *cache_label=bytes?g_strdup_printf(T("清除安装包缓存（%s）"),size):g_strdup(T("没有安装包缓存"));
    gtk_button_set_label(GTK_BUTTON(p->ubuntu_cache),cache_label);
    gtk_widget_set_sensitive(p->ubuntu_cache,bytes>0 && !busy && !downloading);
    g_free(cache_label);
    g_free(size);
    gtk_label_set_text(GTK_LABEL(p->ubuntu_status),status?status+1:T("正在读取安装状态"));
    gtk_button_set_label(GTK_BUTTON(p->ubuntu_action),downloading?T("取消下载"):paused?T("继续下载"):T("安装 Ubuntu 核心"));
    if(busy)gtk_button_set_label(GTK_BUTTON(p->ubuntu_action),T("处理中…"));
    gtk_widget_set_sensitive(p->ubuntu_action,state && !busy);
    g_object_set_data(G_OBJECT(p->ubuntu_action),"action",downloading?"linux-cancel":"linux-install");
    gtk_widget_set_visible(p->ubuntu_action,!ready);
    gtk_widget_set_sensitive(p->ubuntu_refresh,ready);
    gtk_widget_set_visible(p->ubuntu_restart,ready);
    gtk_widget_set_sensitive(p->ubuntu_manage,ready);
    LinuxControls *c=linux_controls(p);
    if(c){
        gtk_widget_set_sensitive(c->region,ready);
        gtk_widget_set_sensitive(c->ssh,ready);
    }
    g_free(state);
}
static GtkWidget *fact_row(GtkWidget *card,const char *label,const char *value){
    GtkWidget *line=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,12);
    gtk_box_pack_start(GTK_BOX(line),notification_label(label),TRUE,TRUE,0);
    GtkWidget *text=gtk_label_new(value);
    gtk_label_set_ellipsize(GTK_LABEL(text),PANGO_ELLIPSIZE_END);
    gtk_box_pack_end(GTK_BOX(line),text,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(card),line,FALSE,FALSE,3);
    return text;
}
static void sync_access(Panel *p) {
    GtkLabel *access=p->stack?g_object_get_data(G_OBJECT(p->stack),"access-state"):NULL;
    if(access)gtk_label_set_text(access,!p->notify_access?T("未授权"):
             p->notify_ready?T("已授权"):T("已授权 · 服务未连接"));
}
static void update_setting_values(Panel *p) {
    update_option(p->stack,NULL);
    sync_access(p);
    GtkLabel *ime=g_object_get_data(G_OBJECT(p->stack),"ime-current");
    const char *input=g_object_get_data(G_OBJECT(p->ime_button),"input-name");
    if(ime)gtk_label_set_text(ime,input?input:"");
    GtkLabel *render=g_object_get_data(G_OBJECT(p->stack),"render-size");
    g_autofree char *size=g_strdup_printf("%d × %d",wnck_screen_get_width(p->screen),wnck_screen_get_height(p->screen));
    if(render)gtk_label_set_text(render,size);
    gchar *text=g_strdup_printf(T("桌面当前渲染尺寸   %d × %d"),gdk_screen_get_width(gdk_screen_get_default()),gdk_screen_get_height(gdk_screen_get_default()));
    g_auto(GStrv) output=p->output_info?g_strsplit(p->output_info,"\t",2):NULL;
    GtkLabel *name=g_object_get_data(G_OBJECT(p->stack),"screen-name");
    const char *title=output && output[0]?output[0]:"";
    gtk_label_set_text(name,title);
    gtk_widget_set_visible(GTK_WIDGET(name),*title!=0);
    gtk_widget_set_tooltip_text(GTK_WIDGET(name),title);
    g_autofree char *details=output && output[0] && output[1] && *output[1]?g_strconcat(output[1],"\n",text,NULL):g_strdup(text);
    gtk_label_set_text(GTK_LABEL(p->resolution_label),details);g_free(text);
    text=g_strdup_printf(T("已打开 %d 个安卓应用窗口"),p->opened);
    gtk_label_set_text(GTK_LABEL(p->count_label),text);g_free(text);
}
static void confirm_linux(GtkButton *button,Panel *p) {
    const char *op=g_object_get_data(G_OBJECT(button),"action");
    gboolean removing=!strcmp(op,"linux-remove"), restarting=!strcmp(op,"linux-restart");
    GtkWidget *dialog=gtk_message_dialog_new(GTK_WINDOW(p->settings),GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_QUESTION,GTK_BUTTONS_NONE,"%s",restarting?T("重启 Ubuntu？"):removing?T("删除 Ubuntu 应用环境？"):T("重置 Ubuntu 系统？"));
    gtk_widget_set_name(dialog,"xdesx-settings");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),"%s",restarting?T("所有打开的 Linux 应用将关闭，请先保存工作。安卓和 Mac 窗口会保留。"):removing?
        T("请先自行备份重要文件。此操作不会自动备份。将关闭 Linux 应用，删除系统、主目录中的文件和已下载的镜像。"):T("请先自行备份重要文件。此操作不会自动备份。将关闭 Linux 应用，清空系统和主目录，还原成全新的 Ubuntu。共享文件夹 /mnt/xdesx 和手机存储不受影响。"));
    gtk_dialog_add_buttons(GTK_DIALOG(dialog),T("取消"),GTK_RESPONSE_CANCEL,restarting?T("重启 Ubuntu"):removing?T("删除"):T("重置"),GTK_RESPONSE_ACCEPT,NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog),GTK_RESPONSE_CANCEL);
    if(run_dialog(GTK_DIALOG(dialog))==GTK_RESPONSE_ACCEPT) {
        action(op);
        if(g_object_get_data(G_OBJECT(button),"hide-on-restart"))gtk_widget_hide(GTK_WIDGET(button));   /* its restart is done */
    }
    gtk_widget_destroy(dialog);
}
static void size_settings_sidebar(GtkWidget *body,GtkAllocation *area,GtkWidget *nav) {
    int normal=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(nav),"sidebar-width"));
    int width=MAX(1,MIN(normal,area->width/3));
    int previous;
    gtk_widget_get_size_request(nav,&previous,NULL);
    if(width!=previous)gtk_widget_set_size_request(nav,width,-1);
}

// Render the live desktop background only when this settings page is exposed.
// Keep the original root pixmap, including the 1x1 solid path.
static gboolean display_preview(GtkWidget *widget,cairo_t *cr,Panel *p){
    double w=gtk_widget_get_allocated_width(widget),h=gtk_widget_get_allocated_height(widget);
    double pad=MAX(2.,w/35);
    GdkRGBA ink;
    gtk_style_context_get_color(gtk_widget_get_style_context(widget),GTK_STATE_FLAG_NORMAL,&ink);
    gdk_cairo_set_source_rgba(cr,&ink);
    cairo_rectangle(cr,0,0,w,h*.87);
    cairo_rectangle(cr,w*.45,h*.87,w*.1,h*.1);
    cairo_rectangle(cr,w*.34,h*.97,w*.32,h*.03);
    cairo_fill(cr);
    if(!p->wallpaper || !p->pixmap_width || !p->pixmap_height)return TRUE;
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    cairo_surface_t *image=cairo_xlib_surface_create(d,p->wallpaper,DefaultVisual(d,DefaultScreen(d)),
                                                     p->pixmap_width,p->pixmap_height);
    cairo_translate(cr,pad,pad);
    cairo_rectangle(cr,0,0,w-2*pad,h*.87-2*pad);
    cairo_clip(cr);
    cairo_scale(cr,(w-2*pad)/p->pixmap_width,(h*.87-2*pad)/p->pixmap_height);
    cairo_set_source_surface(cr,image,0,0);
    cairo_pattern_set_extend(cairo_get_source(cr),CAIRO_EXTEND_PAD);
    cairo_pattern_set_filter(cairo_get_source(cr),CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_surface_destroy(image);
    return TRUE;
}
static void settings_contents(Panel *p) {
    GtkWidget *body=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,1);
    p->stack=gtk_stack_new();
    GtkStack *s=GTK_STACK(p->stack);
    gtk_stack_set_homogeneous(s,FALSE);
    gtk_widget_set_hexpand(p->stack,TRUE);
    GtkWidget *nav=gtk_scrolled_window_new(NULL,NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(nav),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
    p->sidebar=gtk_list_box_new();
    gtk_widget_set_name(p->sidebar,"settings-nav");

    GtkWidget *side=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
    GtkWidget *heading=gtk_label_new(T("设置"));
    gtk_label_set_xalign(GTK_LABEL(heading),0);
    gtk_style_context_add_class(gtk_widget_get_style_context(heading),"page-title");
    gtk_widget_set_margin_start(heading,16*p->scale/100);
    gtk_widget_set_margin_top(heading,18*p->scale/100);
    gtk_widget_set_margin_bottom(heading,10*p->scale/100);
    gtk_box_pack_start(GTK_BOX(side),heading,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(side),p->sidebar,TRUE,TRUE,0);
    gtk_container_add(GTK_CONTAINER(nav),side);
    gtk_stack_set_transition_type(s,GTK_STACK_TRANSITION_TYPE_NONE);
    g_signal_connect_object(body,"size-allocate",G_CALLBACK(size_settings_sidebar),nav,0);
    g_object_set_data(G_OBJECT(nav),"sidebar-width",GINT_TO_POINTER(188*p->scale/100));
    g_signal_connect(p->sidebar,"row-selected",G_CALLBACK(select_settings_page),p);
    g_signal_connect_object(s,"notify::visible-child-name",G_CALLBACK(sync_sidebar),p->sidebar,0);
    gtk_box_pack_start(GTK_BOX(body),nav,FALSE,FALSE,0);
    GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_AUTOMATIC,GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(scroll),1);
    gtk_container_add(GTK_CONTAINER(scroll),p->stack);
    gtk_box_pack_start(GTK_BOX(body),scroll,TRUE,TRUE,0);
    gtk_container_add(GTK_CONTAINER(p->settings),body);
    GtkWidget *view=page(p,"display",T("显示"));
    gtk_list_box_select_row(GTK_LIST_BOX(p->sidebar),GTK_LIST_BOX_ROW(gtk_list_box_get_row_at_index(GTK_LIST_BOX(p->sidebar),0)));
    GtkWidget *display=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,18*p->scale/100);
    gtk_box_pack_start(GTK_BOX(settings_card(view)),display,FALSE,FALSE,0);
    GtkWidget *monitor=gtk_drawing_area_new();
    gtk_widget_set_size_request(monitor,132*p->scale/100,88*p->scale/100);
    gtk_widget_set_valign(monitor,GTK_ALIGN_CENTER);
    g_object_set_data(G_OBJECT(s),"monitor",monitor);
    g_signal_connect(monitor,"draw",G_CALLBACK(display_preview),p);
    gtk_box_pack_start(GTK_BOX(display),monitor,FALSE,FALSE,0);
    p->resolution_label=gtk_label_new(NULL);
    gtk_label_set_line_wrap(GTK_LABEL(p->resolution_label),TRUE);
    gtk_label_set_xalign(GTK_LABEL(p->resolution_label),0);
    GtkWidget *facts=gtk_box_new(GTK_ORIENTATION_VERTICAL,6),*name=gtk_label_new(NULL);
    gtk_widget_set_valign(facts,GTK_ALIGN_CENTER);
    gtk_label_set_ellipsize(GTK_LABEL(name),PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(name),0);
    gtk_widget_set_no_show_all(name,TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(name),"card-title");
    g_object_set_data(G_OBJECT(s),"screen-name",name);
    gtk_box_pack_start(GTK_BOX(facts),name,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(facts),p->resolution_label,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(display),facts,TRUE,TRUE,4);
    const int scales[]={100,125,150,175,200,250,300},renders[]={100,67,50},speed[]={75,100,150},yesno[]={1,0},limits[]={2,3,4,6,0};
    const char *sc[]={"100%","125%","150%","175%","200%","250%","300%"},*rs[]={T("原生"),"67%","50%"},*sp[]={T("慢"),T("标准"),T("快")},*yn[]={T("开"),T("关")},*ls[]={"2","3","4","6",T("不限")};
    linux_heading(view,T("缩放与分辨率"));
    g_object_set_data(G_OBJECT(view),"option-group",settings_card(view));
    setting_row(view,T("界面大小"),"scale",scales,sc,7,&p->scale);
    setting_row(view,T("渲染分辨率"),"render",renders,rs,3,&p->render);
    const int filters[]={0,1,2,3};
    const char *fl[]={T("关闭"),T("清晰"),"FSR",T("像素")};
    setting_row(view,T("缩放方式"),"filter",filters,fl,4,&p->filter);
    const int rates[]={0,30,60,120};
    const char *rn[]={T("自动"),"30","60","120"}; // 0: the screen's own refresh rate, not "no limit"
    linux_heading(view,T("外屏输出"));
    g_object_set_data(G_OBJECT(view),"option-group",settings_card(view));
    setting_row(view,T("帧率上限"),"fps",rates,rn,4,&p->fps);
    const int rotations[]={0,1,2,3};
    const char *angles[]={"0°","90°","180°","270°"};
    g_object_set_data(G_OBJECT(view),"option-group",NULL);
    p->rotation_card=choice_card(view,T("外屏旋转"),"rotate",rotations,angles,NULL,4,&p->rotation);
    gtk_widget_show_all(p->rotation_card);
    gtk_widget_set_no_show_all(p->rotation_card,TRUE);
    gtk_widget_set_visible(p->rotation_card,p->rotation>=0);
    view=page(p,"appearance",T("外观与语言"));
    const int languages[]={0,1,2,3}, appearances[]={0,1,2};
    const char *langs[]={T("系统默认"),"English","简体中文","繁體中文"},*looks[]={T("跟随系统"),T("浅色"),T("深色")};
    linux_heading(view,T("界面"));
    GtkWidget *interface_card=settings_card(view);
    g_object_set_data(G_OBJECT(view),"option-group",interface_card);
    setting_row(view,T("语言"),"lang",languages,langs,4,&p->language);
    setting_row(view,T("外观"),"appearance",appearances,looks,3,&p->appearance);
    gtk_box_pack_start(GTK_BOX(interface_card),ui_toggle(p,T("紧凑菜单和列表"),DESK_COMPACT),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(view),notification_label(T("此设置用于 xdesx 桌面。安卓应用使用手机或应用内的主题。")),FALSE,FALSE,0);
    linux_heading(view,T("顶部面板"));
    GtkWidget *bar_card=settings_card(view);
    gtk_box_pack_start(GTK_BOX(bar_card),ui_toggle(p,T("电量百分比"),DESK_BATTERY),FALSE,FALSE,0);
    const char *clocks[]={T("跟随系统"),T("24 小时制"),T("12 小时制")};
    g_object_set_data(G_OBJECT(view),"option-group",bar_card);
    setting_row(view,T("时间格式"),"clock-format",appearances,clocks,3,&p->clock_format);
    GtkWidget *font_card=settings_card(view);
    GtkWidget *font_title=notification_label(T("小字优化字体"));
    gtk_style_context_add_class(gtk_widget_get_style_context(font_title),"card-title");
    gtk_box_pack_start(GTK_BOX(font_card),font_title,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(font_card),notification_label(T("更纱黑体 UI：专为屏幕小字微调，中文更清晰，用于 xdesx 和 Linux 程序。下载约 25 MB，占用约 48 MB。开源字体（SIL OFL）。")),FALSE,FALSE,0);
    p->font_status=notification_label("");
    gtk_box_pack_start(GTK_BOX(font_card),p->font_status,FALSE,FALSE,0);
    p->font_button=gtk_button_new_with_label("");
    gtk_widget_set_halign(p->font_button,GTK_ALIGN_START);
    g_signal_connect(p->font_button,"clicked",G_CALLBACK(font_clicked),NULL);
    gtk_box_pack_start(GTK_BOX(font_card),p->font_button,FALSE,FALSE,0);
    update_ui_font(p);
    GtkWidget *background=page(p,"wallpaper",T("桌面背景"));
    wallpaper_controls(background,p);
    linux_heading(background,T("桌面小组件"));
    GtkWidget *widgets=settings_card(background);
    GtkWidget *manage=widget_button(p,T("管理小组件"));
    g_object_set_data(G_OBJECT(s),"widget-management",manage);
    widget_count(p,p->board?p->board->count:0);
    gtk_box_pack_start(GTK_BOX(widgets),manage,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(widgets),notification_label(T("各显示器和手机横竖屏分别保存小组件。")),FALSE,FALSE,0);
    GtkWidget *lock=ui_toggle(p,T("锁定小组件位置"),DESK_LOCK);
    gtk_box_pack_start(GTK_BOX(widgets),lock,FALSE,FALSE,0);
    GtkWidget *arrange=gtk_button_new_with_label(T("还原小组件位置"));
    g_signal_connect(arrange,"clicked",G_CALLBACK(arrange_widgets),p);
    g_object_bind_property(g_object_get_data(G_OBJECT(lock),"switch"),"active",arrange,"sensitive",G_BINDING_INVERT_BOOLEAN|G_BINDING_SYNC_CREATE);
    gtk_box_pack_start(GTK_BOX(widgets),arrange,FALSE,FALSE,0);
    GtkWidget *linux_page=page(p,"linux","Ubuntu / Linux");
    view=page(p,"windows",T("桌面与窗口"));
    linux_heading(view,T("窗口布局"));
    GtkWidget *layout=settings_card(view);
    g_object_set_data(G_OBJECT(view),"option-group",layout);
    setting_row(view,T("记住窗口布局"),"remember",yesno,yn,2,&p->remember);
    GtkWidget *b=gtk_button_new_with_label(T("将窗口移回屏幕内"));
    g_signal_connect(b,"clicked",G_CALLBACK(bring_back),p);
    gtk_widget_set_halign(b,GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(layout),b,FALSE,FALSE,0);
    linux_heading(view,T("窗口快捷键"));
    GtkWidget *shortcuts=settings_card(view);
    fact_row(shortcuts,T("切换窗口"),"Alt + Tab");
    fact_row(shortcuts,T("关闭窗口"),"Alt + F4");
    fact_row(shortcuts,T("贴靠 / 最大化 / 还原"),"Super + ← → ↑ ↓");
    fact_row(shortcuts,T("显示桌面"),"Super + D");
    fact_row(shortcuts,T("窗口菜单"),T("Alt + 空格"));
    fact_row(shortcuts,T("启动菜单"),"Alt + F1");
    GtkWidget *help=gtk_expander_new(T("操作说明"));
    gtk_box_pack_start(GTK_BOX(shortcuts),help,FALSE,FALSE,0);
    shortcuts=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);
    gtk_container_add(GTK_CONTAINER(help),shortcuts);
    gtk_box_pack_start(GTK_BOX(shortcuts),notification_label(T("Alt + Tab 按最近使用的顺序切换窗口，松开 Alt 确认，Esc 取消，按住 Shift 反向切换。Alt + F4 关闭窗口。")),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(shortcuts),notification_label(T("Super + ← / → 贴靠半屏，再按 ↑ 或 ↓ 贴靠四角。未贴靠时，↑ 最大化，↓ 还原或最小化。也可以把窗口拖到屏幕边缘或角落，或右键点击任务栏中的窗口。")),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(shortcuts),notification_label(T("Super + D 显示桌面，再按一次恢复窗口。")),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(shortcuts),notification_label(T("Alt + 空格打开窗口菜单，Alt + F1 打开启动器。按住 Alt 用左键拖动可移动窗口，用右键拖动可调整大小。")),FALSE,FALSE,0);
    view=page(p,"input",T("输入与触摸板"));
    linux_heading(view,T("鼠标"));
    g_object_set_data(G_OBJECT(view),"option-group",settings_card(view));
    setting_row(view,T("鼠标速度"),"mouse",speed,sp,3,&p->mouse);
    linux_heading(view,T("触摸板"));
    g_object_set_data(G_OBJECT(view),"option-group",settings_card(view));
    const char *tracking[]={"MacBook",T("经典")};
    setting_row(view,T("触摸板手感"),"padprofile",yesno,tracking,2,&p->padprofile);
    setting_row(view,T("触摸板速度"),"pad",speed,sp,3,&p->pad);
    setting_row(view,T("自然滚动"),"reverse",yesno,yn,2,&p->reverse);
    linux_heading(view,T("键盘"));
    GtkWidget *keyboard=settings_card(view);
    g_object_set_data(G_OBJECT(s),"ime-current",fact_row(keyboard,T("输入法"),""));
    GtkWidget *ime=gtk_button_new_with_label(T("切换安卓输入法"));
    g_signal_connect(ime,"clicked",G_CALLBACK(pick_ime),NULL);
    gtk_widget_set_halign(ime,GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(keyboard),ime,FALSE,FALSE,0);
    const char *notice_names[]={T("仅显示应用名"),T("显示通知摘要")},*notice_actions[]={"notify-names","notify-summary"};
    GtkWidget *sound=page(p,"audio",T("声音输出"));
    view=settings_card(sound);
    gtk_box_pack_start(GTK_BOX(view),notification_label(T("首选音频输出")),FALSE,FALSE,0);
    GtkWidget *outputs=settings_combo(gtk_combo_box_text_new());
    GList *cells=gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(outputs));
    for(GList *i=cells;i;i=i->next)
        if(GTK_IS_CELL_RENDERER_TEXT(i->data))g_object_set(i->data,"ellipsize",PANGO_ELLIPSIZE_END,"max-width-chars",30,NULL);
    g_list_free(cells);
    atk_object_set_name(gtk_widget_get_accessible(outputs),T("首选音频输出"));
    g_object_set_data(G_OBJECT(s),"outputs",outputs);
    gtk_box_pack_start(GTK_BOX(view),outputs,FALSE,FALSE,0);
    GtkWidget *info=notification_label("");
    g_object_set_data(G_OBJECT(s),"output-info",info);
    gtk_box_pack_start(GTK_BOX(view),info,FALSE,FALSE,0);
    g_signal_connect(outputs,"changed",G_CALLBACK(audio_select),p);
    g_signal_connect(s,"notify::visible-child-name",G_CALLBACK(audio_page_selected),p);
    view=settings_card(sound);
    gtk_box_pack_start(GTK_BOX(view),notification_label(T("媒体音量")),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(view),volume_control(p),FALSE,FALSE,0);
    GtkWidget *notices=page(p,"notifications",T("通知"));
    view=settings_card(notices);
    gtk_box_pack_start(GTK_BOX(view),ui_toggle(p,T("桌面免打扰"),DESK_DND),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(view),notification_label(T("隐藏桌面未读提示，手机不受影响")),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(view),ui_toggle(p,T("显示 Android 通知"),DESK_NOTICES),FALSE,FALSE,0);
    view=choice_card(notices,T("通知内容"),NULL,yesno,notice_names,notice_actions,2,&p->notify_names);
    g_object_set_data(G_OBJECT(s),"access-state",fact_row(view,T("通知访问权限"),""));
    GtkWidget *access=notify_button(T("手机通知访问设置"),"notify-access");
    gtk_widget_set_halign(access,GTK_ALIGN_START);gtk_box_pack_start(GTK_BOX(view),access,FALSE,FALSE,0);
    GtkWidget *header=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,12);
    gtk_box_pack_start(GTK_BOX(settings_card(linux_page)),header,FALSE,FALSE,0);
    GtkWidget *identity=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
    gtk_box_pack_start(GTK_BOX(header),identity,TRUE,TRUE,0);
    linux_heading(identity,"Ubuntu 26.04 LTS  ·  ARM64  ·  Burrow");
    p->ubuntu_status=gtk_label_new(NULL);
    gtk_label_set_line_wrap(GTK_LABEL(p->ubuntu_status),TRUE);
    gtk_box_pack_start(GTK_BOX(identity),p->ubuntu_status,FALSE,FALSE,0);
    gtk_label_set_xalign(GTK_LABEL(p->ubuntu_status),0);
    p->ubuntu_restart=gtk_button_new_with_label(T("重启 Ubuntu"));
    gtk_widget_set_no_show_all(p->ubuntu_restart,TRUE);
    gtk_widget_set_halign(p->ubuntu_restart,GTK_ALIGN_START);
    g_object_set_data(G_OBJECT(p->ubuntu_restart),"action","linux-restart");
    g_signal_connect(p->ubuntu_restart,"clicked",G_CALLBACK(confirm_linux),p);
    gtk_box_pack_start(GTK_BOX(header),p->ubuntu_restart,FALSE,FALSE,0);
    p->ubuntu_action=gtk_button_new();
    gtk_widget_set_no_show_all(p->ubuntu_action,TRUE);
    gtk_widget_set_valign(p->ubuntu_action,GTK_ALIGN_CENTER);
    gtk_widget_set_valign(p->ubuntu_restart,GTK_ALIGN_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(p->ubuntu_restart),"primary");
    gtk_style_context_add_class(gtk_widget_get_style_context(p->ubuntu_action),"primary");
    g_signal_connect(p->ubuntu_action,"clicked",G_CALLBACK(selected),NULL);
    gtk_box_pack_start(GTK_BOX(header),p->ubuntu_action,FALSE,FALSE,0);

    GtkWidget *sections=gtk_stack_new();
    gtk_stack_set_homogeneous(GTK_STACK(sections),FALSE);
    gtk_stack_set_transition_type(GTK_STACK(sections),GTK_STACK_TRANSITION_TYPE_NONE);
    g_object_set_data(G_OBJECT(s),"linux-pages",sections);
    GtkWidget *tabs=gtk_stack_switcher_new();
    gtk_widget_set_name(tabs,"linux-tabs");
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(tabs),GTK_STACK(sections));
    GtkWidget *rail=gtk_scrolled_window_new(NULL,NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(rail),GTK_POLICY_AUTOMATIC,GTK_POLICY_NEVER);
    gtk_container_add(GTK_CONTAINER(rail),tabs);
    gtk_box_pack_start(GTK_BOX(linux_page),rail,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(linux_page),sections,FALSE,FALSE,0);
    const char *ids[]={"system","storage","graphics","region","ssh"};
    const char *titles[]={T("系统管理"),T("文件与存储"),T("图形驱动"),T("语言与时区"),"SSH"};
    GtkWidget *parts[G_N_ELEMENTS(ids)];
    for(unsigned i=0;i<G_N_ELEMENTS(ids);i++){
        parts[i]=gtk_box_new(GTK_ORIENTATION_VERTICAL,12);
        gtk_stack_add_titled(GTK_STACK(sections),parts[i],ids[i],titles[i]);
    }
    GtkWidget *cache_card=settings_card(parts[0]);
    linux_heading(cache_card,T("安装与维护"));
    p->ubuntu_refresh=notify_button(T("刷新 Linux 应用列表"),"linux-refresh");
    gtk_widget_set_halign(p->ubuntu_refresh,GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(cache_card),p->ubuntu_refresh,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(cache_card),notification_label(T("保留安装包可离线重置 Ubuntu。清除后可继续使用已安装的应用，下次重置时会重新下载。")),FALSE,FALSE,0);
    p->ubuntu_cache=notify_button("","linux-clear-cache");
    gtk_widget_set_halign(p->ubuntu_cache,GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(cache_card),p->ubuntu_cache,FALSE,FALSE,0);
    GtkWidget *recovery=settings_card(parts[0]);
    linux_heading(recovery,T("系统恢复"));
    p->ubuntu_manage=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);
    gtk_box_pack_start(GTK_BOX(recovery),p->ubuntu_manage,FALSE,FALSE,0);
    for(int i=0;i<2;i++){
        GtkWidget *button=gtk_button_new_with_label(i?T("删除 Ubuntu…"):T("重置系统…"));
        gtk_widget_set_halign(button,GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(button),"destructive");
        gtk_box_pack_start(GTK_BOX(p->ubuntu_manage),notification_label(i?T("移除系统、主目录和安装包。"):T("清空系统和主目录，恢复为全新 Ubuntu。")),FALSE,FALSE,0);
        g_object_set_data(G_OBJECT(button),"action",i?"linux-remove":"linux-reset");
        g_signal_connect(button,"clicked",G_CALLBACK(confirm_linux),p);
        gtk_box_pack_start(GTK_BOX(p->ubuntu_manage),button,FALSE,FALSE,0);
    }
    view=settings_card(parts[1]);
    linux_heading(view,T("共享文件"));
    GtkWidget *shared_hint=notification_label(T("共享文件：Ubuntu 在 /mnt/xdesx 保存，安卓在系统文件选择器中打开 xdesx。卸载前请另存需要保留的文件。"));
    gtk_box_pack_start(GTK_BOX(view),shared_hint,FALSE,FALSE,0);
    GtkWidget *storage_card=settings_card(parts[1]);
    gtk_box_pack_start(GTK_BOX(storage_card),notification_label(T("手机存储")),FALSE,FALSE,0);
    p->storage_status=notification_label("");
    gtk_box_pack_start(GTK_BOX(storage_card),p->storage_status,FALSE,FALSE,0);
    p->storage_button=notify_button("","linux-storage");
    gtk_widget_set_halign(p->storage_button,GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(storage_card),p->storage_button,FALSE,FALSE,0);
    update_storage(p);
    gtk_box_pack_start(GTK_BOX(storage_card),notification_label(T("允许 Ubuntu 应用和 SSH 会话读取、修改和删除手机公共文件。更改授权后，请重启 Ubuntu 会话和已开启的 SSH 服务，然后打开 /mnt/phone。Thunar 删除的文件可能无法恢复。安装文件管理器：sudo apt install thunar。")),FALSE,FALSE,0);
    LinuxControls *guest_controls=g_new0(LinuxControls,1);
    g_object_set_data_full(G_OBJECT(p->stack),"linux-controls",guest_controls,free_linux_controls);
    driver_card(parts[2],guest_controls);
    g_signal_connect(guest_controls->driver_restart,"clicked",G_CALLBACK(confirm_linux),p);
    region_card(parts[3],guest_controls);
    ssh_card(parts[4],guest_controls,p);
    g_signal_connect(s,"notify::visible-child-name",G_CALLBACK(linux_page_selected),NULL);
    update_ubuntu_controls(p);
    view=page(p,"power",T("性能与电源"));
    linux_heading(view,T("安卓应用"));
    GtkWidget *limit=settings_card(view);
    g_object_set_data(G_OBJECT(view),"option-group",limit);
    p->count_label=notification_label("");
    setting_row(view,T("安卓应用窗口上限"),"limit",limits,ls,5,&p->limit);
    gtk_box_pack_start(GTK_BOX(limit),p->count_label,FALSE,FALSE,0);
    battery_card(view,guest_controls);
    GtkWidget *about_page=page(p,"about",T("关于与诊断"));
    view=settings_card(about_page);
    g_autofree gchar *version=NULL;
    g_file_get_contents("run/xdesx-version",&version,NULL,NULL);
    if(version)g_strstrip(version);
    g_autofree gchar *about=g_strdup_printf("xdesx %s",version&&*version?version:"");
    GtkWidget *about_label=gtk_label_new(about);
    gtk_label_set_xalign(GTK_LABEL(about_label),0);
    gtk_style_context_add_class(gtk_widget_get_style_context(about_label),"page-title");
    gtk_label_set_selectable(GTK_LABEL(about_label),TRUE);
    gtk_box_pack_start(GTK_BOX(view),about_label,FALSE,FALSE,2);
    gtk_box_pack_start(GTK_BOX(view),notification_label(T("在手机的「更多」中检查更新。")),FALSE,FALSE,0);
    fact_row(view,T("桌面"),"xdesx-wm · xdesx-panel");
    g_object_set_data(G_OBJECT(s),"render-size",fact_row(view,T("渲染尺寸"),""));
    GtkWidget *credits=gtk_expander_new(T("开源项目致谢"));
    gtk_box_pack_start(GTK_BOX(view),credits,FALSE,FALSE,4);
    gchar *projects=NULL;
    if(g_file_get_contents("share/xdesx/credits.txt",&projects,NULL,NULL)){
        GtkWidget *label=notification_label(projects);
        gtk_label_set_ellipsize(GTK_LABEL(label),PANGO_ELLIPSIZE_NONE);
        gtk_label_set_selectable(GTK_LABEL(label),TRUE);
        gtk_container_add(GTK_CONTAINER(credits),label);
        g_free(projects);
    }
    linux_heading(about_page,T("诊断与恢复"));
    view=settings_card(about_page);
    b=gtk_button_new_with_label(T("恢复外屏原生分辨率和 1× 界面"));
    g_object_set_data(G_OBJECT(b),"action","recover");g_signal_connect(b,"clicked",G_CALLBACK(selected),NULL);
    gtk_widget_set_halign(b,GTK_ALIGN_START);gtk_box_pack_start(GTK_BOX(view),b,FALSE,FALSE,0);
    if(!g_strcmp0(g_getenv("XDESX_WM_MODE"),"layers"))wm_settings(settings_card(about_page));
    gtk_widget_show_all(body);
    update_setting_values(p);
}
static void settings_closed(GtkWidget *w,Panel *p) { p->settings=NULL;p->stack=NULL;p->ubuntu_status=NULL;p->ubuntu_action=NULL; }
static void settings_open(GtkWidget *unused,Panel *p) {
    if(!p->settings) {
        p->settings=gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(p->settings),T("全局设置"));
        gtk_window_set_wmclass(GTK_WINDOW(p->settings),"xdesx-settings","XdesxSettings");
        gtk_window_set_icon_from_file(GTK_WINDOW(p->settings),settings_icon_path(p),NULL);
        gtk_widget_set_name(p->settings,"xdesx-settings");
        gtk_window_set_default_size(GTK_WINDOW(p->settings),MIN(wnck_screen_get_width(p->screen)-24,920*p->scale/100),MIN(wnck_screen_get_height(p->screen)-64,670*p->scale/100));
        g_signal_connect(p->settings,"destroy",G_CALLBACK(settings_closed),p);
        settings_contents(p);
    }
    gtk_widget_show(p->settings);gtk_window_present(GTK_WINDOW(p->settings));
}
