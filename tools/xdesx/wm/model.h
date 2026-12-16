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
enum Layout { MAX_H = 1, MAX_V = 2, FULL = 4 };

typedef struct Client {
    struct Client *next;                 /* initial mapping order, not Z order */
    WindowKey key, parent;
    Rect normal;                         /* client geometry before max/full */
    Insets shadow;
    enum Role role;
    unsigned layout, pending_unmaps;
    bool iconic, no_input, direct_input, take_focus, can_delete;
    uint64_t last_focus;
} Client;

typedef struct {
    uint64_t session, serial, focus_clock;
    Rect screen, work;
    Client *first, *active;
    size_t count;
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

static inline Rect geometry(const Desktop *d, const Client *c) {
    Rect r = c->normal;
    const Insets s = c->shadow;
    if (c->layout & FULL)
        return (Rect){-s.left, -s.top, d->screen.w+s.left+s.right, d->screen.h+s.top+s.bottom};
    if (c->layout & MAX_H) { r.x = d->work.x; r.w = d->work.w; }
    if (c->layout & MAX_V) { r.y = d->work.y; r.h = d->work.h; }
    return r;
}

/* EWMH state requests operate on a set. A duplicated toggle is still one toggle. */
static inline void change_layout(Client *c, long action, unsigned mask) {
    if (action == 0) c->layout &= ~mask;
    if (action == 1) c->layout |= mask;
    if (action == 2) c->layout ^= mask;
}

#endif
