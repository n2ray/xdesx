/* Title buttons, pointer snapping and accelerators share the same state
 * transitions as requests from the dock and applications. */
static void layout_changed(Client *c, unsigned before) {
    if (resolve(&desk,drag.target)==c) end_drag();
    place(c);
    publish_state(c);
    if ((before^c->layout)&FULL) {
        frame_extents(c->key.xid);
        if (desk.active==c) focus(c,CurrentTime);
    }
    if (c->frame_mapped) {
        round_title(c);
        paint_frame(c);
    }
}

static void set_layout(Client *c, unsigned target) {
    unsigned before=c->layout;
    if (c->fixed) target&=before|FULL; /* a window of one size only gets empty space around it */
    if (before==target) return;
    c->layout=target;
    layout_changed(c,before);
}

/* An application that still runs its event loop answers the ping, even while
 * it asks whether to save. The panel watches the mark and offers to end one
 * that stays silent, and at once one that has no way to be asked. */
static void ask_close(Client *c, Time time) {
    Window w=c->key.xid;
    if (c->can_delete) protocol(w,A(WM_DELETE_WINDOW),time);
    if ((c->can_delete && !c->can_ping) || cardinal(w,A(_XDESX_CLOSE_PENDING),0)) return;
    Time stamp=server_time();
    number(w,A(_XDESX_CLOSE_PENDING),stamp);
    if (c->can_delete) protocol(w,A(_NET_WM_PING),stamp);
}

static void act(Client *c, int action, Time time) {
    if (action==CLOSE_BUTTON) ask_close(c,time);
    if (action==MIN_BUTTON) iconify(c);
    if (action==MAX_BUTTON) set_layout(c,c->layout ? 0 : MAX_H|MAX_V);
    if (action==FULL_BUTTON) {
        if (c->native_full) protocol(c->key.xid,A(_XDESX_NATIVE_FULLSCREEN),time);
        else set_layout(c,c->layout^FULL);
    }
}

static void release_drag(XButtonEvent *e) {
    Client *c=resolve(&desk,drag.target);
    bool snap=c && drag.direction==MOVE && drag.moved && !c->dialog;
    if (c && drag.direction<MOVE) drag_pointer(c,e->x_root,e->y_root,true);
    commit_drag();
    unsigned target=snap ? snap_target(e->x_root,e->y_root) : 0;
    if (target) set_layout(c,target);
}

/* The panel owns menus and the launcher. A request without one does nothing. */
enum { ASK_MENU=1, ASK_LAUNCHER, ASK_DESKTOP };
static void ask_panel(int what, Window w, int x, int y) {
    const unsigned long request[]={what,w,x<0 ? 0 : x,y<0 ? 0 : y};
    put(root,A(_XDESX_PANEL_REQUEST),XA_CARDINAL,request,4);
}

static struct { WindowKey key; int action,x,y; } control;
static int control_at(Client *c, XButtonEvent *e) {
    int w=c->frame_width,h=c->title;
    if (!h || e->x<0 || e->x>=w || e->y<h/8 || e->y>=h) return NO_BUTTON;
    if(c->menu_x && abs(e->x-c->menu_x)<h/3)return MENU_BUTTON;
    int slot=(w-1-e->x)/h;
    return slot<button_count(c) ? slot : NO_BUTTON;
}

static void release_control(XButtonEvent *e) {
    if (e->button==Button3) {
        /* Not on the press: the panel could not grab the pointer for its menu. */
        int part;
        Client *owner=frame_owner(e->window,&part);
        if (owner && !part && owner==desk.active && e->x>=0 && e->x<owner->frame_width && e->y>=0 && e->y<owner->title)
            ask_panel(ASK_MENU,owner->key.xid,e->x_root,e->y_root);
        return;
    }
    Client *c=resolve(&desk,control.key);
    control.key=(WindowKey){0};
    if (c && c==desk.active && e->button==Button1 && c->frame_mapped &&
            e->window==c->frame[0] && control.action==control_at(c,e)){
        if(control.action==MENU_BUTTON)ask_panel(ASK_MENU,c->key.xid,e->x_root,e->y_root);
        else act(c,control.action,e->time);
    }
}

