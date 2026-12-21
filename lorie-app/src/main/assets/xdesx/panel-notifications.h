#include <errno.h>

typedef struct { int access,ready,names,unread,version; } NotifyState;
static NotifyState notify_state(void) {
    g_autofree char *data=NULL;
    NotifyState s;
    if(g_file_get_contents("run/notify-state",&data,NULL,NULL) &&
       sscanf(data,"%d %d %d %d %d",&s.access,&s.ready,&s.names,&s.unread,&s.version)==5 &&
       (!s.ready || s.access)) return s;
    return (NotifyState){.names=1};
}
static void notification_command(GtkWidget *button,gpointer unused){
    action(g_object_get_data(G_OBJECT(button),"notify-action"));
}
static GtkWidget *notify_button(const char *label,const char *op){
    GtkWidget *b=gtk_button_new_with_label(label);
    g_object_set_data_full(G_OBJECT(b),"notify-action",g_strdup(op),g_free);
    g_signal_connect(b,"clicked",G_CALLBACK(notification_command),NULL);return b;
}
static GtkWidget *notification_label(const char *text){
    GtkWidget *v=gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(v),0);gtk_label_set_line_wrap(GTK_LABEL(v),TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(v),PANGO_WRAP_WORD_CHAR);return v;
}
typedef struct NotifyPage NotifyPage;
typedef struct NotifyGroup NotifyGroup;
typedef struct {
    NotifyGroup *group;
    GtkWidget *box,*open,*title,*text,*time,*dot,*remove;
    gchar *id;
    gint64 timestamp;
    guint generation;
    gboolean seen,opening,clearable,read_sent;
} NotifyRow;
struct NotifyGroup {
    NotifyPage *page;
    gchar *id,*icon_path;
    GtkWidget *box,*toggle,*name,*amount,*icon,*fallback,*arrow,*rows,*read,*clear;
    GHashTable *by_id;
    guint generation,count,unread,clearable;
    gboolean expanded;
};
struct NotifyPage {
    Panel *panel;
    GtkWidget *window,*items,*scroll,*status,*access,*clear,*confirm,*read_all,*total;
    GHashTable *groups;
    GPtrArray *confirmation;
    guint generation,visible_timer,restore_timer;
    gboolean closing;
    NotifyState state;
    guint read_watch,deadline;
    GString *incoming;
    gchar *anchor_group,*anchor_row;
    double anchor_offset,old_scroll;
};

static void notify_style(GtkWidget *widget,const char *name) {
    gtk_style_context_add_class(gtk_widget_get_style_context(widget),name);
}
static void notify_label_text(GtkWidget *widget,const char *text) {
    if(g_strcmp0(gtk_label_get_text(GTK_LABEL(widget)),text)) gtk_label_set_text(GTK_LABEL(widget),text);
}
static GtkWidget *notify_inline(const char *mark,const char *label,GCallback callback,gpointer data) {
    GtkWidget *button=gtk_button_new_with_label(mark);
    gtk_widget_set_tooltip_text(button,label);
    atk_object_set_name(gtk_widget_get_accessible(button),label);
    g_signal_connect(button,"clicked",callback,data);
    return button;
}
static void notify_position(GtkWidget *box,GtkWidget *widget,int position) {
    int old=-1;
    gtk_container_child_get(GTK_CONTAINER(box),widget,"position",&old,NULL);
    if(old!=position) gtk_box_reorder_child(GTK_BOX(box),widget,position);
}
static gboolean notify_row_action(const char *verb,const char *id) {
    char *op=g_strconcat("notify-",verb,"-",id,NULL);
    gboolean sent=action(op);g_free(op);return sent;
}
static void notify_read_row(NotifyRow *row) {
    if(!row->seen && !row->read_sent) row->read_sent=notify_row_action("read",row->id);
}
static gboolean notify_in_view(NotifyPage *v,GtkWidget *widget,int *y) {
    if(!gtk_widget_get_mapped(widget) || !gtk_widget_translate_coordinates(widget,v->items,0,0,NULL,y)) return FALSE;
    GtkAdjustment *a=gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(v->scroll));
    double top=gtk_adjustment_get_value(a), extent=gtk_adjustment_get_page_size(a);
    int h=gtk_widget_get_allocated_height(widget);
    return MIN(*y+h,top+extent)-MAX(*y,top)>=MIN(h,12);
}
static gboolean notify_read_visible(gpointer data) {
    NotifyPage *v=data;v->visible_timer=0;
    if(v->closing || !gtk_widget_get_mapped(v->window) || v->restore_timer) return G_SOURCE_REMOVE;
    GHashTableIter groups,rows;gpointer g,r;
    g_hash_table_iter_init(&groups,v->groups);
    while(g_hash_table_iter_next(&groups,NULL,&g)) {
        g_hash_table_iter_init(&rows,((NotifyGroup*)g)->by_id);
        while(g_hash_table_iter_next(&rows,NULL,&r)) {
            NotifyRow *row=r;int y;
            if(!row->seen && !row->read_sent && notify_in_view(v,row->title,&y)) notify_read_row(row);
        }
    }
    return G_SOURCE_REMOVE;
}
static void notify_schedule(NotifyPage *v) {
    if(v->closing)return;
    if(v->visible_timer)g_source_remove(v->visible_timer);
    v->visible_timer=g_timeout_add(180,notify_read_visible,v);
}
static void notify_scrolled(GtkAdjustment *a,NotifyPage *v) {notify_schedule(v);}
static void notify_mapped(GtkWidget *w,NotifyPage *v) {notify_schedule(v);}

