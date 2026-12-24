#ifndef XDESX_WM_MODEL_H
#define XDESX_WM_MODEL_H

/* Single owner: the desktop's X event loop. Never hand a Client pointer to an
 * asynchronous consumer. XIDs can be reused even within a single session. */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

typedef struct { int x, y, w, h; } Rect;
typedef struct { int left, right, top, bottom; } Insets;
typedef struct { uint64_t session, serial; unsigned long xid; } WindowKey;
enum Role { APP, DOCK, BACKGROUND };
/* A quarter is a side together with the top or the bottom. */
enum Layout { MAX_H = 1, MAX_V = 2, FULL = 4, TILE_LEFT = 8, TILE_RIGHT = 16, TILE_TOP = 32, TILE_BOTTOM = 64,
              TILED = TILE_LEFT | TILE_RIGHT | TILE_TOP | TILE_BOTTOM };

typedef struct Client {
    struct Client *next;                 /* initial mapping order, not Z order */
    WindowKey key, parent;
    Rect normal;                         /* client geometry before max/full */
    Rect preferred;                      /* normal geometry before an output shrank */
    Insets shadow;
    enum Role role;
    unsigned layout, pending_unmaps;
    bool iconic, no_input, direct_input, take_focus, can_delete, can_ping;
    bool fixed, urgent;                  /* one size only; its XUrgencyHint is set */
    bool attention;                      /* asked for focus and did not get it */
    bool above, swept;                   /* swept: minimized by "show desktop" */
    bool modal, skip_switch, dialog, settings, native_full, mac, csd;
    bool keep_requested_width;           /* frameless client with an unreported minimum */
    int title;                           /* title height, retained in fullscreen */
    unsigned long frame[5]; /* title, left, right, bottom, top */
    unsigned long frame_style[3];
    unsigned long touch_frame[4];
    int hover_dir[5];
    int frame_width, frame_height, menu_x;
    int icon_size;
    unsigned long icon_pixmap, icon_bg;
    uint32_t *frame_icon;
    bool frame_mapped, grips_mapped;
    unsigned long thumb;                 /* pixmap for the window list, or 0 */
    int thumb_w, thumb_h;
    uint64_t last_focus;
} Client;

typedef struct {
    uint64_t session, serial, focus_clock;
    Rect screen, work;
    Client *first, *active;
    size_t count;
    bool showing;                        /* the desktop, with windows swept aside */
} Desktop;

static inline Client *find(const Desktop *d, unsigned long id) {
    for (Client *c = d->first; c; c = c->next)
        if (c->key.xid == id) return c;
    return NULL;
}

static inline Client *resolve(const Desktop *d, WindowKey key) {
    if (!key.xid || key.session != d->session) return NULL;
    Client *c = find(d, key.xid);
    return c && c->key.serial == key.serial ? c : NULL;
}

static inline Client *attach(Desktop *d, unsigned long xid, Rect rect, enum Role role) {
    if (!xid || find(d, xid)) return NULL;
    Client *c = calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->key = (WindowKey){d->session, ++d->serial, xid};
    c->normal = rect;
    c->role = role;
    c->direct_input = true;
    Client **tail = &d->first;
    while (*tail) tail = &(*tail)->next;
    *tail = c;
    d->count++;
    return c;
}

static inline void detach(Desktop *d, Client *c) {
    Client **item = &d->first;
    while (*item && *item != c) item = &(*item)->next;
    if (!*item) return;
    if (d->active == c) d->active = NULL;
    *item = c->next;
    d->count--;
    free(c->frame_icon);
    free(c);
}

static inline bool focusable(const Client *c) {
    return c && !c->iconic && !c->no_input && c->role == APP;
}

static inline Client *next_focus(const Desktop *d, const Client *leaving) {
    Client *p = leaving ? resolve(d, leaving->parent) : NULL;
    if (p != leaving && focusable(p)) return p;
    Client *best = NULL;
    for (Client *c = d->first; c; c = c->next)
        if (c != leaving && focusable(c) && (!best || c->last_focus > best->last_focus)) best = c;
    return best;
}

