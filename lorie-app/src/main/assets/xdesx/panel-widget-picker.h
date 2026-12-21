/* Desktop picker. Query metadata only while open, and decode one thumbnail at
 * a time for the selected application. No widget content is saved on disk. */
typedef struct {
    gchar *token,*package,*title,*app,*icon;
    int id,x,y,xmin,xmax,ymin,ymax;
    GtkWidget *image,*width,*height;
} WidgetChoice;
typedef struct {
    Panel *p;
    GtkWidget *window,*search,*added,*apps,*cards,*message,*scroll;
    GPtrArray *choices;
    guint watch,timeout;
    GByteArray *data;
    WidgetChoice *loading;
    gboolean catalog,updating;
    int target,installed;
    char *selection;
} WidgetPicker;

static void choice_free(gpointer data) {
    WidgetChoice *c=data;
    g_free(c->token);g_free(c->package);g_free(c->title);g_free(c->app);g_free(c->icon);g_free(c);
}
static void picker_stop(WidgetPicker *v) {
    if(v->watch)g_source_remove(v->watch);
    if(v->timeout)g_source_remove(v->timeout);
    v->watch=v->timeout=0;
    v->loading=NULL;
    g_byte_array_set_size(v->data,0);
}
static void picker_destroy(GtkWidget *w,WidgetPicker *v) {
    picker_stop(v);
    v->p->picker=NULL;
    g_byte_array_unref(v->data);
    g_ptr_array_unref(v->choices);
    g_free(v->selection);
    g_free(v);
}
static void picker_message(WidgetPicker *v,const char *s) {
    gtk_label_set_text(GTK_LABEL(v->message),s);
    gtk_widget_set_visible(v->message,*s!=0);
}
static gboolean picker_read(GIOChannel *,GIOCondition,gpointer);
static void picker_next(WidgetPicker *);
static gboolean picker_timeout(gpointer data) {
    WidgetPicker *v=data;
    v->timeout=0;
    gboolean catalog=v->catalog;
    if(v->loading)v->loading->image=NULL;
    picker_stop(v);
    if(!catalog)picker_next(v);
    if(catalog)picker_message(v,T("无法加载小组件，请重试。"));
    return G_SOURCE_REMOVE;
}
static gboolean picker_request(WidgetPicker *v,WidgetChoice *c) {
    picker_stop(v);
    v->catalog=c==NULL;
    v->loading=c;
    int fd=menu_connect_flags(SOCK_NONBLOCK);
    if(fd<0)return FALSE;
    g_autofree char *line=c?g_strdup_printf("widgets-preview-%s\n",c->token):g_strdup("widgets-catalog\n");
    if(send(fd,line,strlen(line),MSG_NOSIGNAL)!=(ssize_t)strlen(line)){close(fd);return FALSE;}
    GIOChannel *io=g_io_channel_unix_new(fd);
    g_io_channel_set_close_on_unref(io,TRUE);
    v->watch=g_io_add_watch(io,G_IO_IN|G_IO_ERR|G_IO_HUP|G_IO_NVAL,picker_read,v);
    g_io_channel_unref(io);
    v->timeout=g_timeout_add_seconds(c?4:15,picker_timeout,v);
    return TRUE;
}
static void picker_load(WidgetPicker *v) {
    picker_message(v,T("处理中…"));
    if(!picker_request(v,NULL))picker_message(v,T("无法加载小组件，请重试。"));
}
static void picker_status(Panel *p) {
    WidgetPicker *v=p->picker;
    g_autofree char *s=NULL;
    if(!v || !g_file_get_contents("run/widgets-status",&s,NULL,NULL))return;
    if(!strcmp(s,"ok") || !strcmp(s,"screen"))picker_load(v);
    else if(!strcmp(s,"authorize"))picker_message(v,T("请在手机上完成系统授权或配置"));
    else if(!strcmp(s,"cancel"))picker_message(v,T("已取消添加"));
    else picker_message(v,T("操作失败，请刷新后重试"));
}
static void choice_action(GtkButton *button,WidgetPicker *v) {
    WidgetChoice *c=g_object_get_data(G_OBJECT(button),"choice");
    const char *verb=g_object_get_data(G_OBJECT(button),"verb");
    g_autofree char *cmd=NULL;
    if(!strcmp(verb,"remove")){
        int id=c->id;
        GtkWidget *d=gtk_message_dialog_new(GTK_WINDOW(v->window),GTK_DIALOG_DESTROY_WITH_PARENT,
            GTK_MESSAGE_QUESTION,GTK_BUTTONS_NONE,"%s",T("从桌面移除这个小组件？"));
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),"%s",c->title);
        gtk_widget_set_name(d,"xdesx-settings");
        gtk_dialog_add_buttons(GTK_DIALOG(d),T("取消"),GTK_RESPONSE_CANCEL,T("移除"),GTK_RESPONSE_ACCEPT,NULL);
        gtk_dialog_set_default_response(GTK_DIALOG(d),GTK_RESPONSE_CANCEL);
        Panel *p=v->p;
        g_object_ref_sink(d);
        gint r=run_dialog(GTK_DIALOG(d));
        gtk_widget_destroy(d);g_object_unref(d);
        if(r!=GTK_RESPONSE_ACCEPT || p->picker!=v)return;
        cmd=g_strdup_printf("widgets-remove-%d",id);
    }else if(!strcmp(verb,"size")){
        if(v->p->flags&DESK_LOCK){picker_message(v,T("请先解锁小组件位置"));return;}
        cmd=g_strdup_printf("widgets-size-%d-%d-%d",c->id,
            gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(c->width)),
            gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(c->height)));
    }else cmd=g_strdup_printf("widgets-add-%s",c->token);
    picker_message(v,action(cmd)?T("处理中…"):T("操作失败，请刷新后重试"));
}
static GtkWidget *choice_button(WidgetPicker *v,WidgetChoice *c,const char *caption,const char *verb) {
    GtkWidget *b=gtk_button_new_with_label(caption);
    g_object_set_data(G_OBJECT(b),"choice",c);
    g_object_set_data(G_OBJECT(b),"verb",(gpointer)verb);
    g_signal_connect(b,"clicked",G_CALLBACK(choice_action),v);
    return b;
}
static GtkWidget *choice_size(int n,int min,int max,const char *label) {
    GtkWidget *w=gtk_spin_button_new_with_range(min,max,1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(w),n);
    gtk_entry_set_width_chars(GTK_ENTRY(w),1);
    gtk_widget_set_sensitive(w,min<max);
    atk_object_set_name(gtk_widget_get_accessible(w),label);
    return w;
}
static GtkWidget *choice_icon(WidgetChoice *c,int size) {
    g_autoptr(GdkPixbuf) pix=c->icon?gdk_pixbuf_new_from_file_at_scale(c->icon,size,size,TRUE,NULL):NULL;
    if(!pix){
        // The Android runtime has no system icon theme. Give widget-only apps a glyph.
        cairo_surface_t *surface=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,size,size);
        cairo_t *cr=cairo_create(surface);
        cairo_scale(cr,size/24.,size/24.);
        cairo_set_source_rgb(cr,0.24,0.47,0.84);
        for(int i=0;i<4;i++)cairo_rectangle(cr,2+11*(i%2),2+11*(i/2),9,9);
        cairo_fill(cr);cairo_destroy(cr);
        pix=gdk_pixbuf_get_from_surface(surface,0,0,size,size);
        cairo_surface_destroy(surface);
    }
    return gtk_image_new_from_pixbuf(pix);
}
static GtkWidget *picker_label(const char *text) {
    GtkWidget *w=gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(w),0);
    gtk_label_set_ellipsize(GTK_LABEL(w),PANGO_ELLIPSIZE_END);
    gtk_widget_set_tooltip_text(w,text);
    return w;
}
static void picker_card(WidgetPicker *v,WidgetChoice *c) {
    GtkWidget *card=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);
    notify_style(card,"widget-card");
    GtkWidget *title=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
    g_autofree char *size=g_strdup_printf("%d × %d",c->x,c->y);
    gtk_box_pack_start(GTK_BOX(title),picker_label(c->title),TRUE,TRUE,0);
    if(c->id)gtk_box_pack_start(GTK_BOX(title),gtk_label_new(T("已在桌面")),FALSE,FALSE,0);
    gtk_box_pack_end(GTK_BOX(title),gtk_label_new(size),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(card),title,FALSE,FALSE,0);
    c->image=choice_icon(c,48);
    gtk_widget_set_size_request(c->image,-1,96);
    gtk_box_pack_start(GTK_BOX(card),c->image,FALSE,FALSE,0);
    // Already hosted tiles have an exact preview. Never request the provider
    // image or capture a screen to show those.
    WidgetBoard *board=v->p->board;
    if(c->id && board)for(int i=0;i<board->count;i++){
        AndroidTile *tile=&board->items[i];
        if(tile->id!=c->id)continue;
        int w=cairo_image_surface_get_width(tile->image),h=cairo_image_surface_get_height(tile->image);
        double k=MIN(240./w,126./h);
        int width=MAX(1,lround(w*k)),height=MAX(1,lround(h*k));
        cairo_surface_t *thumb=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,width,height);
        cairo_t *cr=cairo_create(thumb);
        cairo_scale(cr,k,k);
        cairo_set_source_surface(cr,tile->image,0,0);
        cairo_paint(cr);cairo_destroy(cr);
        gtk_image_set_from_surface(GTK_IMAGE(c->image),thumb);
        cairo_surface_destroy(thumb);
        c->image=NULL;
        break;
    }
    GtkWidget *buttons=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
    if(c->id){
        if(c->xmin!=c->xmax || c->ymin!=c->ymax){
            GtkWidget *line=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,5);
            c->width=choice_size(c->x,c->xmin,c->xmax,T("宽度"));
            c->height=choice_size(c->y,c->ymin,c->ymax,T("高度"));
            gtk_box_pack_start(GTK_BOX(line),c->width,FALSE,FALSE,0);
            gtk_box_pack_start(GTK_BOX(line),gtk_label_new("×"),FALSE,FALSE,0);
            gtk_box_pack_start(GTK_BOX(line),c->height,FALSE,FALSE,0);
            gtk_box_pack_start(GTK_BOX(card),line,FALSE,FALSE,0);
            gtk_box_pack_start(GTK_BOX(buttons),choice_button(v,c,T("调整大小"),"size"),FALSE,FALSE,0);
        }else if(strcmp(c->token,"-"))
            gtk_box_pack_start(GTK_BOX(buttons),picker_label(T("固定尺寸")),TRUE,TRUE,0);
        gtk_box_pack_end(GTK_BOX(buttons),choice_button(v,c,T("移除"),"remove"),FALSE,FALSE,0);
    }else{
        GtkWidget *add=choice_button(v,c,v->installed>=12?T("已达上限"):T("添加到桌面"),"add");
        gtk_widget_set_sensitive(add,v->installed<12);
        notify_style(add,"chosen");
        gtk_box_pack_end(GTK_BOX(buttons),add,FALSE,FALSE,0);
    }
    gtk_box_pack_start(GTK_BOX(card),buttons,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(v->cards),card,FALSE,FALSE,0);
}
static void picker_next(WidgetPicker *v) {
    for(guint i=0;i<v->choices->len;i++){
        WidgetChoice *c=g_ptr_array_index(v->choices,i);
        if(c->image && strcmp(c->token,"-")){
            if(picker_request(v,c))return;
            c->image=NULL;
            v->loading=NULL;
        }
    }
}
static void picker_clear(GtkWidget *box) {
    GList *children=gtk_container_get_children(GTK_CONTAINER(box));
    for(GList *i=children;i;i=i->next)gtk_widget_destroy(i->data);
    g_list_free(children);
}
static gboolean choice_matches(WidgetPicker *v,WidgetChoice *c) {
    if(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(v->added)) && !c->id)return FALSE;
    const char *text=gtk_entry_get_text(GTK_ENTRY(v->search));
    if(!*text)return TRUE;
    g_autofree char *query=g_utf8_casefold(text,-1);
    g_autofree char *haystack=g_strjoin(" ",c->app,c->title,c->package,NULL);
    g_autofree char *fold=g_utf8_casefold(haystack,-1);
    return strstr(fold,query)!=NULL;
}
static void picker_select(GtkListBox *box,GtkListBoxRow *row,WidgetPicker *v) {
    if(v->updating || !row || (v->catalog && v->watch))return;
    picker_stop(v);
    picker_clear(v->cards);
    g_free(v->selection);
    v->selection=g_strdup(g_object_get_data(G_OBJECT(row),"package"));
    for(guint i=0;i<v->choices->len;i++){
        WidgetChoice *c=g_ptr_array_index(v->choices,i);
        c->image=NULL;
        if(!strcmp(v->selection,c->package) && choice_matches(v,c)
            && (!v->target || c->id==v->target))picker_card(v,c);
    }
    v->target=0;
    gtk_widget_show_all(v->cards);
    gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(v->scroll)),0);
    picker_next(v);
}
static gint choice_order(gconstpointer a,gconstpointer b){
    WidgetChoice *x=*(WidgetChoice **)a,*y=*(WidgetChoice **)b;
    int result=g_utf8_collate(x->app,y->app);
    if(!result)result=strcmp(x->package,y->package);
    if(!result)result=y->id-x->id;
    return result?result:g_utf8_collate(x->title,y->title);
}
static void picker_filter(GtkWidget *unused,WidgetPicker *v) {
    if(v->catalog && v->watch)return;
    v->updating=TRUE;
    picker_stop(v);picker_clear(v->apps);picker_clear(v->cards);
    GtkListBoxRow *active=NULL;
    const char *last=NULL;
    for(guint i=0;i<v->choices->len;i++){
        WidgetChoice *c=g_ptr_array_index(v->choices,i);
        if(!g_strcmp0(last,c->package) || !choice_matches(v,c))continue;
        last=c->package;
        GtkWidget *line=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
        gtk_box_pack_start(GTK_BOX(line),choice_icon(c,MAX(20,26*v->p->scale/100)),FALSE,FALSE,0);
        gtk_box_pack_start(GTK_BOX(line),picker_label(c->app),TRUE,TRUE,0);
        guint count=0;
        for(guint k=i;k<v->choices->len;k++){
            WidgetChoice *next=g_ptr_array_index(v->choices,k);
            if(strcmp(c->package,next->package))break;
            if(choice_matches(v,next))count++;
        }
        g_autofree char *number=g_strdup_printf("%u",count);
        gtk_box_pack_end(GTK_BOX(line),gtk_label_new(number),FALSE,FALSE,0);
        GtkWidget *row=gtk_list_box_row_new();
        gtk_container_add(GTK_CONTAINER(row),line);
        g_object_set_data(G_OBJECT(row),"package",c->package);
        gtk_container_add(GTK_CONTAINER(v->apps),row);
        if(!g_strcmp0(v->selection,c->package))active=GTK_LIST_BOX_ROW(row);
    }
    v->updating=FALSE;
    gtk_widget_show_all(v->apps);
    g_autofree char *added=g_strdup_printf("%s (%d)",T("已在桌面"),v->installed);
    gtk_button_set_label(GTK_BUTTON(v->added),added);
    if(!active)active=gtk_list_box_get_row_at_index(GTK_LIST_BOX(v->apps),0);
    if(active)gtk_list_box_select_row(GTK_LIST_BOX(v->apps),active);
    picker_message(v,active?"":T("未找到小组件"));
}
static void picker_parse(WidgetPicker *v,const char *text) {
    if(!g_str_has_prefix(text,"v1\n") || !g_utf8_validate(text,-1,NULL)){
        picker_message(v,T("无法加载小组件，请重试。"));return;
    }
    g_autofree char *apps=NULL;
    g_file_get_contents("run/apps.tsv",&apps,NULL,NULL);
    g_auto(GStrv) names=g_strsplit(apps?apps:"","\n",-1);
    g_auto(GStrv) rows=g_strsplit(text+3,"\n",-1);
    v->installed=0;
    picker_clear(v->cards);
    v->updating=TRUE;picker_clear(v->apps);v->updating=FALSE;
    g_ptr_array_set_size(v->choices,0);
    gboolean matched=FALSE;
    for(char **line=rows;*line;line++){
        g_auto(GStrv) f=g_strsplit(*line,"\t",11);
        if(g_strv_length(f)!=10 || (strcmp(f[1],"-") && (strlen(f[1])!=32 || strspn(f[1],"1234567890abcdef")!=32)))continue;
        WidgetChoice *c=g_new0(WidgetChoice,1);
        c->id=atoi(f[0]);c->token=g_strdup(f[1]);c->package=g_strdup(f[2]);c->title=g_strdup(f[3]);
        c->x=atoi(f[4]);c->y=atoi(f[5]);c->xmin=atoi(f[6]);c->xmax=atoi(f[7]);c->ymin=atoi(f[8]);c->ymax=atoi(f[9]);
        if(c->xmin<1||c->xmin>c->x||c->x>c->xmax||c->xmax>6||
           c->ymin<1||c->ymin>c->y||c->y>c->ymax||c->ymax>6){choice_free(c);continue;}
        if(c->id)v->installed++;
        for(char **i=names;*i;i++){
            const char *component=strrchr(*i,'\t');
            if(!component || !g_str_has_prefix(component+1,c->package) || component[1+strlen(c->package)]!='/')continue;
            g_auto(GStrv) app=g_strsplit(*i,"\t",5);
            if(g_strv_length(app)!=5 || strcmp(app[3],"android") || strchr(app[4],'@'))continue;
            c->app=g_strdup(app[1]);
            if(g_path_is_absolute(app[2]))c->icon=g_strdup(app[2]);
            break;
        }
        if(!c->app){
            for(guint i=0;i<v->choices->len;i++){
                WidgetChoice *other=g_ptr_array_index(v->choices,i);
                if(!strcmp(c->package,other->package)){c->app=g_strdup(other->app);break;}
            }
            if(!c->app)c->app=g_strdup(c->title);
        }
        if(v->target && c->id==v->target){
            matched=TRUE;
            g_free(v->selection);v->selection=g_strdup(c->package);
        }
        g_ptr_array_add(v->choices,c);
    }
    if(!matched)v->target=0;
    g_ptr_array_sort(v->choices,choice_order);
    picker_filter(NULL,v);
}
static gboolean picker_read(GIOChannel *io,GIOCondition condition,gpointer data) {
    WidgetPicker *v=data;
    int fd=g_io_channel_unix_get_fd(io);
    guint8 buf[16384];
    for(;;){
        int n=recv(fd,buf,sizeof buf,MSG_DONTWAIT);
        if(n<0 && errno==EINTR)continue;
        if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK) && !(condition&(G_IO_HUP|G_IO_ERR|G_IO_NVAL)))return G_SOURCE_CONTINUE;
        if(n<=0)break;
        if(v->data->len+n>1024*1024){g_byte_array_set_size(v->data,0);break;}
        g_byte_array_append(v->data,buf,n);
    }
    v->watch=0;
    if(v->timeout)g_source_remove(v->timeout);
    v->timeout=0;
    if(v->catalog){
        g_byte_array_append(v->data,(guint8*)"",1);
        picker_parse(v,(char*)v->data->data);
    }else if(v->loading){
        GtkWidget *image=v->loading->image;
        if(image && v->data->len){
            g_autoptr(GInputStream) in=g_memory_input_stream_new_from_data(v->data->data,v->data->len,NULL);
            g_autoptr(GdkPixbuf) pix=gdk_pixbuf_new_from_stream_at_scale(in,240,126,TRUE,NULL,NULL);
            if(pix)gtk_image_set_from_pixbuf(GTK_IMAGE(image),pix);
        }
        v->loading->image=NULL;
        picker_next(v);
    }
    return G_SOURCE_REMOVE;
}
static gboolean picker_key(GtkWidget *w,GdkEventKey *key,WidgetPicker *v) {
    if(key->keyval==GDK_KEY_Escape){
        if(*gtk_entry_get_text(GTK_ENTRY(v->search))) gtk_entry_set_text(GTK_ENTRY(v->search),"");
        else gtk_widget_destroy(w);
        return TRUE;
    }
    if((key->state&(GDK_CONTROL_MASK|GDK_META_MASK)) && gdk_keyval_to_lower(key->keyval)==GDK_KEY_f){
        gtk_widget_grab_focus(v->search);
        gtk_editable_select_region(GTK_EDITABLE(v->search),0,-1);
        return TRUE;
    }
    return FALSE;
}
static void arrange_widgets(GtkButton *button,Panel *p){
    WidgetBoard *b=p->board;
    if(!b || !b->count || (p->flags&DESK_LOCK))return;
    gboolean ok=TRUE;
    for(int i=0;i<b->count;i++){
        AndroidTile *t=&b->items[i];
        char path[64];
        g_snprintf(path,sizeof path,"config/widget-%d",t->id);
        if(unlink(path)!=0 && errno!=ENOENT){ok=FALSE;continue;}
        t->preferred_x=G_MAXINT;t->preferred_y=0;
    }
    widgets_layout(p);
    if(!ok && p->picker)picker_message(p->picker,T("操作失败，请刷新后重试"));
}
static void picker_open(Panel *p,int target) {
    if(p->launcher)gtk_widget_hide(p->launcher);
    WidgetPicker *v=p->picker;
    if(!v){
        v=p->picker=g_new0(WidgetPicker,1);
        v->p=p;
        v->choices=g_ptr_array_new_with_free_func(choice_free);
        v->data=g_byte_array_new();
        v->window=gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(v->window),T("桌面小组件"));
        gtk_window_set_wmclass(GTK_WINDOW(v->window),"xdesx-widgets","XdesxWidgets");
        gtk_widget_set_name(v->window,"xdesx-settings");
        GdkRectangle area=dock_geometry();
        gtk_window_set_default_size(GTK_WINDOW(v->window),MIN(area.width-24,760*p->scale/100),MIN(area.height-64,590*p->scale/100));
        GtkWidget *root=gtk_box_new(GTK_ORIENTATION_VERTICAL,10);
        gtk_container_set_border_width(GTK_CONTAINER(root),12);
        gtk_container_add(GTK_CONTAINER(v->window),root);
        GtkWidget *bar=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
        v->search=gtk_search_entry_new();
        gtk_entry_set_placeholder_text(GTK_ENTRY(v->search),T("搜索应用或小组件"));
        gtk_box_pack_start(GTK_BOX(bar),v->search,TRUE,TRUE,0);
        v->added=gtk_toggle_button_new_with_label(T("已在桌面"));
        gtk_box_pack_start(GTK_BOX(bar),v->added,FALSE,FALSE,0);
        g_signal_connect(v->added,"toggled",G_CALLBACK(picker_filter),v);
        GtkWidget *refresh=gtk_button_new_with_label(T("刷新"));
        gtk_box_pack_end(GTK_BOX(bar),refresh,FALSE,FALSE,0);
        gtk_box_pack_start(GTK_BOX(root),bar,FALSE,FALSE,0);
        v->message=notification_label("");
        gtk_box_pack_start(GTK_BOX(root),v->message,FALSE,FALSE,0);
        GtkWidget *content=gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_box_pack_start(GTK_BOX(root),content,TRUE,TRUE,0);
        GtkWidget *left=gtk_scrolled_window_new(NULL,NULL);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(left),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
        v->apps=gtk_list_box_new();
        gtk_widget_set_name(v->apps,"settings-nav");
        gtk_list_box_set_selection_mode(GTK_LIST_BOX(v->apps),GTK_SELECTION_SINGLE);
        gtk_container_add(GTK_CONTAINER(left),v->apps);
        gtk_paned_pack1(GTK_PANED(content),left,FALSE,TRUE);
        gtk_paned_set_position(GTK_PANED(content),MIN(area.width/3,224*p->scale/100));
        v->scroll=gtk_scrolled_window_new(NULL,NULL);
        v->cards=gtk_box_new(GTK_ORIENTATION_VERTICAL,10);
        gtk_container_set_border_width(GTK_CONTAINER(v->cards),8);
        gtk_container_add(GTK_CONTAINER(v->scroll),v->cards);
        gtk_paned_pack2(GTK_PANED(content),v->scroll,TRUE,TRUE);
        GtkWidget *foot=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
        GtkWidget *lock=ui_toggle(p,T("锁定小组件位置"),DESK_LOCK);
        GtkWidget *reset=gtk_button_new_with_label(T("还原小组件位置"));
        g_signal_connect(reset,"clicked",G_CALLBACK(arrange_widgets),p);
        g_object_bind_property(g_object_get_data(G_OBJECT(lock),"switch"),"active",reset,"sensitive",G_BINDING_INVERT_BOOLEAN|G_BINDING_SYNC_CREATE);
        gtk_box_pack_start(GTK_BOX(foot),lock,FALSE,FALSE,0);
        gtk_box_pack_end(GTK_BOX(foot),reset,FALSE,FALSE,0);
        gtk_box_pack_start(GTK_BOX(root),foot,FALSE,FALSE,0);
        g_signal_connect(v->window,"key-press-event",G_CALLBACK(picker_key),v);
        g_signal_connect(v->window,"destroy",G_CALLBACK(picker_destroy),v);
        g_signal_connect(v->apps,"row-selected",G_CALLBACK(picker_select),v);
        g_signal_connect(v->search,"search-changed",G_CALLBACK(picker_filter),v);
        g_signal_connect_swapped(refresh,"clicked",G_CALLBACK(picker_load),v);
        gtk_widget_show_all(v->window);
    }
    gtk_entry_set_text(GTK_ENTRY(v->search),"");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(v->added),target!=0);
    v->target=target;
    picker_load(v);
    gtk_window_present(GTK_WINDOW(v->window));
}
static void widget_manager(GtkWidget *button,Panel *p){picker_open(p,0);}
static GtkWidget *widget_button(Panel *p,const char *title){
    GtkWidget *b=gtk_button_new_with_label(title);
    g_signal_connect(b,"clicked",G_CALLBACK(widget_manager),p);
    return b;
}
