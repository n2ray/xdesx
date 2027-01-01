#include <sys/stat.h>

// Keep scaled images on the panel's menu button, never the transient tiles.
typedef struct {
    GList link;
    struct stat file;
    GdkPixbuf *image;
} LauncherIcon;
typedef struct {
    GHashTable *paths;
    GQueue recent;
    gsize bytes;
    int side;
} LauncherIcons;

static void free_launcher_icon(gpointer data) {
    LauncherIcon *icon=data;
    g_object_unref(icon->image);
    g_free(icon);
}
static void free_launcher_icons(gpointer data) {
    LauncherIcons *cache=data;
    g_hash_table_unref(cache->paths);
    g_free(cache);
}
static void trim_launcher_icons(Panel *p) {
    // The tiles own their pixbuf refs. Later launches may refill this cache from disk.
    if(p->main_button) g_object_set_data(G_OBJECT(p->main_button),"launcher-icons",NULL);
}
static void evict_launcher_icon(LauncherIcons *cache,LauncherIcon *icon) {
    cache->bytes-=gdk_pixbuf_get_byte_length(icon->image);
    g_queue_unlink(&cache->recent,&icon->link);
    g_hash_table_remove(cache->paths,icon->link.data);
}
static GdkPixbuf *launcher_icon(Panel *p,const char *path,int side) {
    GObject *owner=G_OBJECT(p->main_button);
    LauncherIcons *cache=g_object_get_data(owner,"launcher-icons");
    if(!cache || cache->side!=side){
        cache=g_new0(LauncherIcons,1);
        cache->side=side;
        cache->paths=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,free_launcher_icon);
        g_object_set_data_full(owner,"launcher-icons",cache,free_launcher_icons);
    }
    // Android icon filenames are versioned, but a Linux icon may change in place.
    struct stat file;
    LauncherIcon *icon=g_hash_table_lookup(cache->paths,path);
    if(stat(path,&file)!=0 || !S_ISREG(file.st_mode)){
        if(icon)evict_launcher_icon(cache,icon);
        return NULL;
    }
    if(icon){
        if(icon->file.st_dev==file.st_dev && icon->file.st_ino==file.st_ino &&
           icon->file.st_size==file.st_size && icon->file.st_mtim.tv_sec==file.st_mtim.tv_sec &&
           icon->file.st_mtim.tv_nsec==file.st_mtim.tv_nsec &&
           icon->file.st_ctim.tv_sec==file.st_ctim.tv_sec && icon->file.st_ctim.tv_nsec==file.st_ctim.tv_nsec){
            g_queue_unlink(&cache->recent,&icon->link);
            g_queue_push_head_link(&cache->recent,&icon->link);
            return g_object_ref(icon->image);
        }
        evict_launcher_icon(cache,icon);
    }
    GdkPixbuf *image=gdk_pixbuf_new_from_file_at_scale(path,side,side,TRUE,NULL);
    if(!image)return NULL;
    icon=g_new0(LauncherIcon,1);
    icon->image=g_object_ref(image);
    icon->file=file;
    icon->link.data=g_strdup(path);
    g_hash_table_insert(cache->paths,icon->link.data,icon);
    g_queue_push_head_link(&cache->recent,&icon->link);
    cache->bytes+=gdk_pixbuf_get_byte_length(image);
    while(cache->bytes>4*1024*1024 || cache->recent.length>384)
        evict_launcher_icon(cache,g_hash_table_lookup(cache->paths,cache->recent.tail->data));
    return image;
}

typedef struct {
    Panel *panel;
    GtkWidget *popup, *grid, *search, *empty, *scroll, *gear;
    GtkWidget *views, *tabs, *bounds;
    int tab;
    gboolean list;
    GKeyFile *favorites;
    gchar *query;
    guint icons_idle;
} Launcher;

static void update_launcher_gear(Launcher *l) {
    int size=(16*l->panel->scale+50)/100;
    GdkPixbuf *gear=gdk_pixbuf_new_from_file_at_scale(settings_icon_path(l->panel),size,size,TRUE,NULL);
    gtk_image_set_from_pixbuf(GTK_IMAGE(l->gear),gear);
    if(gear) g_object_unref(gear);
}

static void size_launcher(Launcher *l) {
    Panel *p=l->panel;
    GtkWidget *scroll=l->scroll;
    if(!l->bounds)return;
    GdkWindow *anchor=gtk_widget_get_window(p->main_button);
    if(!anchor)return;
    GdkRectangle area=popup_bounds(p,p->main_button);
    // Keep room for the search, category tabs and footer even at 300% UI size.
    int chrome=MAX(1,132*p->scale/100);
    // Account for the outer viewport, both borders and 12px content insets.
    int inner=MAX(1,area.width-8-2-24);
    gtk_widget_set_size_request(scroll,MAX(1,MIN(inner,552*p->scale/100)),
                                MAX(1,MIN(area.height-chrome,390*p->scale/100)));
    GtkWidget *bounds=l->bounds;
    GtkWidget *target=inner<552*p->scale/100?gtk_widget_get_parent(l->search):l->tabs;
    if(gtk_widget_get_parent(l->views)!=target){
        g_object_ref(l->views);
        gtk_container_remove(GTK_CONTAINER(gtk_widget_get_parent(l->views)),l->views);
        gtk_box_pack_end(GTK_BOX(target),l->views,FALSE,FALSE,0);
        g_object_unref(l->views);
    }
    // A popup asks for the minimum requisition. Reserve a usable viewport
    // even on backends where a scroller's natural size is larger.
    gtk_widget_set_size_request(bounds,MAX(1,MIN(area.width-8,552*p->scale/100+32)),
                                MAX(1,MIN(area.height-8,390*p->scale/100+chrome)));
    gtk_scrolled_window_set_max_content_width(GTK_SCROLLED_WINDOW(bounds),MAX(1,area.width-8));
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(bounds),MAX(1,area.height-8));
}