static inline void set_active(Desktop *d, Client *c) {
    if (c && !focusable(c)) return;
    d->active = c;
    if (c) c->last_focus = ++d->focus_clock;
}

/* Transient hints can form a cycle or outlive the original owner. Only a
 * mapped, focusable modal child can displace an activation request. */
static inline Client *modal_target(const Desktop *d, Client *c) {
    for (size_t depth=0; c && depth<d->count; ++depth) {
        Client *best = NULL;
        for (Client *p=d->first; p; p=p->next) {
            if (!p->modal || !focusable(p) || p->parent.xid!=c->key.xid ||
                p->parent.serial!=c->key.serial || p->parent.session!=c->key.session) continue;
            if (!best || p->last_focus>=best->last_focus) best=p;
        }
        if (!best) break;
        c=best;
    }
    return c;
}

static inline bool switchable(const Desktop *d, Client *c) {
    return c->role==APP && !c->no_input && !c->skip_switch && modal_target(d,c)==c;
}

static inline bool newer(const Client *a, const Client *b) {
    return a->last_focus!=b->last_focus ? a->last_focus>b->last_focus : a->key.serial>b->key.serial;
}

/* Most recently used first. Nothing is focused before the gesture ends, so
 * the order holds still and reversing the direction retraces the same path. */
static inline Client *cycle_client(const Desktop *d, Client *current, bool reverse) {
    Client *next=NULL, *wrap=NULL;
    for (Client *c=d->first; c; c=c->next) {
        if (c==current || !switchable(d,c)) continue;
        if (current && newer(c,current)==reverse && (!next || newer(c,next)!=reverse)) next=c;
        if (!wrap || newer(c,wrap)!=reverse) wrap=c;
    }
    return next ? next : wrap;
}

static inline int title_height(const Desktop *d, const Client *c) {
    return (c->layout & FULL) || d->work.h <= c->title ? 0 : c->title;
}

static inline Rect geometry(const Desktop *d, const Client *c) {
    Rect r = c->normal;
    const Insets s = c->shadow;
    if (c->layout & FULL)
        return (Rect){-s.left, -s.top, d->screen.w+s.left+s.right, d->screen.h+s.top+s.bottom};
    int title = title_height(d,c);
    if ((c->layout & TILED) && d->work.w>1) {
        int split=d->work.w/2, half=d->work.h/2;
        r=d->work;
        if (c->layout & TILE_RIGHT) { r.x+=split; r.w-=split; }
        else r.w=split;
        if (c->layout & TILE_BOTTOM) { r.y+=half; r.h-=half; }
        else if (c->layout & TILE_TOP) r.h=half;
        r.y+=title;
        r.h=r.h>title ? r.h-title : 1;
        return r;
    }
    if (c->layout & MAX_H) { r.x = d->work.x; r.w = d->work.w; }
    if (c->layout & MAX_V) { r.y = d->work.y+title; r.h = d->work.h-title; }
    return r;
}

/* Arrow keys walk between halves, quarters, the whole work area and the
 * normal size. The arrow towards a quarter's own side widens it to the half. */
static inline unsigned tile_step(unsigned layout, int dx, int dy) {
    unsigned side=layout&(TILE_LEFT|TILE_RIGHT), row=layout&(TILE_TOP|TILE_BOTTOM);
    if (dx) {
        unsigned want=dx<0 ? TILE_LEFT : TILE_RIGHT;
        return side==want ? want : want|row;
    }
    unsigned want=dy<0 ? TILE_TOP : TILE_BOTTOM;
    if (side && row!=want) return row ? side : side|want;
    return dy<0 ? MAX_H|MAX_V : 0;
}

/* EWMH state requests operate on a set. A duplicated toggle is still one toggle. */
static inline void change_layout(Client *c, long action, unsigned mask) {
    if ((mask & (MAX_H|MAX_V)) && (action == 1 || action == 2)) c->layout &= ~TILED;
    if (action == 0) c->layout &= ~mask;
    if (action == 1) c->layout |= mask;
    if (action == 2) c->layout ^= mask;
}

#endif
