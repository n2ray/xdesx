/* One snapshot per desktop. Persist identities, never transient Android indexes,
 * commands or Mac credentials. Resolve against the live catalogs before launch. */
#define STARTUP_FILE "config/startup.ini"

static GKeyFile *startup_load(void) {
    GKeyFile *items=g_key_file_new();
    if(!g_key_file_load_from_file(items,STARTUP_FILE,G_KEY_FILE_NONE,NULL)) {
        g_key_file_unref(items);
        return g_key_file_new();
    }
    return items;
}

static char *startup_title(GKeyFile *apps,GKeyFile *saved,const char *key) {
    g_autofree char *name=g_key_file_get_string(apps,key,"name",NULL);
    g_autofree char *last=!name && saved?g_key_file_get_string(saved,key,"name",NULL):NULL;
    const char *source=g_str_has_prefix(key,"linux-")?"Ubuntu":g_str_has_prefix(key,"mac-")?"Mac":"Android";
    const char *profile=strrchr(key,'@');
    return g_strdup_printf("%s   ·   %s%s%s",name?name:last?last:key,source,profile?profile:"",name?"":T("（不可用）"));
}

static GKeyFile *startup_catalog(void) {
    GKeyFile *apps=g_key_file_new();
    const char *files[]={"run/apps.tsv","run/ubuntu-apps","run/mac-hosts"};
    for(int source=0;source<3;source++) {
        g_autofree char *data=NULL;
        if(!g_file_get_contents(files[source],&data,NULL,NULL))continue;
        g_auto(GStrv) rows=g_strsplit(data,"\n",-1);
        for(char **row=rows;*row;row++) {
            g_auto(GStrv) v=g_strsplit(*row,"\t",-1);
            guint n=g_strv_length(v);
            g_autofree char *id=NULL;
            const char *key,*name;
            if(source==0) {
                if(n!=5 || strcmp(v[3],"android") || !strchr(v[4],'/') || strpbrk(v[4],"[]") ||
                   !*v[0] || strspn(v[0],"0123456789")!=strlen(v[0]) || strlen(v[0])>6)continue;
                key=v[4];name=v[1];id=g_strdup(v[0]);
            } else if(source==1) {
                if(n<2 || strlen(v[1])!=32 || strspn(v[1],"0123456789abcdef")!=32)continue;
                key=id=g_strconcat("linux-",v[1],NULL);name=v[0];
            } else {
                if(n!=7 || strlen(v[0])!=8 || strspn(v[0],"0123456789abcdef")!=8)continue;
                key=id=g_strconcat("mac-",v[0],NULL);name=*v[1]?v[1]:v[2];
                if(atoi(v[5]))g_key_file_set_boolean(apps,key,"fixed",TRUE);
            }
            g_key_file_set_string(apps,key,"name",name);
            g_key_file_set_string(apps,key,"id",id);
        }
    }
    return apps;
}

static gboolean startup_launch(GKeyFile *apps,const char *key,gboolean full,guint32 stamp) {
    g_autofree char *id=g_key_file_get_string(apps,key,"id",NULL);
    if(!id)return FALSE;
    if(g_str_has_prefix(id,"linux-")) {
        g_autofree char *op=full?g_strconcat("linux-full-",id+6,NULL):g_strdup_printf("linux-at-%u-%s",stamp,id+6);
        return action(op);
    }
    return launch_client(id,g_key_file_get_boolean(apps,key,"fixed",NULL),full?"--fullscreen":"--windowed");
}

static void anchor_event_mask(Panel *p,gboolean pending);
static void startup_clear(Panel *p) {
    if(p->click_watch && (p->startup || p->startup_full))anchor_event_mask(p,FALSE);
    cancel_timer(&p->startup_timer);
    g_clear_pointer(&p->startup,g_key_file_unref);
    g_clear_pointer(&p->startup_full,g_free);
    p->startup_wait=0;
}

static void startup_complete(Panel *p,GKeyFile *apps) {
    if(p->startup_full && !p->startup_interrupted && !p->hold && p->output_info && *p->output_info &&
       !startup_launch(apps,p->startup_full,TRUE,0))g_printerr("Startup: fullscreen item unavailable\n");
    startup_clear(p);
}

static gboolean startup_finish(gpointer data) {
    g_autoptr(GKeyFile) apps=startup_catalog();
    startup_complete(data,apps);
    return G_SOURCE_REMOVE;
}