// Read the current children each slice. Search, tab changes and a live Linux
// catalog refresh can remove or reorder tiles between two slices.
static gboolean load_launcher_icons(gpointer data) {
    Launcher *l=data;
    l->icons_idle=0;
    if(!gtk_widget_get_mapped(l->grid))return G_SOURCE_REMOVE;
    GtkAdjustment *adj=gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(l->scroll));
    double top=gtk_adjustment_get_value(adj),bottom=top+gtk_adjustment_get_page_size(adj);
    gint64 deadline=g_get_monotonic_time()+2000;
    GList *rows=gtk_container_get_children(GTK_CONTAINER(l->grid));
    for(GList *it=rows;it;it=it->next){
        GtkWidget *row=it->data;
        if(!gtk_widget_get_child_visible(row))continue;
        GtkAllocation allocation;
        gtk_widget_get_allocation(row,&allocation);
        if(allocation.y+allocation.height<=top || allocation.y>=bottom)continue;
        GtkWidget *tile=gtk_bin_get_child(GTK_BIN(row));
        g_autofree char *path=g_object_steal_data(G_OBJECT(tile),"icon-path");
        if(!path)continue;
        GtkImage *picture=g_object_get_data(G_OBJECT(tile),"picture");
        GdkPixbuf *icon=launcher_icon(l->panel,path,gtk_image_get_pixel_size(picture));
        if(icon){
            gtk_image_set_from_pixbuf(picture,icon);
            g_object_unref(icon);
        }else{
            int category=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(tile),"category"));
            gtk_image_set_from_icon_name(picture,category==2?"utilities-terminal":"computer",GTK_ICON_SIZE_DIALOG);
        }
        if(g_get_monotonic_time()>=deadline){
            l->icons_idle=g_idle_add(load_launcher_icons,l);
            break;
        }
    }
    g_list_free(rows);
    return G_SOURCE_REMOVE;
}
static void queue_launcher_icons(GtkWidget *widget,Launcher *l) {
    // First slice after layout and before paint. Further slices yield to GTK.
    if(!l->icons_idle) l->icons_idle=g_idle_add_full(GTK_PRIORITY_RESIZE+1,load_launcher_icons,l,NULL);
}
// Filtering can move a result into view without changing the scroll range.
// The first idle may still observe the old allocation during that frame.
static void launcher_allocated(GtkWidget *grid,GtkAllocation *allocation,Launcher *l) {
    queue_launcher_icons(grid,l);
}
static gboolean matches_app(GtkFlowBoxChild *child,gpointer data) {
    Launcher *l=data;
    GtkWidget *tile=gtk_bin_get_child(GTK_BIN(child));
    int tab=l->tab;
    if(tab==4 && !g_key_file_has_key(l->favorites,"apps",g_object_get_data(G_OBJECT(tile),"favorite-key"),NULL)) return FALSE;
    if(tab && tab!=4 && tab!=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(tile),"category"))) return FALSE;
    return !l->query || !*l->query || strstr(g_object_get_data(G_OBJECT(tile),"search-name"),l->query)!=NULL;
}
static void filter_apps(GtkWidget *widget,Launcher *l) {
    if(!l->grid)return;
    g_free(l->query);
    l->query=g_utf8_casefold(gtk_entry_get_text(GTK_ENTRY(l->search)),-1);
    gtk_flow_box_invalidate_filter(GTK_FLOW_BOX(l->grid));
    GList *children=gtk_container_get_children(GTK_CONTAINER(l->grid));
    gboolean found=FALSE;
    for(GList *c=children;c;c=c->next)if(gtk_widget_get_child_visible(c->data)){found=TRUE;break;}
    g_list_free(children);
    gtk_label_set_text(GTK_LABEL(l->empty),l->tab==4 && !*gtk_entry_get_text(GTK_ENTRY(l->search))?T("暂无收藏。右键点按应用即可添加。"):T("没有匹配的应用"));
    gtk_widget_set_visible(l->empty,!found);
    queue_launcher_icons(NULL,l);
}
static void choose_tab(GtkToggleButton *button, Launcher *l) {
    if (!gtk_toggle_button_get_active(button)) return;
    l->tab=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button),"tab"));
    filter_apps(NULL,l);
}
static void toggle_favorite(GtkButton *button,GtkWidget *tile) {
    Launcher *l=g_object_get_data(G_OBJECT(tile),"launcher");
    const char *key=g_object_get_data(G_OBJECT(tile),"favorite-key");
    if(g_key_file_has_key(l->favorites,"apps",key,NULL)) g_key_file_remove_key(l->favorites,"apps",key,NULL);
    else g_key_file_set_boolean(l->favorites,"apps",key,TRUE);
    g_key_file_save_to_file(l->favorites,"config/favorites.ini",NULL);
    gtk_widget_destroy(gtk_widget_get_ancestor(GTK_WIDGET(button),GTK_TYPE_POPOVER));
    filter_apps(NULL,l);
}
static void open_full_tile(GtkButton *button,GtkWidget *tile) {
    Launcher *l=g_object_get_data(G_OBJECT(tile),"launcher");
    const char *id=g_object_get_data(G_OBJECT(tile),"app-id");
    if(!strcmp(id,"mac-manager")) mac_manager_open(l->panel,TRUE);
    else if(g_str_has_prefix(id,"linux-")) {
        gchar *op=g_strconcat("linux-full-",id+6,NULL);
        action(op);
        g_free(op);
    } else launch_window(id,FALSE,TRUE);
    gtk_widget_hide(l->popup);
}
static gchar *percent_label(GtkScale *scale,gdouble value,gpointer unused) {
    return g_strdup_printf("%.0f%%",value);
}
static void density_edited(GtkSpinButton *spin,GtkToggleButton *follow) {
    gtk_toggle_button_set_active(follow,FALSE);
}
typedef struct {
    gchar *path;
    int original_dpi, original_percent;
    GtkRange *slider;
    GtkSpinButton *spin;
    GtkToggleButton *follow;
} DensityEditor;
static void free_density_editor(gpointer data) {
    DensityEditor *editor=data;
    g_free(editor->path);
    g_free(editor);
}
static void density_response(GtkDialog *dialog,gint response,DensityEditor *editor) {
    if(response==GTK_RESPONSE_OK){
        gtk_spin_button_update(editor->spin);
        int dpi=gtk_toggle_button_get_active(editor->follow)?0:gtk_spin_button_get_value_as_int(editor->spin);
        int percent=(int)gtk_range_get_value(editor->slider);
        if(dpi==editor->original_dpi && percent==editor->original_percent){
            gtk_widget_destroy(GTK_WIDGET(dialog));
            return;
        }
        g_autofree gchar *revision=g_uuid_string_random();
        gchar value[80];
        g_snprintf(value,sizeof(value),"%d %d %s",dpi,percent,revision);
        if(g_mkdir_with_parents("config/android-dpi",0700)!=0 || !g_file_set_contents(editor->path,value,-1,NULL))
            g_warning("Could not save app DPI");

    }
    gtk_widget_destroy(GTK_WIDGET(dialog));
}
static void edit_app_density(GtkButton *button,GtkWidget *tile) {
    const char *identity=g_object_get_data(G_OBJECT(tile),"density-key");
    g_autofree gchar *path=g_build_filename("config","android-dpi",identity,NULL);
    g_autofree gchar *saved=NULL;
    g_file_get_contents(path,&saved,NULL,NULL);
    int value=0,percent=100;
    if(saved)sscanf(saved,"%d %d",&value,&percent);
    if(percent<50 || percent>150)percent=100;
    Launcher *l=g_object_get_data(G_OBJECT(tile),"launcher");
    int base_dpi=g_str_has_prefix(identity,"linux-")?96:160;
    int desktop_dpi=(base_dpi*l->panel->scale+50)/100;
    gtk_widget_hide(l->popup);
    GtkWidget *dialog=gtk_dialog_new_with_buttons(T("调整界面大小"),NULL,0,
        T("取消"),GTK_RESPONSE_CANCEL,T("保存"),GTK_RESPONSE_OK,NULL);
    gtk_widget_set_name(dialog,"xdesx-settings");
    GtkWidget *box=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(box),14);
    gtk_box_set_spacing(GTK_BOX(box),8);
    GtkWidget *slider=gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL,50,150,5);
    gtk_range_set_round_digits(GTK_RANGE(slider),0);
    gtk_scale_set_digits(GTK_SCALE(slider),0);
    gtk_scale_add_mark(GTK_SCALE(slider),100,GTK_POS_BOTTOM,NULL);
    gtk_range_set_value(GTK_RANGE(slider),percent);
    g_signal_connect(slider,"format-value",G_CALLBACK(percent_label),NULL);
    gtk_widget_set_size_request(slider,240,-1);
    gtk_box_pack_start(GTK_BOX(box),gtk_label_new(T("相对大小")),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(box),slider,FALSE,FALSE,0);
    GtkWidget *follow=gtk_check_button_new_with_label(T("跟随桌面缩放"));
    GtkWidget *spin=gtk_spin_button_new_with_range(96,640,1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin),value>=96 && value<=640?value:desktop_dpi);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(follow),value<96 || value>640);
    g_signal_connect(spin,"value-changed",G_CALLBACK(density_edited),follow);
    gtk_box_pack_start(GTK_BOX(box),follow,FALSE,FALSE,0);
    GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
    gtk_box_pack_start(GTK_BOX(row),gtk_label_new("DPI"),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(row),spin,TRUE,TRUE,0);
    gtk_box_pack_start(GTK_BOX(box),row,FALSE,FALSE,0);
    DensityEditor *editor=g_new0(DensityEditor,1);
    editor->original_dpi=value;
    editor->original_percent=percent;
    editor->path=g_steal_pointer(&path);
    editor->slider=GTK_RANGE(slider);
    editor->spin=GTK_SPIN_BUTTON(spin);
    editor->follow=GTK_TOGGLE_BUTTON(follow);
    g_object_set_data_full(G_OBJECT(dialog),"density-editor",editor,free_density_editor);
    g_signal_connect(dialog,"response",G_CALLBACK(density_response),editor);
    gtk_widget_show_all(dialog);
}
static void edit_linux_profile(GtkButton *button,GtkWidget *tile) {
    Launcher *l=g_object_get_data(G_OBJECT(tile),"launcher");
    const char *id=g_object_get_data(G_OBJECT(tile),"app-id");
    g_autofree gchar *op=g_strconcat("linux-profile-",id+6,NULL);
    action(op);
    gtk_widget_hide(l->popup);
}
static void activate_window(GtkWidget *,WnckWindow *);
static void close_tile_window(GtkButton *button,WnckWindow *w){
    const char *klass=g_object_get_data(G_OBJECT(button),"exact-class");
    if(wnck_window_get(wnck_window_get_xid(w))==w && !wnck_window_is_skip_tasklist(w) &&
            !g_strcmp0(klass,wnck_window_get_class_group_name(w)))
        wnck_window_close(w,gtk_get_current_event_time());
}
static void tile_windows(GtkWidget *box,GtkWidget *tile,Launcher *l) {
    if(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(tile),"category"))!=1)return;
    const char *id=g_object_get_data(G_OBJECT(tile),"app-id");
    if(!id || !*id || strspn(id,"0123456789")!=strlen(id))return;
    g_autofree char *path=g_strdup_printf("titles/%s.class",id),*klass=NULL;
    if(!g_file_get_contents(path,&klass,NULL,NULL) || !*klass)return;
    g_strchomp(klass);
    /* Match only the exact profile-specific class written by the catalog. */
    for(GList *i=wnck_screen_get_windows(l->panel->screen);i;i=i->next){
        WnckWindow *w=i->data;
        if(wnck_window_is_skip_tasklist(w) || g_strcmp0(klass,wnck_window_get_class_group_name(w)))continue;
        GtkWidget *entry=gtk_button_new_with_label(wnck_window_get_name(w));
        GtkLabel *text=GTK_LABEL(gtk_bin_get_child(GTK_BIN(entry)));
        gtk_label_set_max_width_chars(text,30);
        gtk_label_set_ellipsize(text,PANGO_ELLIPSIZE_END);
        g_signal_connect_object(entry,"clicked",G_CALLBACK(activate_window),w,0);
        g_signal_connect_swapped(entry,"clicked",G_CALLBACK(gtk_widget_hide),l->popup);
        GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4);
        GtkWidget *close=gtk_button_new_with_label(T("关闭窗口"));
        g_object_set_data_full(G_OBJECT(close),"exact-class",g_strdup(klass),g_free);
        g_signal_connect_object(close,"clicked",G_CALLBACK(close_tile_window),w,0);
        g_signal_connect_object(close,"clicked",G_CALLBACK(gtk_widget_hide),l->popup,G_CONNECT_SWAPPED);
        gtk_box_pack_start(GTK_BOX(row),entry,TRUE,TRUE,0);
        gtk_box_pack_start(GTK_BOX(row),close,FALSE,FALSE,0);
        gtk_box_pack_start(GTK_BOX(box),row,FALSE,FALSE,0);
    }
}
static void open_linux_window(GtkButton *button,GtkWidget *tile){
    Launcher *l=g_object_get_data(G_OBJECT(tile),"launcher");
    const char *id=g_object_get_data(G_OBJECT(tile),"app-id");
    guint32 stamp=gtk_get_current_event_time();
    g_autofree char *op=stamp?g_strdup_printf("linux-at-%u-new-%s",stamp,id+6):g_strconcat("linux-new-",id+6,NULL);
    if(action(op))gtk_widget_hide(l->popup);
}
static gboolean favorite_menu(GtkWidget *tile,GdkEventButton *event,Launcher *l) {
    if(event->button!=3)return FALSE;
    GtkWidget *menu=gtk_popover_new(tile);
    const char *key=g_object_get_data(G_OBJECT(tile),"favorite-key");
    GtkWidget *b=gtk_button_new_with_label(g_key_file_has_key(l->favorites,"apps",key,NULL)?T("取消收藏"):T("添加到收藏"));
    GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,2);
    GtkWidget *full=gtk_button_new_with_label(T("全屏模式打开"));
    GtkWidget *open=gtk_button_new_with_label(T("打开"));
    g_signal_connect_swapped(open,"clicked",G_CALLBACK(gtk_button_clicked),tile);
    gtk_box_pack_start(GTK_BOX(box),open,FALSE,FALSE,0);
    if(g_object_get_data(G_OBJECT(tile),"new-window")){
        GtkWidget *another=gtk_button_new_with_label(T("新建窗口"));
        g_signal_connect(another,"clicked",G_CALLBACK(open_linux_window),tile);
        gtk_box_pack_start(GTK_BOX(box),another,FALSE,FALSE,0);
    }
    gtk_box_pack_start(GTK_BOX(box),full,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(box),b,FALSE,FALSE,0);
    const char *startup_key=g_object_get_data(G_OBJECT(tile),"startup-id");
    if(startup_key)startup_menu(box,l->panel,startup_key);
    tile_windows(box,tile,l);
    if(g_str_has_prefix(g_object_get_data(G_OBJECT(tile),"app-id"),"linux-")){
        GtkWidget *profile=gtk_button_new_with_label(T("兼容性"));
        gtk_box_pack_start(GTK_BOX(box),profile,FALSE,FALSE,0);
        g_signal_connect(profile,"clicked",G_CALLBACK(edit_linux_profile),tile);
        GtkWidget *linux_settings=section_button(l->panel,"Ubuntu / Linux","linux");
        g_signal_connect_swapped(linux_settings,"clicked",G_CALLBACK(gtk_widget_hide),l->popup);
        gtk_box_pack_start(GTK_BOX(box),linux_settings,FALSE,FALSE,0);
    }
    if(g_object_get_data(G_OBJECT(tile),"density-key")){
        GtkWidget *density=gtk_button_new_with_label(T("调整界面大小"));
        gtk_box_pack_start(GTK_BOX(box),density,FALSE,FALSE,0);
        g_signal_connect(density,"clicked",G_CALLBACK(edit_app_density),tile);
    }
    gtk_container_add(GTK_CONTAINER(menu),box);
    g_signal_connect(full,"clicked",G_CALLBACK(open_full_tile),tile);
    g_signal_connect(b,"clicked",G_CALLBACK(toggle_favorite),tile);
    g_signal_connect(menu,"closed",G_CALLBACK(gtk_widget_destroy),NULL);
    gtk_widget_show_all(menu);
    return TRUE;
}
static void launcher_shutdown(GtkWidget *popup,Launcher *l) {
    GtkAdjustment *adj=gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(l->scroll));
    g_signal_handlers_disconnect_by_data(adj,l);
    cancel_timer(&l->icons_idle);
}
static void launcher_free(gpointer data) {
    Launcher *l=data;
    g_free(l->query);
    g_key_file_unref(l->favorites);
    g_free(l);
}
static void task_starting(Panel *p,const char *name);
static void open_tile(GtkButton *button,Launcher *l) {
    const char *id=g_object_get_data(G_OBJECT(button),"app-id");
    if(!strcmp(id,"mac-manager"))mac_manager_open(l->panel,FALSE);
    else {
        guint32 clicked=gtk_get_current_event_time();
        if(g_str_has_prefix(id,"linux-") && clicked){
            /* The window manager compares this with later input elsewhere. */
            g_autofree gchar *op=g_strdup_printf("linux-at-%u-%s",clicked,id+6);
            action(op);
        }else if(g_str_has_prefix(id,"linux-")) action(id);
        else launch(NULL,(gpointer)id);
        GtkLabel *label=g_object_get_data(G_OBJECT(button),"app-label");
        task_starting(l->panel,gtk_label_get_text(label));
    }
    gtk_widget_hide(l->popup);
}
static void launcher_layout_tile(GtkWidget *tile,Launcher *l) {
    GtkWidget *box=gtk_bin_get_child(GTK_BIN(tile));
    GList *children=gtk_container_get_children(GTK_CONTAINER(box));
    GtkWidget *picture=children->data,*label=children->next->data;
    gtk_orientable_set_orientation(GTK_ORIENTABLE(box),l->list?GTK_ORIENTATION_HORIZONTAL:GTK_ORIENTATION_VERTICAL);
    gtk_box_set_child_packing(GTK_BOX(box),picture,!l->list,TRUE,0,GTK_PACK_START);
    gtk_box_set_child_packing(GTK_BOX(box),label,l->list,TRUE,0,GTK_PACK_START);
    gtk_label_set_xalign(GTK_LABEL(label),l->list?0:.5);
    gtk_label_set_max_width_chars(GTK_LABEL(label),l->list?42:10);
    gtk_box_set_spacing(GTK_BOX(box),l->list?12:4);
    g_list_free(children);
}
static void launcher_view(GtkToggleButton *button,Launcher *l) {
    l->list=gtk_toggle_button_get_active(button);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(l->grid),l->list?1:6);
    GList *rows=gtk_container_get_children(GTK_CONTAINER(l->grid));
    for(GList *i=rows;i;i=i->next)launcher_layout_tile(gtk_bin_get_child(GTK_BIN(i->data)),l);
    g_list_free(rows);
    g_file_set_contents("config/launcher-view",l->list?"list":"grid",-1,NULL);
    queue_launcher_icons(l->grid,l);
}
static gboolean launcher_view_icon(GtkWidget *w,cairo_t *cr,Launcher *l) {
    GdkRGBA color;
    gtk_style_context_get_color(gtk_widget_get_style_context(w),gtk_widget_get_state_flags(w),&color);
    gdk_cairo_set_source_rgba(cr,&color);
    cairo_scale(cr,gtk_widget_get_allocated_width(w)/18.,gtk_widget_get_allocated_height(w)/18.);
    if(g_object_get_data(G_OBJECT(w),"list")){
        for(int y=2;y<=14;y+=6){
            cairo_rectangle(cr,1,y,3,3);
            cairo_rectangle(cr,6,y,11,2);
        }
    }else{
        for(int i=0;i<4;i++)cairo_rectangle(cr,1+(i%2)*9,1+(i/2)*9,6.5,6.5);
    }
    cairo_fill(cr);
    return TRUE;
}
static GtkWidget *app_tile(Launcher *l,const char *name,const char *id,const char *icon,int category,const char *identity,int position) {
    int side=40*l->panel->scale/100;
    GtkWidget *tile=gtk_button_new(), *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
    gtk_style_context_add_class(gtk_widget_get_style_context(tile),"app-tile");
    gtk_button_set_relief(GTK_BUTTON(tile),GTK_RELIEF_NONE);
    GtkWidget *picture=gtk_image_new();
    if(icon && g_path_is_absolute(icon)){
        g_object_set_data_full(G_OBJECT(tile),"icon-path",g_strdup(icon),g_free);
        g_object_set_data(G_OBJECT(tile),"picture",picture);
    }else gtk_image_set_from_icon_name(GTK_IMAGE(picture),category==2?"utilities-terminal":"computer",GTK_ICON_SIZE_DIALOG);
    // Keep the 1.1.2 raster/cache budget; only the layout slot grows.
    int slot=PANEL_LAUNCHER_ICON*l->panel->scale/100;
    gtk_widget_set_size_request(picture,slot,slot);
    gtk_image_set_pixel_size(GTK_IMAGE(picture),side);
    GtkWidget *label=gtk_label_new(name);
    gtk_label_set_max_width_chars(GTK_LABEL(label),10);
    gtk_label_set_ellipsize(GTK_LABEL(label),PANGO_ELLIPSIZE_END);
    g_object_set_data(G_OBJECT(tile),"app-label",label);
    atk_object_set_name(gtk_widget_get_accessible(tile),name);
    gtk_box_pack_start(GTK_BOX(box),picture,TRUE,TRUE,0);
    gtk_box_pack_start(GTK_BOX(box),label,FALSE,FALSE,0);
    gtk_container_add(GTK_CONTAINER(tile),box);
    g_object_set_data_full(G_OBJECT(tile),"search-name",g_utf8_casefold(name,-1),g_free);
    g_object_set_data_full(G_OBJECT(tile),"app-id",g_strdup(id),g_free);
    g_object_set_data(G_OBJECT(tile),"category",GINT_TO_POINTER(category));
    g_object_set_data(G_OBJECT(tile),"launcher",l);
    if(category!=3)g_object_set_data_full(G_OBJECT(tile),"startup-id",g_strdup(identity),g_free);
    const char *slash=strchr(identity,'/');
    if(category==2) g_object_set_data_full(G_OBJECT(tile),"density-key",g_strdup(id),g_free);
    if(category==1 && slash){
        g_autofree gchar *pkg=g_strndup(identity,slash-identity);
        const char *profile=strrchr(slash,'@');
        g_object_set_data_full(G_OBJECT(tile),"density-key",g_strconcat(pkg,profile?profile:"",NULL),g_free);
    }
    g_object_set_data_full(G_OBJECT(tile),"favorite-key",g_compute_checksum_for_string(G_CHECKSUM_SHA256,identity,-1),g_free);
    g_signal_connect(tile,"button-press-event",G_CALLBACK(favorite_menu),l);
    g_signal_connect(tile,"clicked",G_CALLBACK(open_tile),l);
    if(l->list)launcher_layout_tile(tile,l);
    gtk_flow_box_insert(GTK_FLOW_BOX(l->grid),tile,position);
    return tile;
}
static void first_result(GtkEntry *entry,Launcher *l) {
    GList *items=gtk_container_get_children(GTK_CONTAINER(l->grid));
    for(GList *i=items;i;i=i->next) if(gtk_widget_get_child_visible(i->data)){
        gtk_button_clicked(GTK_BUTTON(gtk_bin_get_child(GTK_BIN(i->data)))); break;
    }
    g_list_free(items);
}
static void launcher_settings(GtkButton *button,Launcher *l) {
    Panel *p=l->panel;
    gtk_widget_hide(l->popup);
    settings_open(NULL,p);
}
static void launcher_exit(GtkButton *b,Launcher *l) {
    gtk_widget_hide(l->popup);
    GtkWidget *d=gtk_message_dialog_new(NULL,GTK_DIALOG_MODAL,GTK_MESSAGE_QUESTION,GTK_BUTTONS_NONE,"%s",T("结束外屏桌面？"));
    gtk_widget_set_name(d,"xdesx-settings");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),"%s",T("所有桌面窗口都将关闭。请先保存正在进行的工作。"));
    gtk_dialog_add_buttons(GTK_DIALOG(d),T("取消"),GTK_RESPONSE_CANCEL,T("结束桌面"),GTK_RESPONSE_ACCEPT,NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d),GTK_RESPONSE_CANCEL);
    if(run_dialog(GTK_DIALOG(d))==GTK_RESPONSE_ACCEPT) action("exit-desktop");
    gtk_widget_destroy(d);
}
static void clear_tiles(Launcher *l,gboolean linux_tiles) {
    GList *rows=gtk_container_get_children(GTK_CONTAINER(l->grid));
    for(GList *it=rows;it;it=it->next){
        GtkWidget *tile=gtk_bin_get_child(GTK_BIN(it->data));
        if((GPOINTER_TO_INT(g_object_get_data(G_OBJECT(tile),"category"))==2)==linux_tiles)
            gtk_widget_destroy(it->data);
    }
    g_list_free(rows);
}
// The host atomically publishes one complete catalog, again when an Android app was installed or removed.
static gboolean load_apps(Launcher *l) {
    g_autofree gchar *data=NULL;
    if(!g_file_get_contents("run/apps.tsv",&data,NULL,NULL)) return FALSE;
    clear_tiles(l,FALSE);
    int position=0; // Keep catalog order ahead of any Linux tiles already displayed.
    g_auto(GStrv) lines=g_strsplit(data,"\n",-1);
    for(int i=0;lines[i];i++){
        g_auto(GStrv) f=g_strsplit(lines[i],"\t",5);
        if(g_strv_length(f)<4) continue;
        gboolean mac=!strcmp(f[3],"mac");
        app_tile(l,mac?T("Mac 屏幕共享"):f[1],mac?"mac-manager":f[0],f[2],mac?3:1,
                 mac?"xdesx.mac":f[4]?f[4]:f[1],position++);
    }
    return TRUE;
}

