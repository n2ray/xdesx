// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

/** Thumb zones reference physical controls. Apply the layout's HID bindings only after folding all fingers. */
final class GamepadGestures {
    private static final int[] FACES = {
        GamepadLayout.index("a"), GamepadLayout.index("b"), GamepadLayout.index("x"), GamepadLayout.index("y")
    };

    static final class Link {
        int controls;
        float x, y, ux, uy, half, radius;

        boolean contains(float px, float py, int held) {
            float dx=px-x, dy=py-y, margin=held==controls ? .12f*radius : 0;
            return Math.abs(dx*ux + dy*uy) <= half+margin && Math.abs(dx*uy - dy*ux) <= radius+margin;
        }
    }

    private final float[][] boxes=new float[4][4];
    private final float[] tmp=new float[4];
    final Link[] links=new Link[6];
    int count;

    GamepadGestures() {
        for (int i=0;i<links.length;i++) links[i]=new Link();
    }

    private static float distance(float[] a,float[] b) {
        float dx=a[0]-b[0], dy=a[1]-b[1];
        return (float)Math.sqrt(dx*dx+dy*dy);
    }

    /** Reject diagonals across a cluster even when the buttons are enlarged or rearranged. */
    private boolean adjacent(float[] a,float[] b,float length) {
        for (float[] c:boxes)
            if (c!=a && c!=b && c[2]>0 && distance(a,c)<length && distance(b,c)<length) return false;
        return true;
    }

    void arrange(GamepadLayout l,float w,float h,float factor) {
        count=0;
        if (!l.dualKeys || w<=0 || h<=0) return;
        for (int i=0;i<FACES.length;i++) {
            int k=FACES[i];
            l.box(k,w,h,factor,boxes[i]);
            if (l.hidden[k]) boxes[i][2]=0;
        }
        for (int i=0;i<FACES.length;i++) for (int j=i+1;j<FACES.length;j++) {
            float[] a=boxes[i], b=boxes[j];
            float r=Math.min(a[2],b[2]);
            int first=l.buttonMask(FACES[i]), second=l.buttonMask(FACES[j]);
            if (r<=0 || first==second || Integer.bitCount(first)!=1 || Integer.bitCount(second)!=1) continue;
            float length=distance(a,b), gap=length-a[2]-b[2];
            if (gap>r || gap<-.28f*r || !adjacent(a,b,length)) continue;
            Link link=links[count];
            link.controls=(1<<FACES[i]) | (1<<FACES[j]);
            link.ux=(b[0]-a[0])/length;
            link.uy=(b[1]-a[1])/length;
            link.x=a[0]+link.ux*(a[2]+gap*.5f);
            link.y=a[1]+link.uy*(a[2]+gap*.5f);
            int hit=l.hit(link.x,link.y,w,h,factor,false,tmp);
            if (hit>=0 && hit!=FACES[i] && hit!=FACES[j]) continue;
            link.half=Math.max(.18f*r,gap*.5f+.06f*r);
            link.radius=.41f*r;
            count++;
        }
    }

    /** -1 for a non-face control, 0 for empty space, otherwise a bit for each held face control. */
    int faces(GamepadLayout layout,int hit,float x,float y,int held) {
        if (hit>=0 && (!GamepadLayout.CONTROLS[hit].face() || layout.buttonMask(hit)==0)) return -1;
        for (int i=0;i<count;i++) {
            Link link=links[i];
            if ((hit<0 || (link.controls & (1<<hit))!=0) && link.contains(x,y,held)) return link.controls;
        }
        return hit<0 ? 0 : 1<<hit;
    }

    static int buttons(GamepadLayout layout,int faces) {
        int mask=0;
        for (;faces!=0;faces&=faces-1) mask|=layout.buttonMask(Integer.numberOfTrailingZeros(faces));
        return mask;
    }

    /** In fighting mode, widen diagonals and let the thumb turn past a boundary before changing direction. */
    static int hat(float dx,float dy,float radius,boolean fighting,int previous) {
        if (!fighting) return GamepadLayout.hat(dx,dy,radius);
        float dead=radius*(previous==GamepadHid.HAT_NONE ? .18f : .14f);
        if (dx*dx+dy*dy<dead*dead) return GamepadHid.HAT_NONE;
        double angle=Math.toDegrees(Math.atan2(dx,-dy))+360;
        if (previous!=GamepadHid.HAT_NONE && Math.abs((angle-previous*45+540)%360-180)
                <= ((previous&1)==0 ? 23 : 29)) return previous;
        int quadrant=(int)(angle/90);
        double offset=angle%90;
        return (quadrant*2+(offset<19.5 ? 0 : offset>70.5 ? 2 : 1))%8;
    }
}