/* Open all windows without waiting on individual programs. Give them a bounded
 * head start before the single fullscreen request, even if a Mac is offline. */
static gboolean startup_dispatch(gpointer data) {
    Panel *p=data;
    cancel_timer(&p->startup_timer);
    g_autoptr(GKeyFile) apps=startup_catalog();
    g_auto(GStrv) keys=g_key_file_get_groups(p->startup,NULL);
    guint32 stamp=(guint32)(g_get_monotonic_time()/1000);
    for(char **k=keys;*k;k++) {
        if(g_key_file_get_boolean(p->startup,*k,"paused",NULL))continue;
        if(g_key_file_get_boolean(p->startup,*k,"full",NULL)) {
            if(!p->startup_full)p->startup_full=g_strdup(*k);
        } else if(startup_launch(apps,*k,FALSE,stamp))p->startup_wait++;
        else g_printerr("Startup: window item unavailable\n");
    }
    if(p->startup_full && p->startup_wait) {
        g_clear_pointer(&p->startup,g_key_file_unref);
        p->startup_timer=g_timeout_add_seconds(4,startup_finish,p);
    } else startup_complete(p,apps);
    return G_SOURCE_REMOVE;
}

static void startup_check(Panel *p) {
    if(!p->startup && !p->startup_full)return;
    if(!p->output_info || !*p->output_info) {
        if(p->startup_timer)startup_clear(p); // lost the target during startup
        return;
    }
    if(!p->startup)return;
    g_auto(GStrv) keys=g_key_file_get_groups(p->startup,NULL);
    for(char **k=keys;*k;k++) {
        if(g_key_file_get_boolean(p->startup,*k,"paused",NULL))continue;
        const char *path=g_str_has_prefix(*k,"linux-")?"run/ubuntu-apps":
            g_str_has_prefix(*k,"mac-")?"run/mac-hosts":"run/apps.tsv";
        if(!g_file_test(path,G_FILE_TEST_IS_REGULAR)) {
            if(!p->startup_timer)p->startup_timer=g_timeout_add_seconds(15,startup_dispatch,p);
            return;
        }
    }
    startup_dispatch(p);
}

/* Settings and launcher actions always edit next session's list. */
static void startup_rows(Panel *p,const char *notice);
static void startup_save(Panel *p,GKeyFile *items) {
    startup_rows(p,g_key_file_save_to_file(items,STARTUP_FILE,NULL)?NULL:T("未能保存，请重试"));
}

static void startup_toggle(GtkButton *button,Panel *p) {
    const char *key=g_object_get_data(G_OBJECT(button),"startup-key");
    g_autoptr(GKeyFile) items=startup_load();
    if(g_key_file_has_group(items,key))g_key_file_remove_group(items,key,NULL);
    else {
        g_autoptr(GKeyFile) apps=startup_catalog();
        g_autofree char *name=g_key_file_get_string(apps,key,"name",NULL);
        if(name)g_key_file_set_string(items,key,"name",name);
    }
    GtkWidget *menu=gtk_widget_get_ancestor(GTK_WIDGET(button),GTK_TYPE_POPOVER);
    if(menu)gtk_widget_destroy(menu);
    startup_save(p,items);
}

static void startup_menu(GtkWidget *box,Panel *p,const char *key) {
    g_autoptr(GKeyFile) items=startup_load();
    GtkWidget *button=gtk_button_new_with_label(g_key_file_has_group(items,key)?T("从自动启动项移除"):T("添加到自动启动项"));
    g_object_set_data_full(G_OBJECT(button),"startup-key",g_strdup(key),g_free);
    g_signal_connect(button,"clicked",G_CALLBACK(startup_toggle),p);
    gtk_container_add(GTK_CONTAINER(box),button);
}

static void startup_filter(GtkEntry *entry,GtkWidget *list) {
    g_autofree char *query=g_utf8_casefold(gtk_entry_get_text(entry),-1);
    g_autoptr(GList) rows=gtk_container_get_children(GTK_CONTAINER(list));
    for(GList *it=rows;it;it=it->next) {
        g_autofree char *title=g_utf8_casefold(gtk_button_get_label(GTK_BUTTON(it->data)),-1);
        gtk_widget_set_visible(it->data,strstr(title,query)!=NULL);
    }
}

