// Track normal geometry independently of maximization. Coalesce configure bursts.
// Every screen (panel-state's layout key) has its own memory: in this session per X window (screens), across
// restarts per app (config/layout/<key>/<class hash>, which the window manager reads when a window of the app is mapped).
typedef struct {
    Panel *panel;
    WnckWindow *window;
    char *hash;
    GHashTable *screens; // layout key -> GdkRectangle: the window's last normal frame on that screen
    guint timer;
    int x,y,w,h;
} Placement;
static void remember_geometry(Placement *t,const char *screen,int max) {
    if (t->w<=0 || t->h<=0 || !screen[0]) return;
    GdkRectangle r={t->x,t->y,t->w,t->h};
    GdkRectangle *saved=g_hash_table_lookup(t->screens,screen);
    if (!saved) g_hash_table_insert(t->screens,g_strdup(screen),g_memdup2(&r,sizeof(r)));
    else *saved=r;
    g_autofree char *dir=g_build_filename("config","layout",screen,NULL);
    g_autofree char *file=g_build_filename(dir,t->hash,NULL),*previous=NULL;
    char line[128];
    snprintf(line,sizeof(line),"%d %d %d %d %d",t->x,t->y,t->w,t->h,max);
    // Windows of the same class share this file but have independent in-memory positions.
    if (g_file_get_contents(file,&previous,NULL,NULL) && !strcmp(previous,line)) return;
    if (!previous) g_mkdir_with_parents(dir,0700);
    g_file_set_contents(file,line,-1,NULL);
}
static gboolean save_position(gpointer data) {
    Placement *t=data;
    t->timer=0;
    // A relayout pending: the screen changed and this geometry is the window manager's clamp of it, not the user's. The
    // relayout's own move saves again, then on the new screen.
    if (!t->panel->remember || t->panel->relayout_timer ||
        wnck_window_is_fullscreen(t->window) || wnck_window_is_minimized(t->window)) return G_SOURCE_REMOVE;
    gboolean max=wnck_window_is_maximized(t->window);
    if (!max) wnck_window_get_geometry(t->window,&t->x,&t->y,&t->w,&t->h);
    remember_geometry(t,t->panel->placed,max);
    return G_SOURCE_REMOVE;
}
static void position_changed(WnckWindow *w,Placement *t) {
    if (!t->panel->remember) return;
    if (t->timer) g_source_remove(t->timer);
    t->timer=g_timeout_add(450,save_position,t);
}
static void state_change(WnckWindow *w,WnckWindowState changed,WnckWindowState state,Placement *t) {
    if(changed&(WNCK_WINDOW_STATE_FULLSCREEN|WNCK_WINDOW_STATE_MINIMIZED)) update_fullscreen(t->panel);
    if(changed&(WNCK_WINDOW_STATE_FULLSCREEN|WNCK_WINDOW_STATE_MINIMIZED|
                WNCK_WINDOW_STATE_MAXIMIZED_HORIZONTALLY|WNCK_WINDOW_STATE_MAXIMIZED_VERTICALLY))
        position_changed(w,t);
}
static void free_position(gpointer data) {
    Placement *t=data;
    if (t->timer) g_source_remove(t->timer);
    g_hash_table_destroy(t->screens); g_free(t->hash); g_free(t);
}
static void watch_window(WnckScreen *screen,WnckWindow *w,Panel *p) {
    const char *klass=wnck_window_get_class_group_name(w);
    if (!klass || !*klass || wnck_window_get_window_type(w)!=WNCK_WINDOW_NORMAL || wnck_window_is_skip_tasklist(w)
        || g_object_get_data(G_OBJECT(w),"xdesx-position") || !p->profile[0]) return;
    Placement *t=g_new0(Placement,1);
    t->panel=p; t->window=w; t->hash=g_compute_checksum_for_string(G_CHECKSUM_SHA256,klass,-1);
    t->screens=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,g_free);
    wnck_window_get_geometry(w,&t->x,&t->y,&t->w,&t->h);
    char *line=NULL,*file=g_build_filename("config","layout",p->profile,t->hash,NULL); int maximized=0;
    if (p->remember && g_file_get_contents(file,&line,NULL,NULL) &&
        sscanf(line,"%d %d %d %d %d",&t->x,&t->y,&t->w,&t->h,&maximized)==5) {
        // The window manager restores the frame before mapping. Keep the saved
        // normal bounds when tracking a window that was first mapped maximized.
        if (!wnck_window_is_maximized(w))
            wnck_window_get_geometry(w,&t->x,&t->y,&t->w,&t->h);
    }
    g_free(line); g_free(file);
    g_object_set_data_full(G_OBJECT(w),"xdesx-position",t,free_position);
    g_signal_connect(w,"geometry-changed",G_CALLBACK(position_changed),t);
    g_signal_connect(w,"state-changed",G_CALLBACK(state_change),t);
}