static void add_linux_tiles(Launcher *l) {
    gchar *data=NULL;
    if(g_file_get_contents("run/ubuntu-apps",&data,NULL,NULL)){
        gchar **lines=g_strsplit(data,"\n",-1);
        for(int i=0;lines[i];i++){
            gchar **f=g_strsplit(lines[i],"\t",4);
            if(f[0] && f[1] && *f[1]){
                g_autofree char *id=g_strconcat("linux-",f[1],NULL);
                GtkWidget *tile=app_tile(l,f[0],id,f[2],2,id,-1);
                if(f[2] && !g_strcmp0(f[3],"new"))g_object_set_data(G_OBJECT(tile),"new-window",GINT_TO_POINTER(1));
            }
            g_strfreev(f);
        }
        g_strfreev(lines);g_free(data);
    }
}

static void reload_linux_tiles(Panel *p) {
    Launcher *l=g_object_get_data(G_OBJECT(p->launcher),"launcher");
    if(!l || !l->grid)return;
    clear_tiles(l,TRUE);
    add_linux_tiles(l);
    gtk_widget_show_all(l->grid);
    filter_apps(NULL,l);
}

static gboolean launcher_find(GtkWidget *w,GdkEventKey *key,Launcher *l) {
    if((key->state&(GDK_CONTROL_MASK|GDK_META_MASK)) && gdk_keyval_to_lower(key->keyval)==GDK_KEY_f){
        gtk_widget_grab_focus(l->search);
        gtk_editable_select_region(GTK_EDITABLE(l->search),0,-1);
        return TRUE;
    }
    return FALSE;
}
static void main_menu(GtkWidget *button,Panel *p) {
    if(p->startup || p->startup_full)p->startup_interrupted=TRUE;
    if(p->launcher){gtk_widget_hide(p->launcher);return;}
    if(p->notification_popup)gtk_widget_hide(p->notification_popup);
    action("linux-catalog");
    Launcher *l=g_new0(Launcher,1);
    l->panel=p; l->popup=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    p->launcher=l->popup;
    gtk_widget_set_name(l->popup,"xdesx-launcher");
    g_object_add_weak_pointer(G_OBJECT(l->popup),(gpointer*)&p->launcher);
    l->favorites=g_key_file_new();
    g_key_file_load_from_file(l->favorites,"config/favorites.ini",G_KEY_FILE_NONE,NULL);
    gtk_window_set_title(GTK_WINDOW(l->popup),T("xdesx 菜单"));
    g_object_set_data_full(G_OBJECT(l->popup),"launcher",l,launcher_free);
    GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,8), *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
    gtk_container_set_border_width(GTK_CONTAINER(box),12);
    l->search=gtk_search_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(l->search),8);
    g_signal_connect(l->popup,"key-press-event",G_CALLBACK(launcher_find),l);
    gtk_entry_set_placeholder_text(GTK_ENTRY(l->search),T("搜索应用"));
    GtkWidget *search_row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
    gtk_box_pack_start(GTK_BOX(box),search_row,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(search_row),l->search,TRUE,TRUE,0);
    g_autofree char *mode=NULL;
    l->list=g_file_get_contents("config/launcher-view",&mode,NULL,NULL) && !strcmp(mode,"list");
    GtkWidget *pair=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,1);
    gtk_widget_set_name(pair,"view-options");
    GtkWidget *grid_mode=gtk_radio_button_new(NULL);
    GtkWidget *toggle=gtk_radio_button_new_from_widget(GTK_RADIO_BUTTON(grid_mode));
    GtkWidget *views[]={grid_mode,toggle};
    for(int i=0;i<2;i++){
        GtkWidget *symbol=gtk_drawing_area_new();
        const char *hint=i?T("列表视图"):T("网格视图");
        gtk_toggle_button_set_mode(GTK_TOGGLE_BUTTON(views[i]),FALSE);
        atk_object_set_name(gtk_widget_get_accessible(views[i]),hint);
        gtk_widget_set_size_request(symbol,17*p->scale/100,17*p->scale/100);
        gtk_widget_set_valign(symbol,GTK_ALIGN_CENTER);
        g_object_set_data(G_OBJECT(symbol),"list",GINT_TO_POINTER(i));
        g_signal_connect(symbol,"draw",G_CALLBACK(launcher_view_icon),l);
        gtk_container_add(GTK_CONTAINER(views[i]),symbol);
        gtk_box_pack_start(GTK_BOX(pair),views[i],FALSE,FALSE,0);
    }
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(views[l->list?1:0]),TRUE);
    gtk_box_pack_end(GTK_BOX(row),pair,FALSE,FALSE,0);
    g_object_set_data(G_OBJECT(l->popup),"view-switch",toggle);
    g_object_set_data(G_OBJECT(l->popup),"grid-switch",grid_mode);
    const char *categories[]={T("全部"),T("收藏"),"Android","Linux",T("其他设备")};
    const int filters[]={0,4,1,2,3};
    GtkRadioButton *group=NULL;
    for(int i=0;i<5;i++){
        GtkWidget *tab=gtk_radio_button_new_with_label_from_widget(group,categories[i]);
        GtkWidget *label=gtk_bin_get_child(GTK_BIN(tab));
        gtk_label_set_ellipsize(GTK_LABEL(label),PANGO_ELLIPSIZE_END);
        if(!group)group=GTK_RADIO_BUTTON(tab);
        gtk_toggle_button_set_mode(GTK_TOGGLE_BUTTON(tab),FALSE);
        g_object_set_data(G_OBJECT(tab),"tab",GINT_TO_POINTER(filters[i]));
        g_signal_connect(tab,"toggled",G_CALLBACK(choose_tab),l);
        gtk_box_pack_start(GTK_BOX(row),tab,TRUE,TRUE,0);
    }
    GtkWidget *section=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
    gtk_box_pack_start(GTK_BOX(box),section,TRUE,TRUE,0);
    gtk_widget_set_name(row,"category-tabs");
    gtk_box_pack_start(GTK_BOX(section),row,FALSE,FALSE,0);
    GtkWidget *content=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
    gtk_widget_set_name(content,"category-content");
    gtk_box_pack_start(GTK_BOX(section),content,TRUE,TRUE,0);
    GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
    l->scroll=scroll;
    l->views=pair;
    l->tabs=row;
    l->empty=gtk_label_new(NULL);gtk_box_pack_start(GTK_BOX(content),l->empty,FALSE,FALSE,4);
    l->grid=gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(l->grid),GTK_SELECTION_NONE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(l->grid),l->list?1:6);
    g_signal_connect(toggle,"toggled",G_CALLBACK(launcher_view),l);
    gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(l->grid),1);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(l->grid),6*p->scale/100);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(l->grid),(p->flags&DESK_COMPACT?2:6)*p->scale/100);
    gtk_container_set_border_width(GTK_CONTAINER(l->grid),6*p->scale/100);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(l->grid),TRUE);
    gtk_widget_set_valign(l->grid,GTK_ALIGN_START);
    gtk_container_add(GTK_CONTAINER(scroll),l->grid);
    gtk_box_pack_start(GTK_BOX(content),scroll,TRUE,TRUE,0);
    load_apps(l);
    add_linux_tiles(l);
    row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
    gtk_widget_set_name(row,"launcher-footer");
    g_autofree char *model=NULL;
    if(g_file_get_contents("run/xdesx-model",&model,NULL,NULL) && *g_strstrip(model)){
        GtkWidget *device=gtk_label_new(model);
        gtk_label_set_xalign(GTK_LABEL(device),0);
        gtk_label_set_ellipsize(GTK_LABEL(device),PANGO_ELLIPSIZE_END);
        gtk_box_pack_start(GTK_BOX(row),device,TRUE,TRUE,4);
    }
    GtkWidget *settings=gtk_button_new();
    atk_object_set_name(gtk_widget_get_accessible(settings),T("全局设置"));
    int gear_size=(16*p->scale+50)/100;
    l->gear=gtk_image_new();
    update_launcher_gear(l);
    gtk_button_set_image(GTK_BUTTON(settings),l->gear);
    gtk_button_set_always_show_image(GTK_BUTTON(settings),TRUE);
    GtkWidget *exit=gtk_button_new();
    atk_object_set_name(gtk_widget_get_accessible(exit),T("结束桌面"));
    GdkPixbuf *power=gdk_pixbuf_new_from_file_at_scale("share/xdesx/power.png",gear_size,gear_size,TRUE,NULL);
    if(power){
        gtk_button_set_image(GTK_BUTTON(exit),gtk_image_new_from_pixbuf(power));
        gtk_button_set_always_show_image(GTK_BUTTON(exit),TRUE);
        g_object_unref(power);
    } else gtk_button_set_label(GTK_BUTTON(exit),T("结束桌面"));
    if(gtk_image_get_storage_type(GTK_IMAGE(l->gear))==GTK_IMAGE_EMPTY)
        gtk_button_set_label(GTK_BUTTON(settings),T("全局设置"));
    gtk_box_pack_end(GTK_BOX(row),exit,FALSE,FALSE,0);
    gtk_box_pack_end(GTK_BOX(row),settings,FALSE,FALSE,0);
    GtkWidget *widgets=gtk_button_new(),*symbol=gtk_drawing_area_new();
    gtk_widget_set_size_request(symbol,20*p->scale/100,20*p->scale/100);
    g_object_set_data(G_OBJECT(symbol),"glyph",GINT_TO_POINTER(1));
    g_signal_connect(symbol,"draw",G_CALLBACK(desktop_glyph),p);
    gtk_container_add(GTK_CONTAINER(widgets),symbol);
    atk_object_set_name(gtk_widget_get_accessible(widgets),T("桌面小组件"));
    g_signal_connect(widgets,"clicked",G_CALLBACK(widget_manager),p);
    gtk_box_pack_end(GTK_BOX(row),widgets,FALSE,FALSE,0);
    gtk_box_pack_end(GTK_BOX(box),row,FALSE,FALSE,0);
    // On small outputs the tabs and action row can themselves exceed the work area.
    GtkWidget *bounds=gtk_scrolled_window_new(NULL,NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(bounds),GTK_POLICY_AUTOMATIC,GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(bounds),TRUE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(bounds),TRUE);
    gtk_container_add(GTK_CONTAINER(bounds),box);
    gtk_container_add(GTK_CONTAINER(l->popup),bounds);
    gtk_widget_show(bounds);
    l->bounds=bounds;
    size_launcher(l);
    GtkAdjustment *adj=gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
    g_signal_connect(adj,"value-changed",G_CALLBACK(queue_launcher_icons),l);
    g_signal_connect(adj,"changed",G_CALLBACK(queue_launcher_icons),l);
    g_signal_connect(l->grid,"map",G_CALLBACK(queue_launcher_icons),l);
    g_signal_connect_after(l->grid,"size-allocate",G_CALLBACK(launcher_allocated),l);
    g_signal_connect(l->popup,"destroy",G_CALLBACK(launcher_shutdown),l);
    gtk_flow_box_set_filter_func(GTK_FLOW_BOX(l->grid),matches_app,l,NULL);
    g_signal_connect(l->search,"search-changed",G_CALLBACK(filter_apps),l);
    g_signal_connect(l->search,"activate",G_CALLBACK(first_result),l);
    g_signal_connect(settings,"clicked",G_CALLBACK(launcher_settings),l);
    g_signal_connect(exit,"clicked",G_CALLBACK(launcher_exit),l);
    gtk_widget_show_all(box);
    filter_apps(NULL,l);
    gtk_widget_grab_focus(l->search);
    panel_popup(p,GTK_WINDOW(l->popup),button);
    g_signal_connect_after(l->popup,"hide",G_CALLBACK(gtk_widget_destroy),NULL);
}
