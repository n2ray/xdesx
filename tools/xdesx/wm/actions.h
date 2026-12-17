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
    if (before==target) return;
    c->layout=target;
    layout_changed(c,before);
}

static void act(Client *c, int action, Time time) {
    if (action==CLOSE_BUTTON && c->can_delete)
        protocol(c->key.xid,A(WM_DELETE_WINDOW),time);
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
    if (!snap) return;
    int edge=(panel_scale*6+50)/100;
    if (e->x_root<=desk.work.x+edge) set_layout(c,TILE_LEFT);
    else if (e->x_root>=desk.work.x+desk.work.w-edge-1) set_layout(c,TILE_RIGHT);
    else if (e->y_root<=desk.work.y+edge) set_layout(c,MAX_H|MAX_V);
}

static struct { WindowKey key; int action; } control;
static int control_at(Client *c, XButtonEvent *e) {
    int w=c->frame_width,h=c->title;
    if (!h || e->x<0 || e->x>=w || e->y<h/8 || e->y>=h) return NO_BUTTON;
    int slot=(w-1-e->x)/h;
    return slot<button_count(c) ? slot : NO_BUTTON;
}

static void release_control(XButtonEvent *e) {
    Client *c=resolve(&desk,control.key);
    control.key=(WindowKey){0};
    if (c && c==desk.active && e->button==Button1 && c->frame_mapped &&
            e->window==c->frame[0] && control.action==control_at(c,e))
        act(c,control.action,e->time);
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
        {XK_d,super_mask},{XK_F11,super_mask},{XK_F11,alt_mask},{XK_F7,alt_mask},{XK_F8,alt_mask}
    };
    for (size_t i=0;i<sizeof(keys)/sizeof(*keys);i++) {
        KeyCode code=XKeysymToKeycode(display,keys[i].sym);
        if (!code) continue;
        for (int j=0;j<4;j++) XGrabKey(display,code,keys[i].mask |
                (j&1 ? LockMask : 0) | (j&2 ? num : 0),root,False,GrabModeAsync,GrabModeAsync);
    }
}

static struct { bool active, restore_icon; WindowKey start, current; } cycle;

static void end_cycle(bool cancel) {
    if (!cycle.active) return;
    cycle.active=false;
    XUngrabKeyboard(display,CurrentTime);
    if (cancel) {
        Client *c=resolve(&desk,cycle.current);
        if (cycle.restore_icon && c) iconify(c);
        Client *original=resolve(&desk,cycle.start);
        if (original) focus(original,CurrentTime);
    }
}

static bool alt_down(void) {
    char keys[32];
    XQueryKeymap(display,keys);
    KeyCode left=XKeysymToKeycode(display,XK_Alt_L), right=XKeysymToKeycode(display,XK_Alt_R);
    return (keys[left/8]&(1<<(left%8))) || (keys[right/8]&(1<<(right%8)));
}

static void switch_window(bool reverse) {
    Client *next=cycle_client(&desk,desk.active,reverse);
    if (!next) return;
    if (!cycle.active) {
        if (XGrabKeyboard(display,root,False,GrabModeAsync,GrabModeAsync,CurrentTime)!=GrabSuccess)
            return;
        cycle.active=true;
        cycle.start=desk.active ? desk.active->key : (WindowKey){0};
        cycle.restore_icon=false;
    } else if (cycle.restore_icon) {
        Client *last=resolve(&desk,cycle.current);
        if (last) iconify(last);
    }
    cycle.restore_icon=next->iconic;
    cycle.current=next->key;
    focus(next,CurrentTime);
    /* A quick release may have reached the server before our active grab. */
    if (!alt_down()) end_cycle(false);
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
    if (!c) return;
    if (key->state & alt_mask) {
        if (sym==XK_F4) act(c,CLOSE_BUTTON,key->time);
        else if (sym==XK_F11) act(c,FULL_BUTTON,key->time);
        else if (sym==XK_F7 || sym==XK_F8)
            begin_drag(c,sym==XK_F7 ? KEY_MOVE : KEY_SIZE,0,0,0);
    } else if (key->state & super_mask) {
        if (sym==XK_F11) act(c,FULL_BUTTON,key->time);
        else if (sym==XK_Down && c->layout) set_layout(c,0);
        else if (!(c->layout & FULL) && !c->dialog) {
            if (sym==XK_Left) set_layout(c,TILE_LEFT);
            if (sym==XK_Right) set_layout(c,TILE_RIGHT);
            if (sym==XK_Up) set_layout(c,MAX_H|MAX_V);
            if (sym==XK_Down) iconify(c);
        }
    }
}