// Keep windows at the same relative place when the X screen changes size. The window manager
// resizes maximized/fullscreen windows itself and only keeps a strip of the others
// visible. GDK emits size-changed while handling the root event, before the frame
// moves the window manager makes in reaction, so wnck still holds the old frame geometry here.
static gboolean relayout_candidate(Panel *p,WnckWindow *w) {
    WnckWindowType type=wnck_window_get_window_type(w);
    if ((type!=WNCK_WINDOW_NORMAL && type!=WNCK_WINDOW_DIALOG && type!=WNCK_WINDOW_UTILITY) ||
        wnck_window_is_minimized(w) || wnck_window_is_fullscreen(w) ||
        wnck_window_is_maximized_horizontally(w) || wnck_window_is_maximized_vertically(w)) return FALSE;
    GtkWidget *popups[]={p->detail_popup,p->quick,p->volume_popup,p->notification_popup,p->launcher};
    for (guint i=0;i<G_N_ELEMENTS(popups);i++) {
        GdkWindow *g=popups[i]?gtk_widget_get_window(popups[i]):NULL;
        if (g && GDK_WINDOW_XID(g)==wnck_window_get_xid(w)) return FALSE;
    }
    return TRUE;
}
static GdkRectangle work_area(Panel *p,int width,int height) {
    GdkRectangle screen={0,0,width,height},area=screen;
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    WnckWorkspace *ws=wnck_screen_get_active_workspace(p->screen);
    long desk=ws?wnck_workspace_get_number(ws):0;
    Atom type; int format; unsigned long n,rest; unsigned char *data=NULL;
    if (XGetWindowProperty(d,DefaultRootWindow(d),XInternAtom(d,"_NET_WORKAREA",False),desk*4,4,False,XA_CARDINAL,
                           &type,&format,&n,&rest,&data)==Success && type==XA_CARDINAL && format==32 && n==4) {
        long *a=(long *)data;
        GdkRectangle r={a[0],a[1],a[2],a[3]};
        if (!gdk_rectangle_intersect(&screen,&r,&area)) area=screen;
    }
    if (data) XFree(data);
    return area;
}
static gboolean relayout_windows(gpointer data) {
    Panel *p=data;
    p->relayout_timer=0;
    GdkScreen *s=gdk_screen_get_default();
    int ow=p->screen_w,oh=p->screen_h,sw=gdk_screen_get_width(s),sh=gdk_screen_get_height(s);
    p->screen_w=sw; p->screen_h=sh;
    // Another screen (layout key) than the windows were placed on: who was on it before this session goes back to
    // its own frame there. The others, and every window on a mere size change, keep their relative place.
    gboolean switched=strcmp(p->placed,p->profile)!=0;
    g_strlcpy(p->placed,p->profile,sizeof(p->placed));
    GdkRectangle a=work_area(p,sw,sh);
    int margin=MAX(4,8*p->scale/100);
    for (GList *l=wnck_screen_get_windows(p->screen);l;l=l->next) {
        WnckWindow *w=l->data;
        GdkRectangle *r=g_object_get_data(G_OBJECT(w),"xdesx-relayout");
        if (!r) continue;
        Placement *t=g_object_get_data(G_OBJECT(w),"xdesx-position");
        GdkRectangle *own=switched && p->remember && t ? g_hash_table_lookup(t->screens,p->placed) : NULL;
        if ((own || ((ow!=sw || oh!=sh) && ow>0 && oh>0)) && a.width>2*margin && a.height>2*margin &&
            relayout_candidate(p,w)) {
            int width=r->width,height=r->height,x,y,cx,cy,cw,ch;
            WnckWindowMoveResizeMask mask=WNCK_WINDOW_CHANGE_X|WNCK_WINDOW_CHANGE_Y;
            if (own) { width=own->width; height=own->height; mask|=WNCK_WINDOW_CHANGE_WIDTH|WNCK_WINDOW_CHANGE_HEIGHT; }
            if (width>a.width) { width=MAX(1,a.width-2*margin); mask|=WNCK_WINDOW_CHANGE_WIDTH; }
            if (height>a.height) { height=MAX(1,a.height-2*margin); mask|=WNCK_WINDOW_CHANGE_HEIGHT; }
            double fx=CLAMP((r->x+r->width/2.)/MAX(1,ow),0,1),fy=CLAMP((r->y+r->height/2.)/MAX(1,oh),0,1);
            x=own ? CLAMP(own->x,a.x,a.x+a.width-width) : CLAMP(a.x+(int)lround(fx*a.width-width/2.),a.x,a.x+a.width-width);
            y=own ? CLAMP(own->y,a.y,a.y+a.height-height) : CLAMP(a.y+(int)lround(fy*a.height-height/2.),a.y,a.y+a.height-height);
            wnck_window_get_geometry(w,&cx,&cy,&cw,&ch);
            // libwnck takes frame geometry and converts it to the client window with
            // _NET_FRAME_EXTENTS; static gravity stops the window manager adding the frame again.
            if (x!=cx || y!=cy || width!=cw || height!=ch)
                wnck_window_set_geometry(w,WNCK_WINDOW_GRAVITY_STATIC,mask,x,y,width,height);
        }
        g_object_set_data(G_OBJECT(w),"xdesx-relayout",NULL);
    }
    return G_SOURCE_REMOVE;
}
// One pass per burst: remember the geometry before the first change, act once
// The window manager and the panel strut have settled on the new size.
static void queue_relayout(Panel *p) {
    if (p->relayout_timer) g_source_remove(p->relayout_timer);
    else for (GList *l=wnck_screen_get_windows(p->screen);l;l=l->next) {
        if (!relayout_candidate(p,l->data)) continue;
        GdkRectangle r;
        wnck_window_get_geometry(l->data,&r.x,&r.y,&r.width,&r.height);
        g_object_set_data_full(G_OBJECT(l->data),"xdesx-relayout",g_memdup2(&r,sizeof(r)),g_free);
    }
    p->relayout_timer=g_timeout_add(500,relayout_windows,p);
}
// panel-state names another screen. Its size change may come before or after this: the frames as they were before
// either (queue_relayout's) are what the windows had on the screen they leave.
static void screen_changed(Panel *p) {
    queue_relayout(p);
    if (!p->remember) return;
    for (GList *l=wnck_screen_get_windows(p->screen);l;l=l->next) {
        GdkRectangle *r=g_object_get_data(G_OBJECT(l->data),"xdesx-relayout");
        Placement *t=g_object_get_data(G_OBJECT(l->data),"xdesx-position");
        if (!r || !t) continue;
        if (t->timer) { g_source_remove(t->timer); t->timer=0; }
        t->x=r->x; t->y=r->y; t->w=r->width; t->h=r->height;
        remember_geometry(t,p->placed,0);
    }
}
static void stop_tracking(Panel *p) {
    if (p->relayout_timer) g_source_remove(p->relayout_timer);
    p->relayout_timer=0;
    for (GList *l=wnck_screen_get_windows(p->screen);l;l=l->next) {
        g_object_set_data(G_OBJECT(l->data),"xdesx-relayout",NULL);
        Placement *t=g_object_get_data(G_OBJECT(l->data),"xdesx-position");
        if(t) { g_signal_handlers_disconnect_by_data(l->data,t);g_object_set_data(G_OBJECT(l->data),"xdesx-position",NULL); }
    }
}