static GtkWidget *startup_check_button(const char *title,const char *key) {
    GtkWidget *check=gtk_check_button_new_with_label(title);
    GtkLabel *text=GTK_LABEL(gtk_bin_get_child(GTK_BIN(check)));
    gtk_label_set_ellipsize(text,PANGO_ELLIPSIZE_END);
    gtk_label_set_width_chars(text,6);
    gtk_widget_set_tooltip_text(check,key);
    g_object_set_data_full(G_OBJECT(check),"startup-key",g_strdup(key),g_free);
    return check;
}

static void startup_add(GtkButton *button,Panel *p) {
    g_autoptr(GKeyFile) apps=startup_catalog(),items=startup_load();
    GtkWidget *d=gtk_dialog_new_with_buttons(T("添加启动项"),GTK_WINDOW(p->settings),
        GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,T("取消"),GTK_RESPONSE_CANCEL,T("添加"),GTK_RESPONSE_OK,NULL);
    gtk_widget_set_name(d,"xdesx-settings");
    gtk_window_set_default_size(GTK_WINDOW(d),MIN(wnck_screen_get_width(p->screen)-24,440*p->scale/100),
        MIN(wnck_screen_get_height(p->screen)-64,480*p->scale/100));
    GtkWidget *box=gtk_dialog_get_content_area(GTK_DIALOG(d)),*search=gtk_search_entry_new();
    gtk_container_set_border_width(GTK_CONTAINER(box),14);
    gtk_entry_set_placeholder_text(GTK_ENTRY(search),T("搜索应用"));
    gtk_box_pack_start(GTK_BOX(box),search,FALSE,FALSE,4);
    GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL),*list=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll),list);
    gtk_box_pack_start(GTK_BOX(box),scroll,TRUE,TRUE,4);
    g_auto(GStrv) keys=g_key_file_get_groups(apps,NULL);
    int count=0;
    for(char **k=keys;*k;k++) {
        if(g_key_file_has_group(items,*k))continue;
        g_autofree char *title=startup_title(apps,NULL,*k);
        gtk_container_add(GTK_CONTAINER(list),startup_check_button(title,*k));
        count++;
    }
    if(!count) {
        gtk_widget_set_sensitive(search,FALSE);
        gtk_dialog_set_response_sensitive(GTK_DIALOG(d),GTK_RESPONSE_OK,FALSE);
        gtk_container_add(GTK_CONTAINER(list),gtk_label_new(T("没有可用的应用")));
    } else g_signal_connect(search,"changed",G_CALLBACK(startup_filter),list);
    gtk_widget_show_all(d);
    g_object_ref_sink(d);
    if(run_dialog(GTK_DIALOG(d))==GTK_RESPONSE_OK) {
        g_autoptr(GList) rows=gtk_container_get_children(GTK_CONTAINER(list));
        g_autoptr(GKeyFile) latest=startup_load();
        for(GList *it=rows;it;it=it->next)if(gtk_toggle_button_get_active(it->data)) {
            const char *key=g_object_get_data(it->data,"startup-key");
            g_autofree char *name=g_key_file_get_string(apps,key,"name",NULL);
            g_key_file_set_string(latest,key,"name",name);
        }
        startup_save(p,latest);
    }
    gtk_widget_destroy(d);g_object_unref(d);
}

static void startup_change(GtkWidget *w,Panel *p) {
    GtkWidget *list=g_object_get_data(G_OBJECT(p->stack),"startup-list");
    GtkWidget *prev=g_object_get_data(G_OBJECT(list),"full");
    GtkWidget *tip=g_object_get_data(G_OBJECT(list),"notice");
    const char *key=g_object_get_data(G_OBJECT(w),"startup-key");
    g_autoptr(GKeyFile) items=startup_load();
    gboolean toggle=GTK_IS_TOGGLE_BUTTON(w);
    gboolean full=!toggle && gtk_combo_box_get_active(GTK_COMBO_BOX(w))==1;
    g_autofree char *notice=NULL;
    if(toggle)g_key_file_set_boolean(items,key,"paused",!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w)));
    else {
        if(full && prev && prev!=w) {
            const char *old=g_object_get_data(G_OBJECT(prev),"startup-key");
            g_autofree char *name=g_key_file_get_string(items,old,"name",NULL);
            notice=g_strdup_printf(T("已将“%s”改为窗口启动。"),name?name:old);
            g_key_file_remove_key(items,old,"full",NULL);
        }
        g_key_file_set_boolean(items,key,"full",full);
    }
    // A changed combo is still emitting signals. Keep it alive and update in place.
    if(!g_key_file_save_to_file(items,STARTUP_FILE,NULL)) {
        g_signal_handlers_block_by_func(w,startup_change,p);
        if(toggle)gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w),!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w)));
        else gtk_combo_box_set_active(GTK_COMBO_BOX(w),w==prev);
        g_signal_handlers_unblock_by_func(w,startup_change,p);
        gtk_label_set_text(GTK_LABEL(tip),T("未能保存，请重试"));
        gtk_widget_show(tip);
        return;
    }
    if(!toggle) {
        if(full && prev && prev!=w) {
            g_signal_handlers_block_by_func(prev,startup_change,p);
            gtk_combo_box_set_active(GTK_COMBO_BOX(prev),0);
            g_signal_handlers_unblock_by_func(prev,startup_change,p);
        }
        g_object_set_data(G_OBJECT(list),"full",full?w:NULL);
    }
    if(notice)gtk_label_set_text(GTK_LABEL(tip),notice);
    gtk_widget_set_visible(tip,notice!=NULL);
}