static int frame_direction(Client *c,int part,int y,int root_x,int root_y) {
    Rect r=geometry(&desk,c);
    int span=(c->title+1)/2;
    if (part==0 && (c->layout || y>=c->title/8)) return MOVE;
    bool left=root_x<r.x+r.w/2 && root_x<r.x+span;
    bool right=!left && root_x>=r.x+r.w-span;
    if (part==4 || part==0) return left?0:right?2:1;
    if (part==3) return left?6:right?4:5;
    bool top=root_y<r.y-c->title+span;
    bool bottom=root_y>=r.y+r.h-span;
    return part==1 ? (top?0:bottom?6:7) : (top?2:bottom?4:3);
}

static void frame_hover(Window w,int y,int root_x,int root_y) {
    int part;
    Client *c=frame_owner(w,&part);
    if (!c) return;
    int dir=frame_direction(c,part,y,root_x,root_y);
    if (dir!=c->hover_dir[part]) {
        XDefineCursor(display,w,dir==MOVE ? None : resize_cursor[dir]);
        c->hover_dir[part]=dir;
    }
}

static bool press_frame(XButtonEvent *e) {
    int part;
    Client *c=frame_owner(e->window,&part);
    if (!c) return false;
    focus(c,e->time);
    if (c!=desk.active || e->button!=Button1) return true;
    int dir=frame_direction(c,part,e->y,e->x_root,e->y_root);
    if (part==0) {
        int action=control_at(c,e);
        if (action!=NO_BUTTON) {
            control.key=c->key;
            control.action=action;
            control.x=e->x_root;
            control.y=e->y_root;
            return true;
        }
        if (dir==MOVE) {
            static WindowKey last;
            static Time pressed;
            static int x,y;
            if (resolve(&desk,last)==c && (uint32_t)(e->time-pressed)<350 &&
                    abs(e->x_root-x)<6 && abs(e->y_root-y)<6 && !c->dialog) {
                last=(WindowKey){0};
                act(c,MAX_BUTTON,e->time);
                return true;
            }
            last=c->key;
            pressed=e->time;
            x=e->x_root; y=e->y_root;
        }
    }
    begin_drag(c,dir,e->x_root,e->y_root,Button1);
    return true;
}

static unsigned alt_mask, super_mask;

/* Alt with the left button moves a window from anywhere, with the right one
 * it resizes the nearest corner. Everything else gets its click back. A shared
 * Mac keeps it too, Option with a click has a meaning there. */
static bool press_alt(XButtonEvent *e) {
    if (e->window!=root || !(e->state & alt_mask)) return false;
    if (!e->subwindow) {
        XAllowEvents(display,ReplayPointer,e->time);
        return false;
    }
    Client *c=find(&desk,e->subwindow);
    if (!c) c=frame_owner(e->subwindow,NULL);
    if (!focusable(c) || c->mac || (c->layout & FULL) || stack_rank(c,NULL)==RANK_DOCK_CHILD) {
        XAllowEvents(display,ReplayPointer,e->time);
        return true;
    }
    XAllowEvents(display,AsyncPointer,e->time);
    end_cycle(true);
    focus(c,e->time);
    if (c!=desk.active) return true;
    Rect r=geometry(&desk,c);
    bool right=e->x_root>=r.x+r.w/2, bottom=e->y_root>=r.y+r.h/2;
    begin_drag(c,e->button==Button1 ? MOVE : bottom ? (right ? 4 : 6) : (right ? 2 : 0),
               e->x_root,e->y_root,e->button);
    return true;
}

static unsigned modifier_for(XModifierKeymap *map, KeySym sym, unsigned fallback) {
    KeyCode key=XKeysymToKeycode(display,sym);
    if (map && key) for (int i=0;i<8*map->max_keypermod;i++)
        if (map->modifiermap[i]==key) return 1u<<(i/map->max_keypermod);
    return fallback;
}

