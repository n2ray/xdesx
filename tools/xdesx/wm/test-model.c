#include "model.h"
#include <assert.h>
#include <stdio.h>

static void check(Rect r, int x, int y, int w, int h) {
    assert(r.x == x && r.y == y && r.w == w && r.h == h);
}

static void replay(uint64_t session) {
    Desktop d = {.session=session, .screen={0,0,2560,1600}, .work={0,40,2560,1560}};
    int pad = (int)(session % 10);
    int panel = (int)(session / 10) + 32;
    Rect normal = {50+pad,66,1000,700};
    Client *dock = attach(&d, 7, normal, DOCK);
    Client *a = attach(&d, 12, normal, APP), *b = attach(&d, 13, normal, APP);
    assert(a && b && dock && !attach(&d, 12, normal, APP));
    set_active(&d, a);
    set_active(&d, b);
    set_active(&d, dock);
    assert(d.active == b);
    change_layout(a, 1, MAX_H | MAX_V);
    change_layout(a, 1, MAX_H | MAX_V);
    check(geometry(&d,a), 0,40,2560,1560);
    a->shadow = (Insets){pad,9,10,11};
    change_layout(a, 2, FULL);
    check(geometry(&d,a), -pad,-10,2569+pad,1621);
    d.screen = (Rect){0,0,1280,720};
    d.work = (Rect){0,panel,1280,720-panel};
    a->shadow = (Insets){0};
    check(geometry(&d,a), 0,0,1280,720);
    /* Reach the same final state through both legal orderings. */
    if (session % 2) {
        change_layout(a, 0, FULL);
        check(geometry(&d,a), 0,panel,1280,720-panel);
        change_layout(a, 0, MAX_V);
    } else {
        change_layout(a, 0, MAX_V);
        check(geometry(&d,a), 0,0,1280,720);
        change_layout(a, 0, FULL);
    }
    check(geometry(&d,a), 0,66,1280,700);
    change_layout(a, 0, MAX_H);
    check(geometry(&d,a), 50+pad,66,1000,700);

    Client *popup = attach(&d, 17, normal, APP);
    popup->parent = a->key;
    set_active(&d, popup);
    assert(next_focus(&d,popup) == a);
    popup->modal=true;
    assert(modal_target(&d,a)==popup && modal_target(&d,b)==b);
    assert(cycle_client(&d,b,false)==popup && cycle_client(&d,b,true)==popup);
    popup->modal=false;
    /* Most recent first: popup, b, a. */
    assert(cycle_client(&d,NULL,false)==popup && cycle_client(&d,popup,false)==b);
    assert(cycle_client(&d,b,false)==a && cycle_client(&d,a,false)==popup);
    assert(cycle_client(&d,popup,true)==a && cycle_client(&d,a,true)==b);
    b->skip_switch=true;
    assert(cycle_client(&d,popup,false)==a && cycle_client(&d,b,false)==a);
    b->skip_switch=false;
    a->title=40;
    d.work=(Rect){0,46,1505,674};
    a->layout=TILE_LEFT;
    check(geometry(&d,a),0,86,752,634);
    a->layout=TILE_RIGHT;
    check(geometry(&d,a),752,86,753,634);
    a->layout=TILE_LEFT|TILE_TOP;
    check(geometry(&d,a),0,86,752,297);
    a->layout=TILE_RIGHT|TILE_BOTTOM;
    check(geometry(&d,a),752,423,753,297);
    a->layout=tile_step(a->layout,1,0);
    assert(a->layout==TILE_RIGHT);
    change_layout(a,1,FULL);
    check(geometry(&d,a),0,0,1280,720);
    change_layout(a,0,FULL);
    check(geometry(&d,a),752,86,753,634);
    change_layout(a,1,MAX_H|MAX_V);
    check(geometry(&d,a),0,86,1505,634);
    change_layout(a,0,MAX_H|MAX_V);
    check(geometry(&d,a),50+pad,66,1000,700);
    WindowKey old = a->key;
    detach(&d,a);
    a = attach(&d,12,normal,APP);
    assert(!resolve(&d,old) && resolve(&d,a->key)==a);
    WindowKey other = a->key;
    other.session++;
    assert(!resolve(&d,other));
    assert(next_focus(&d,popup) == b);
    b->iconic = true;
    assert(next_focus(&d,popup) == a);
    a->iconic = true;
    assert(!next_focus(&d,popup));
    while (d.first) detach(&d,d.first);
    assert(!d.count && !d.active);
}

static void steps(void) {
    const unsigned max=MAX_H|MAX_V, left=TILE_LEFT, right=TILE_RIGHT, top=TILE_TOP, bottom=TILE_BOTTOM;
    const struct { unsigned from; int dx, dy; unsigned to; } path[]={
        {0,-1,0,left}, {max,1,0,right}, {left,1,0,right}, {left,-1,0,left},
        {left,0,-1,left|top}, {left|top,1,0,right|top}, {right|top,1,0,right},
        {left|top,0,1,left}, {left,0,1,left|bottom}, {left|bottom,0,-1,left},
        {left|top,0,-1,max}, {left|bottom,0,1,0}, {0,0,-1,max}, {max,0,1,0}
    };
    for (size_t i=0;i<sizeof(path)/sizeof(*path);i++)
        assert(tile_step(path[i].from,path[i].dx,path[i].dy)==path[i].to);
}

int main(void) {
    steps();
    for (uint64_t i=1; i<=100; ++i) replay(i);
    puts("WM model: 100 replays passed");
}