static void startup_rows(Panel *p,const char *notice) {
    GtkWidget *box=p->stack?g_object_get_data(G_OBJECT(p->stack),"startup-list"):NULL;
    if(!box)return;
    gtk_container_foreach(GTK_CONTAINER(box),(GtkCallback)gtk_widget_destroy,NULL);
    g_autoptr(GKeyFile) items=startup_load();
    g_auto(GStrv) keys=g_key_file_get_groups(items,NULL);
    g_autoptr(GKeyFile) apps=*keys?startup_catalog():NULL;
    GtkWidget *tip=g_object_get_data(G_OBJECT(box),"notice");
    if(notice)gtk_label_set_text(GTK_LABEL(tip),notice);
    gtk_widget_set_visible(tip,notice!=NULL);
    g_object_set_data(G_OBJECT(box),"full",NULL);
    for(char **k=keys;*k;k++) {
        g_autofree char *title=startup_title(apps,items,*k);
        GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6),*check=startup_check_button(title,*k);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(check),!g_key_file_get_boolean(items,*k,"paused",NULL));
        g_signal_connect(check,"toggled",G_CALLBACK(startup_change),p);
        gtk_box_pack_start(GTK_BOX(row),check,TRUE,TRUE,0);
        GtkWidget *mode=settings_combo(gtk_combo_box_text_new());
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mode),T("窗口"));
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(mode),T("全屏"));
        gboolean full=g_key_file_get_boolean(items,*k,"full",NULL);
        gtk_combo_box_set_active(GTK_COMBO_BOX(mode),full);
        if(full)g_object_set_data(G_OBJECT(box),"full",mode);
        g_object_set_data_full(G_OBJECT(mode),"startup-key",g_strdup(*k),g_free);
        g_signal_connect(mode,"changed",G_CALLBACK(startup_change),p);
        gtk_box_pack_start(GTK_BOX(row),mode,FALSE,FALSE,0);
        GtkWidget *remove=gtk_button_new_with_label(T("移除"));
        g_object_set_data_full(G_OBJECT(remove),"startup-key",g_strdup(*k),g_free);
        g_signal_connect(remove,"clicked",G_CALLBACK(startup_toggle),p);
        gtk_box_pack_start(GTK_BOX(row),remove,FALSE,FALSE,0);
        gtk_container_add(GTK_CONTAINER(box),row);
    }
    gtk_widget_show_all(box);
}

static void startup_settings(Panel *p,GtkWidget *view) {
    linux_heading(view,T("自动启动项"));
    GtkWidget *card=settings_card(view),*list=gtk_box_new(GTK_ORIENTATION_VERTICAL,6);
    gtk_container_add(GTK_CONTAINER(card),notification_label(T("启动桌面时打开所选应用。所有屏幕共用此列表，最多一个应用可全屏启动。")));
    GtkWidget *notice=notification_label("");
    gtk_widget_set_no_show_all(notice,TRUE);
    gtk_container_add(GTK_CONTAINER(card),notice);
    g_object_set_data(G_OBJECT(list),"notice",notice);
    gtk_container_add(GTK_CONTAINER(card),list);
    g_object_set_data(G_OBJECT(p->stack),"startup-list",list);
    startup_rows(p,NULL);
    GtkWidget *add=gtk_button_new_with_label(T("添加启动项"));
    gtk_widget_set_halign(add,GTK_ALIGN_START);
    g_signal_connect(add,"clicked",G_CALLBACK(startup_add),p);
    gtk_container_add(GTK_CONTAINER(card),add);
}