static void notify_capture_anchor(NotifyPage *v) {
    if(v->restore_timer || !gtk_widget_get_mapped(v->window))return;
    GtkAdjustment *a=gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(v->scroll));
    v->old_scroll=gtk_adjustment_get_value(a);
    g_clear_pointer(&v->anchor_group,g_free);g_clear_pointer(&v->anchor_row,g_free);
    if(v->old_scroll<1)return; // At the top the newest group should appear immediately.
    int best=G_MAXINT;
    GHashTableIter groups,rows;gpointer g,r;
    g_hash_table_iter_init(&groups,v->groups);
    while(g_hash_table_iter_next(&groups,NULL,&g)) {
        NotifyGroup *group=g;
        g_hash_table_iter_init(&rows,group->by_id);
        while(g_hash_table_iter_next(&rows,NULL,&r)) {
            NotifyRow *row=r;int y;
            if(notify_in_view(v,row->box,&y) && y<best) {
                best=y;v->anchor_offset=y-v->old_scroll;
                g_free(v->anchor_group);v->anchor_group=g_strdup(group->id);
                g_free(v->anchor_row);v->anchor_row=g_strdup(row->id);
            }
        }
    }
}
static gboolean notify_restore(gpointer data) {
    NotifyPage *v=data;v->restore_timer=0;
    if(v->anchor_group) {
        NotifyGroup *group=g_hash_table_lookup(v->groups,v->anchor_group);
        NotifyRow *row=group?g_hash_table_lookup(group->by_id,v->anchor_row):NULL;
        int y;
        GtkAdjustment *a=gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(v->scroll));
        if(row && gtk_widget_get_mapped(row->box) && gtk_widget_translate_coordinates(row->box,v->items,0,0,NULL,&y))
            gtk_adjustment_set_value(a,y-v->anchor_offset);
    }
    notify_schedule(v);return G_SOURCE_REMOVE;
}
static gboolean notify_wheel(GtkWidget *w,GdkEventScroll *e,NotifyPage *v) {
    if(v->restore_timer){g_source_remove(v->restore_timer);v->restore_timer=0;}
    return FALSE;
}

