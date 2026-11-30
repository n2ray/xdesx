// Build: cc test-window-wheel.c $(pkg-config --cflags --libs x11 xi) && ./a.out
#include <assert.h>
#include <stdint.h>
#include <string.h>
static struct {unsigned op,x,y;} packets[8];
static int count;
static int event(int fd, unsigned op, unsigned x, unsigned y) {
    (void)fd;
    packets[count].op=op; packets[count].x=x; packets[count++].y=y;
    return 1;
}
#include "../../lorie-app/src/main/assets/xdesx/window-wheel.h"

int main(void) {
    struct window_wheel state={.source=10,.axis={2,3},.increment={1,1},.last={82,912},.baseline=30};
    unsigned char mask=12;
    double values[]={82.125,911.75};
    XIDeviceEvent e={.sourceid=10,.serial=31,.evtype=XI_Motion,.event_x=14,.event_y=25,
                     .valuators={.mask_len=1,.mask=&mask,.values=values}};
    assert(window_wheel_event(-1,&state,&e) && count==2);
    float h,v;
    memcpy(&h,&packets[0].y,sizeof(h)); memcpy(&v,&packets[1].y,sizeof(v));
    assert(h==.125f && v==-.25f);
    assert(packets[0].op==12 && packets[1].op==13 && packets[1].x==(14u<<16|25u));
    e.evtype=XI_ButtonPress; e.flags=XIPointerEmulated; e.detail=4;
    assert(window_wheel_event(-1,&state,&e) && count==2);
    e.evtype=XI_ButtonRelease;
    assert(window_wheel_event(-1,&state,&e) && count==2);
    e.sourceid=20; e.flags=0; e.evtype=XI_ButtonPress;
    assert(window_wheel_event(-1,&state,&e) && packets[2].op==20);
    e.detail=1;
    assert(window_wheel_event(-1,&state,&e) && packets[3].op==17);
    e.sourceid=10; e.evtype=XI_Motion; e.serial=29; values[0]=60; values[1]=890;
    assert(window_wheel_event(-1,&state,&e) && count==4);
    assert(state.last[0]==82.125 && state.last[1]==911.75);
    mask=3; e.serial=31;
    assert(window_wheel_event(-1,&state,&e) && count==5 && packets[4].op==6);
}