static void grab_shortcuts(void) {
    XUngrabKey(display,AnyKey,AnyModifier,root);
    XModifierKeymap *map=XGetModifierMapping(display);
    alt_mask=modifier_for(map,XK_Alt_L,Mod1Mask);
    super_mask=modifier_for(map,XK_Super_L,Mod4Mask);
    unsigned num=modifier_for(map,XK_Num_Lock,Mod2Mask);
    if (map) XFreeModifiermap(map);
    const struct { KeySym sym; unsigned mask; } keys[]={
        {XK_Tab,alt_mask},{XK_Tab,alt_mask|ShiftMask},{XK_F4,alt_mask},
        {XK_Left,super_mask},{XK_Right,super_mask},{XK_Up,super_mask},{XK_Down,super_mask},
        {XK_d,super_mask},{XK_F11,super_mask},{XK_F11,alt_mask},{XK_F7,alt_mask},{XK_F8,alt_mask},
        {XK_space,alt_mask},{XK_F1,alt_mask}
    };
    for (size_t i=0;i<sizeof(keys)/sizeof(*keys);i++) {
        KeyCode code=XKeysymToKeycode(display,keys[i].sym);
        if (!code) continue;
        for (int j=0;j<4;j++) XGrabKey(display,code,keys[i].mask |
                (j&1 ? LockMask : 0) | (j&2 ? num : 0),root,False,GrabModeAsync,GrabModeAsync);
    }
    XUngrabButton(display,AnyButton,AnyModifier,root);
    for (int j=0;j<8;j++) XGrabButton(display,j&4 ? Button3 : Button1,alt_mask |
            (j&1 ? LockMask : 0) | (j&2 ? num : 0),root,False,ButtonPressMask|ButtonReleaseMask,
            GrabModeSync,GrabModeAsync,None,None);
}

static void shortcut(XKeyEvent *key) {
    KeySym sym=XLookupKeysym(key,0);
    if (key->type==KeyRelease) {
        if (sym==XK_Alt_L || sym==XK_Alt_R) end_cycle(false);
        return;
    }
    if (sym==XK_Tab && (key->state & alt_mask)) {
        switch_window((key->state & ShiftMask)!=0);
        return;
    }
    if (cycle.active) {
        if (sym==XK_Escape) end_cycle(true);
        return;
    }
    if (sym==XK_d) {
        if (key->state & super_mask) show_desktop(!desk.showing);
        return;
    }
    Client *c=desk.active;
    if ((key->state & alt_mask) && (sym==XK_F1 || sym==XK_space)) {
        /* Let go of the key first, the panel grabs the keyboard for a menu. */
        XUngrabKeyboard(display,key->time);
        if (sym==XK_F1) ask_panel(ASK_LAUNCHER,None,0,0);
        else if (c && switchable(&desk,c)) {
            Rect r=geometry(&desk,c);
            ask_panel(ASK_MENU,c->key.xid,r.x+c->shadow.left,r.y+c->shadow.top);
        }
        return;
    }
    if (!c) return;
    if (key->state & alt_mask) {
        if (sym==XK_F4) act(c,CLOSE_BUTTON,key->time);
        else if (sym==XK_F11) act(c,FULL_BUTTON,key->time);
        else if (sym==XK_F7 || sym==XK_F8)
            begin_drag(c,sym==XK_F7 ? KEY_MOVE : KEY_SIZE,0,0,0);
    } else if (key->state & super_mask) {
        if (sym==XK_F11) act(c,FULL_BUTTON,key->time);
        else if (sym==XK_Down && c->layout && (c->dialog || !(c->layout & TILED) || (c->layout & FULL)))
            set_layout(c,0);
        else if (!(c->layout & FULL) && !c->dialog) {
            if (sym==XK_Down && !c->layout) iconify(c);
            else set_layout(c,tile_step(c->layout,sym==XK_Left ? -1 : sym==XK_Right,sym==XK_Up ? -1 : 1));
        }
    }
}