static void notify_open(GtkWidget *button,NotifyRow *r) {
    if(r->opening && notify_row_action("open",r->id)) gtk_widget_hide(r->group->page->window);
}
static void notify_remove(GtkWidget *button,NotifyRow *r) {
    if(r->clearable)notify_row_action("dismiss",r->id);
}
static void notify_row_free(gpointer data){NotifyRow *r=data;g_free(r->id);g_free(r);}
static NotifyRow *notify_make_row(NotifyGroup *g,const char *id) {
    NotifyRow *r=g_new0(NotifyRow,1);r->group=g;r->id=g_strdup(id);
    r->box=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,2);notify_style(r->box,"notify-row");
    r->open=gtk_button_new();notify_style(r->open,"notify-body");
    GtkWidget *body=gtk_box_new(GTK_ORIENTATION_VERTICAL,3),*line=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,5);
    r->title=notification_label("");notify_style(r->title,"card-title");
    gtk_label_set_lines(GTK_LABEL(r->title),2);gtk_label_set_ellipsize(GTK_LABEL(r->title),PANGO_ELLIPSIZE_END);
    r->dot=gtk_label_new("●");notify_style(r->dot,"notify-dot");
    r->time=gtk_label_new("");notify_style(r->time,"notify-time");
    gtk_box_pack_start(GTK_BOX(line),r->dot,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(line),r->title,TRUE,TRUE,0);
    gtk_box_pack_end(GTK_BOX(line),r->time,FALSE,FALSE,0);
    r->text=notification_label("");gtk_label_set_lines(GTK_LABEL(r->text),3);
    gtk_label_set_ellipsize(GTK_LABEL(r->text),PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(body),line,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(body),r->text,FALSE,FALSE,0);
    gtk_container_add(GTK_CONTAINER(r->open),body);
    g_signal_connect(r->open,"clicked",G_CALLBACK(notify_open),r);
    r->remove=notify_inline("×",T("清除此通知"),G_CALLBACK(notify_remove),r);
    gtk_widget_set_valign(r->remove,GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(r->box),r->open,TRUE,TRUE,0);
    gtk_box_pack_end(GTK_BOX(r->box),r->remove,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(g->rows),r->box,FALSE,FALSE,0);
    g_hash_table_insert(g->by_id,r->id,r);
    g_object_set_data_full(G_OBJECT(r->box),"notify-row",r,notify_row_free);
    gtk_widget_show_all(r->box);
    gtk_widget_set_no_show_all(r->box,TRUE);gtk_widget_set_no_show_all(r->dot,TRUE);
    gtk_widget_set_no_show_all(r->text,TRUE);gtk_widget_set_no_show_all(r->remove,TRUE);
    return r;
}
static void notify_time(NotifyRow *r,const char *millis) {
    gint64 ms=g_ascii_strtoll(millis,NULL,10);if(r->timestamp==ms)return;r->timestamp=ms;
    GDateTime *time=ms>0?g_date_time_new_from_unix_local(ms/1000):NULL;
    gchar *short_time=NULL,*long_time=NULL;
    if(time) {
        GDateTime *now=g_date_time_new_now_local();
        gboolean today=g_date_time_get_year(time)==g_date_time_get_year(now) &&
                g_date_time_get_day_of_year(time)==g_date_time_get_day_of_year(now);
        short_time=g_date_time_format(time,today?"%H:%M":"%m-%d %H:%M");
        long_time=g_date_time_format(time,"%F %T");
        g_date_time_unref(now);g_date_time_unref(time);
    }
    notify_label_text(r->time,short_time?short_time:"");
    gtk_widget_set_tooltip_text(r->time,long_time);
    g_free(short_time);g_free(long_time);
}
static void notify_group_action(NotifyGroup *g,gboolean clear) {
    GHashTableIter it;gpointer value;g_hash_table_iter_init(&it,g->by_id);
    while(g_hash_table_iter_next(&it,NULL,&value)){
        NotifyRow *r=value;
        if(!clear)notify_read_row(r);
        else if(r->clearable)notify_row_action("dismiss",r->id);
    }
}
static void notify_read_group(GtkWidget *w,NotifyGroup *g){notify_group_action(g,FALSE);}
static void notify_clear_group(GtkWidget *w,NotifyGroup *g){notify_group_action(g,TRUE);}
static void notify_group_view(NotifyGroup *g) {
    GList *rows=gtk_container_get_children(GTK_CONTAINER(g->rows));
    for(GList *l=rows;l;l=l->next)gtk_widget_set_visible(l->data,l==rows || g->expanded);
    g_list_free(rows);
    gchar *count=g_strdup_printf("%u",g->count);notify_label_text(g->amount,count);g_free(count);
    notify_label_text(g->arrow,g->expanded?"▴":"▾");
    gtk_widget_set_visible(g->arrow,g->count>1);
    gtk_widget_set_sensitive(g->toggle,g->count>1);
    gtk_widget_set_visible(g->read,g->unread>0);
    gtk_widget_set_visible(g->clear,g->count>1 && g->clearable>0);
    atk_object_set_description(gtk_widget_get_accessible(g->toggle),
            g->expanded?T("折叠通知组"):T("展开通知组"));
}
static void notify_expand(GtkWidget *button,NotifyGroup *g) {
    if(g->count<2)return;
    g->expanded=!g->expanded;
    if(g->expanded)g_hash_table_add(g->page->panel->notify_expanded,g_strdup(g->id));
    else g_hash_table_remove(g->page->panel->notify_expanded,g->id);
    notify_group_view(g);notify_schedule(g->page);
}
static void notify_group_free(gpointer data) {
    NotifyGroup *g=data;g_hash_table_unref(g->by_id);g_free(g->icon_path);g_free(g->id);g_free(g);
}
static NotifyGroup *notify_make_group(NotifyPage *v,const char *id) {
    NotifyGroup *g=g_new0(NotifyGroup,1);g->page=v;g->id=g_strdup(id);
    g->expanded=g_hash_table_contains(v->panel->notify_expanded,id);
    g->by_id=g_hash_table_new(g_str_hash,g_str_equal);
    g->box=gtk_box_new(GTK_ORIENTATION_VERTICAL,2);notify_style(g->box,"notify-group");
    GtkWidget *header=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,2);
    g->toggle=gtk_button_new();notify_style(g->toggle,"notify-heading");
    GtkWidget *line=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
    g->name=gtk_label_new("");gtk_label_set_xalign(GTK_LABEL(g->name),0);
    gtk_label_set_ellipsize(GTK_LABEL(g->name),PANGO_ELLIPSIZE_END);notify_style(g->name,"card-title");
    g->icon=gtk_image_new();g->fallback=gtk_label_new("");notify_style(g->fallback,"notify-avatar");
    g->amount=gtk_label_new("");notify_style(g->amount,"notify-time");g->arrow=gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(line),g->icon,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(line),g->fallback,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(line),g->name,TRUE,TRUE,0);
    gtk_box_pack_start(GTK_BOX(line),g->amount,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(line),g->arrow,FALSE,FALSE,0);
    gtk_container_add(GTK_CONTAINER(g->toggle),line);
    g_signal_connect(g->toggle,"clicked",G_CALLBACK(notify_expand),g);
    gtk_box_pack_start(GTK_BOX(header),g->toggle,TRUE,TRUE,0);
    g->read=notify_inline("✓",T("将此组标为已读"),G_CALLBACK(notify_read_group),g);
    g->clear=notify_inline("×",T("清除此组"),G_CALLBACK(notify_clear_group),g);
    gtk_box_pack_start(GTK_BOX(header),g->read,FALSE,FALSE,0);gtk_box_pack_start(GTK_BOX(header),g->clear,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(g->box),header,FALSE,FALSE,0);
    g->rows=gtk_box_new(GTK_ORIENTATION_VERTICAL,3);gtk_box_pack_start(GTK_BOX(g->box),g->rows,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(v->items),g->box,FALSE,FALSE,0);
    g_hash_table_insert(v->groups,g->id,g);
    g_object_set_data_full(G_OBJECT(g->box),"notify-group",g,notify_group_free);
    gtk_widget_show_all(g->box);
    GtkWidget *conditional[]={g->arrow,g->icon,g->fallback,g->read,g->clear};
    for(guint i=0;i<G_N_ELEMENTS(conditional);i++)gtk_widget_set_no_show_all(conditional[i],TRUE);
    return g;
}
static void notify_group_identity(NotifyGroup *g,gchar **f) {
    gchar *title=!strcmp(f[10],"1")?g_strdup_printf("%s · %s",f[1],T("分身")):g_strdup(f[1]);
    notify_label_text(g->name,title);g_free(title);
    if(g_strcmp0(g->icon_path,f[9])) {
        int size=28*g->page->panel->scale/100;
        GdkPixbuf *image=g_path_is_absolute(f[9])?gdk_pixbuf_new_from_file_at_scale(f[9],size,size,TRUE,NULL):NULL;
        gtk_image_set_from_pixbuf(GTK_IMAGE(g->icon),image);
        if(image)g_object_unref(image);
        gtk_widget_set_visible(g->icon,image!=NULL);gtk_widget_set_visible(g->fallback,image==NULL);
        g_free(g->icon_path);g->icon_path=g_strdup(f[9]);
    }
    gchar *letter=g_utf8_substring(*f[1]?f[1]:"?",0,1);
    notify_label_text(g->fallback,letter);g_free(letter);
}
static void notify_read_all(GtkWidget *b,NotifyPage *v) {
    GHashTableIter it;gpointer g;g_hash_table_iter_init(&it,v->groups);
    while(g_hash_table_iter_next(&it,NULL,&g))notify_group_action(g,FALSE);
}
static void notify_cancel_clear(GtkWidget *b,NotifyPage *v) {
    g_ptr_array_set_size(v->confirmation,0);gtk_widget_hide(v->confirm);
    if(b)gtk_widget_grab_focus(v->clear);
}
static void notify_ask_clear(GtkWidget *b,NotifyPage *v) {
    g_ptr_array_set_size(v->confirmation,0);
    GHashTableIter it,rows;gpointer g,r;g_hash_table_iter_init(&it,v->groups);
    while(g_hash_table_iter_next(&it,NULL,&g)) {
        g_hash_table_iter_init(&rows,((NotifyGroup*)g)->by_id);
        while(g_hash_table_iter_next(&rows,NULL,&r))
            if(((NotifyRow*)r)->clearable)g_ptr_array_add(v->confirmation,g_strdup(((NotifyRow*)r)->id));
    }
    if(v->confirmation->len){gtk_widget_show(v->confirm);gtk_widget_child_focus(v->confirm,GTK_DIR_TAB_FORWARD);}
}
static void notify_confirm_clear(GtkWidget *b,NotifyPage *v) {
    for(guint i=0;i<v->confirmation->len;i++)notify_row_action("dismiss",g_ptr_array_index(v->confirmation,i));
    notify_cancel_clear(b,v);
}
static void notify_set_rows(NotifyPage *v,const char *data) {
    notify_capture_anchor(v);v->generation++;
    gchar **lines=g_strsplit(data,"\n",-1);int index=0,total=0;gboolean any_unread=FALSE,any_clear=FALSE;
    for(int i=0;lines[i];i++){
        gchar **f=g_strsplit(lines[i],"\t",-1);
        if(g_strv_length(f)!=11 || !*f[0] || !g_uuid_string_is_valid(f[2])){g_strfreev(f);continue;}
        NotifyGroup *g=g_hash_table_lookup(v->groups,f[0]);
        if(!g)g=notify_make_group(v,f[0]);
        if(g->generation!=v->generation){
            g->generation=v->generation;g->count=g->unread=g->clearable=0;
            notify_position(v->items,g->box,index++);notify_group_identity(g,f);
        }
        NotifyRow *r=g_hash_table_lookup(g->by_id,f[2]);
        if(!r)r=notify_make_row(g,f[2]);
        if(r->generation==v->generation){g_strfreev(f);continue;}
        r->generation=v->generation;total++;notify_position(g->rows,r->box,g->count++);
        gboolean seen=!strcmp(f[7],"1");
        if((r->seen && !seen) || r->timestamp!=g_ascii_strtoll(f[6],NULL,10))r->read_sent=FALSE;
        r->seen=seen;r->clearable=!strcmp(f[3],"1");r->opening=!strcmp(f[8],"1");
        g->unread+=!seen;g->clearable+=r->clearable;
        any_unread|=!seen;any_clear|=r->clearable;
        if(v->state.names) f[4][0]=f[5][0]='\0';
        notify_label_text(r->title,*f[4]?f[4]:*f[5]?f[5]:T("通知"));
        notify_label_text(r->text,f[5]);gtk_widget_set_visible(r->text,*f[4] && *f[5]);
        notify_time(r,f[6]);gtk_widget_set_visible(r->dot,!seen);
        gtk_widget_set_visible(r->remove,r->clearable);
        gtk_widget_set_sensitive(r->open,r->opening);
        g_strfreev(f);
    }
    g_strfreev(lines);
    GHashTableIter groups,rows;gpointer item;
    g_hash_table_iter_init(&groups,v->groups);
    while(g_hash_table_iter_next(&groups,NULL,&item)){
        NotifyGroup *g=item;
        if(g->generation!=v->generation) {
            g_hash_table_iter_remove(&groups);gtk_widget_destroy(g->box);continue;
        }
        g_hash_table_iter_init(&rows,g->by_id);
        while(g_hash_table_iter_next(&rows,NULL,&item)){
            NotifyRow *r=item;
            if(r->generation!=v->generation){g_hash_table_iter_remove(&rows);gtk_widget_destroy(r->box);}
        }
        notify_group_view(g);
    }
    gchar *total_text=g_strdup_printf("%d",total);notify_label_text(v->total,total_text);
    gtk_widget_set_visible(v->total,total>0);g_free(total_text);
    gtk_widget_set_visible(v->clear,any_clear);gtk_widget_set_visible(v->read_all,any_unread);
    if(!any_clear)notify_cancel_clear(NULL,v);
    if(!v->restore_timer)v->restore_timer=g_timeout_add(40,notify_restore,v);
}
// One nonblocking request per popup. Removing the watch also closes its socket.
static void notify_cancel_read(NotifyPage *v) {
    g_clear_handle_id(&v->read_watch,g_source_remove);
    g_clear_handle_id(&v->deadline,g_source_remove);
    if(v->incoming){g_string_free(v->incoming,TRUE);v->incoming=NULL;}
}
static gboolean same_notifications(NotifyState a,NotifyState b) {
    return a.ready==b.ready && a.names==b.names && a.version==b.version && a.unread==b.unread;
}
static void notification_contents(NotifyPage *v,NotifyState state);
static void notify_finish_read(NotifyPage *v,gboolean success) {
    // The sender replaces notify-state atomically. Its file monitor event may
    // still be waiting behind this socket event when previews are disabled.
    NotifyState current=notify_state();
    GString *rows=g_steal_pointer(&v->incoming);
    notify_cancel_read(v);
    if(!same_notifications(current,v->state)) notification_contents(v,current);
    else {
        if(success) notify_set_rows(v,rows->str);
        notify_label_text(v->status,success?T("暂无通知"):T("暂时无法读取通知"));
        gtk_widget_set_visible(v->status,!success || !g_hash_table_size(v->groups));
    }
    if(rows)g_string_free(rows,TRUE);
}
static gboolean notify_read_timeout(gpointer data) {
    NotifyPage *v=data;
    v->deadline=0;
    notify_finish_read(v,FALSE);
    return G_SOURCE_REMOVE;
}
static gboolean notify_receive(GIOChannel *channel,GIOCondition condition,gpointer data) {
    NotifyPage *v=data;
    // Yield to GTK between chunks even when the sender is continuously writable.
    char buf[16384];
    ssize_t n=recv(g_io_channel_unix_get_fd(channel),buf,sizeof(buf),0);
    if(n>0 && v->incoming->len+n<=4*1024*1024) {
        g_string_append_len(v->incoming,buf,n);
        return G_SOURCE_CONTINUE;
    }
    if(n<0 && (errno==EINTR || errno==EAGAIN) && !(condition&(G_IO_ERR|G_IO_HUP|G_IO_NVAL)))
        return G_SOURCE_CONTINUE;
    v->read_watch=0;
    notify_finish_read(v,n==0);
    return G_SOURCE_REMOVE;
}
static void notification_contents(NotifyPage *v,NotifyState state) {
    if(!v || v->closing || ((v->panel->flags&DESK_NOTICES) && v->read_watch && same_notifications(v->state,state)))return;
    notify_cancel_read(v);
    if(!(v->panel->flags&DESK_NOTICES)){
        notify_set_rows(v,"");
        gtk_widget_hide(v->access);
        notify_label_text(v->status,T("已关闭手机通知显示"));
        gtk_widget_show(v->status);
        return;
    }
    if(!state.ready || state.names!=v->state.names || !v->state.ready)notify_set_rows(v,"");
    v->state=state;
    gtk_widget_set_visible(v->access,!state.ready);
    if(!state.ready) {
        gtk_button_set_label(GTK_BUTTON(v->access),state.access?T("重新连接通知服务"):T("在手机上授权通知访问"));
        g_object_set_data_full(G_OBJECT(v->access),"notify-action",g_strdup(state.access?"notify-rebind":"notify-access"),g_free);
        notify_label_text(v->status,T("无法读取手机通知"));
        gtk_widget_show(v->status);
        return;
    }
    const char request[]="notify-list\n";
    int fd=menu_connect_flags(SOCK_NONBLOCK);
    if(fd<0 || send(fd,request,sizeof(request)-1,MSG_NOSIGNAL)!=sizeof(request)-1) {
        if(fd>=0)close(fd);
        notify_label_text(v->status,T("暂时无法读取通知"));
        gtk_widget_show(v->status);
        return;
    }
    gtk_widget_hide(v->status);
    GIOChannel *channel=g_io_channel_unix_new(fd);
    g_io_channel_set_close_on_unref(channel,TRUE);
    v->incoming=g_string_new(NULL);
    v->read_watch=g_io_add_watch(channel,G_IO_IN|G_IO_ERR|G_IO_HUP|G_IO_NVAL,notify_receive,v);
    v->deadline=g_timeout_add(1000,notify_read_timeout,v);
    g_io_channel_unref(channel);
}
static void notification_refresh(Panel *p) {
    NotifyState state=notify_state();
    if(!!p->notify_unread!=!!state.unread)gtk_widget_queue_draw(p->bell_art);
    p->notify_unread=state.unread;p->notify_access=state.access;
    p->notify_ready=state.ready;p->notify_names=state.names;
    if(p->notification_popup)
        notification_contents(g_object_get_data(G_OBJECT(p->notification_popup),"notify-page"),state);
}
static void notify_shutdown(GtkWidget *window,NotifyPage *v){
    v->closing=TRUE;
    notify_cancel_read(v);
    if(v->visible_timer)g_source_remove(v->visible_timer);
    if(v->restore_timer)g_source_remove(v->restore_timer);
    if(v->panel->notification_popup==window)v->panel->notification_popup=NULL;
}
static void notify_page_free(gpointer data){
    NotifyPage *v=data;g_hash_table_unref(v->groups);g_ptr_array_unref(v->confirmation);
    g_free(v->anchor_group);g_free(v->anchor_row);g_free(v);
}
static gboolean bell_draw(GtkWidget *art,cairo_t *cr,Panel *p){
    status_canvas(art,cr,p);
    cairo_move_to(cr,2.8,14.4);cairo_curve_to(cr,6.5,11.5,3.4,3.2,10,3.2);
    cairo_curve_to(cr,16.6,3.2,13.5,11.5,17.2,14.4);cairo_close_path(cr);cairo_stroke(cr);
    cairo_arc(cr,10,15.1,2.1,0,G_PI);cairo_stroke(cr);
    if(p->flags&DESK_DND){
        cairo_move_to(cr,2,2);cairo_line_to(cr,18,18);cairo_stroke(cr);
    }else if((p->flags&DESK_NOTICES) && p->notify_unread){cairo_set_source_rgb(cr,.82,.23,.21);cairo_arc(cr,16,4,2.7,0,2*G_PI);cairo_fill(cr);}
    return FALSE;
}
static void size_notification_popup(Panel *p,GtkWidget *button,GtkWidget *w) {
    GtkWidget *bar=gtk_widget_get_toplevel(button);
    GdkWindow *bar_window=gtk_widget_get_window(bar);
    GdkMonitor *monitor=gdk_display_get_monitor_at_window(gtk_widget_get_display(bar),bar_window);
    GdkRectangle screen;
    gdk_monitor_get_geometry(monitor,&screen);
    int bar_y=0;
    gdk_window_get_origin(bar_window,NULL,&bar_y);
    int top=bar_y+gtk_widget_get_allocated_height(bar);
    gtk_widget_set_size_request(w,MIN(screen.width,400*p->scale/100),
                                MIN(620*p->scale/100,MAX(1,screen.y+screen.height-top)));
}
static void show_notifications(GtkWidget *button,Panel *p){
    if(p->notification_popup){gtk_widget_hide(p->notification_popup);return;}
    if(p->quick)gtk_widget_hide(p->quick);
    if(p->launcher)gtk_widget_hide(p->launcher);
    GtkWidget *w=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    p->notification_popup=w;
    gtk_widget_set_name(w,"xdesx-notifications");
    gtk_window_set_title(GTK_WINDOW(w),T("通知中心"));
    NotifyPage *v=g_new0(NotifyPage,1);v->window=w;v->panel=p;
    v->groups=g_hash_table_new(g_str_hash,g_str_equal);
    v->confirmation=g_ptr_array_new_with_free_func(g_free);
    if(!p->notify_expanded)p->notify_expanded=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
    g_object_set_data_full(G_OBJECT(w),"notify-page",v,notify_page_free);
    g_signal_connect(w,"destroy",G_CALLBACK(notify_shutdown),v);
    g_signal_connect(w,"map",G_CALLBACK(notify_mapped),v);
    size_notification_popup(p,button,w);
    GtkWidget *body=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);
    gtk_container_set_border_width(GTK_CONTAINER(body),12*p->scale/100);
    // Retain access to header actions and the list on a short, highly scaled output.
    GtkWidget *bounds=gtk_scrolled_window_new(NULL,NULL);
    gtk_container_add(GTK_CONTAINER(bounds),body);
    gtk_container_add(GTK_CONTAINER(w),bounds);
    gtk_widget_show(bounds);
    GtkWidget *clear=v->clear=notify_inline(T("清除全部"),T("清除全部"),G_CALLBACK(notify_ask_clear),v);
    v->read_all=notify_inline("✓",T("全部标为已读"),G_CALLBACK(notify_read_all),v);
    GtkWidget *header=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
    gtk_box_pack_start(GTK_BOX(body),panel_heading(p,T("通知中心"),"notifications"),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(body),ui_toggle(p,T("桌面免打扰"),DESK_DND),FALSE,FALSE,0);
    GtkWidget *hint=notification_label(T("隐藏桌面未读提示，手机不受影响"));
    notify_style(hint,"notify-time");
    gtk_box_pack_start(GTK_BOX(body),hint,FALSE,FALSE,0);
    v->total=gtk_label_new("");gtk_label_set_xalign(GTK_LABEL(v->total),0);
    notify_style(v->total,"notify-time");
    gtk_box_pack_start(GTK_BOX(header),v->total,TRUE,TRUE,0);
    gtk_box_pack_end(GTK_BOX(header),clear,FALSE,FALSE,0);
    gtk_box_pack_end(GTK_BOX(header),v->read_all,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(body),header,FALSE,FALSE,0);
    v->confirm=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
    GtkWidget *prompt=notification_label(T("从手机清除这些通知？"));
    gtk_label_set_max_width_chars(GTK_LABEL(prompt),24);
    gtk_box_pack_start(GTK_BOX(v->confirm),prompt,FALSE,FALSE,0);
    GtkWidget *buttons=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4);
    gtk_widget_set_halign(buttons,GTK_ALIGN_END);
    gtk_box_pack_start(GTK_BOX(buttons),notify_inline(T("取消"),T("取消"),G_CALLBACK(notify_cancel_clear),v),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(buttons),notify_inline(T("清除"),T("清除"),G_CALLBACK(notify_confirm_clear),v),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(v->confirm),buttons,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(body),v->confirm,FALSE,FALSE,0);
    v->status=notification_label("");gtk_box_pack_start(GTK_BOX(body),v->status,FALSE,FALSE,0);
    v->access=notify_button("","notify-access");gtk_box_pack_start(GTK_BOX(body),v->access,FALSE,FALSE,0);
    GtkWidget *scroll=v->scroll=gtk_scrolled_window_new(NULL,NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll),MAX(64,72*p->scale/100));
    gtk_box_pack_start(GTK_BOX(body),scroll,TRUE,TRUE,0);
    GtkWidget *items=v->items=gtk_box_new(GTK_ORIENTATION_VERTICAL,10*p->scale/100);
    gtk_container_add(GTK_CONTAINER(scroll),items);
    g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll)),"value-changed",G_CALLBACK(notify_scrolled),v);
    g_signal_connect(scroll,"scroll-event",G_CALLBACK(notify_wheel),v);
    gtk_widget_show_all(body);
    GtkWidget *conditional[]={v->total,v->status,v->access,v->confirm,v->clear,v->read_all};
    for(guint i=0;i<G_N_ELEMENTS(conditional);i++)gtk_widget_set_no_show_all(conditional[i],TRUE);
    gtk_widget_hide(v->confirm);
    notification_refresh(p);
    panel_popup(GTK_WINDOW(w),button);
    g_signal_connect_after(w,"hide",G_CALLBACK(gtk_widget_destroy),NULL);
}
