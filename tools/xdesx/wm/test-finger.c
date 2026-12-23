/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>
#include "../../../lorie/src/main/cpp/lorie/finger-hit.h"

static FingerHit frame(int x,int y,float scale) {
    return finger_frame(1,x,y,scale,100,100,500,40,400,4,100,true);
}
int main(void) {
    for (int i=1;i<=6;i++) {
        float s=i/2.f;
        int outside=8*s,corner=12*s;
        for(int x=0;x<2;x++) for(int y=0;y<2;y++) {
            FingerHit h=frame(x?600+corner:100-corner,y?400+corner:100-corner,s);
            assert(h.kind==FINGER_CORNER && h.x==(x?599:100) && h.y==(y?400:99));
        }
        assert(frame(100-outside,250,s).kind==FINGER_X);
        assert(frame(600+outside-1,250,s).kind==FINGER_X);
        assert(frame(300,100-outside,s).kind==FINGER_Y);
        assert(frame(300,400+outside-1,s).kind==FINGER_Y);
        assert(!frame(300,400+outside,s).kind);
        assert(!frame(100-outside-1,250,s).kind);
        assert(!frame(300,200,s).kind);
        assert(frame(300,119,s).kind==FINGER_TITLE);
        assert(frame(590,112,s).kind==FINGER_BUTTON);
        assert(!finger_frame(1,99,220,s,100,100,500,40,400,4,0,false).kind);
    }
    FingerHit close=frame(560,120,1), max=frame(559,120,1);
    assert(close.left==560 && close.right==600 && max.right==560);
    assert(frame(521,120,1).left==515 && frame(519,120,1).right==525);
    int32_t controls[]={8,8,24,24,48,8,24,24,88,8,-24,24};
    FingerHit a=finger_controls(1,39,20,1,0,0,controls,12);
    FingerHit b=finger_controls(1,41,20,1,0,0,controls,12);
    assert(a.kind==FINGER_CONTROL && b.kind==FINGER_CONTROL && a.x<32 && b.x>=48);
    assert(a.right==46 && b.left==34 && b.right==80);
    assert(!finger_controls(1,89,20,1,0,0,controls,12).kind);
    assert(!finger_controls(1,84,20,1,0,0,controls,12).kind);
    puts("Finger targets: edges, corners, scale, protected and dynamic controls passed");
}
