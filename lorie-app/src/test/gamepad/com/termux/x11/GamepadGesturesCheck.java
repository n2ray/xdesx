// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

public final class GamepadGesturesCheck {
    private static void check(boolean ok,String message) {
        if (!ok) throw new AssertionError(message);
    }

    private static int faces(GamepadGestures zones,GamepadLayout l,float x,float y,int held) {
        int hit=l.hit(x,y,2200,1000,1,false,new float[4]);
        return zones.faces(l,hit,x,y,held);
    }

    public static void main(String[] args) {
        GamepadLayout l=new GamepadLayout(GamepadLayout.STANDARD,"pad");
        GamepadGestures zones=new GamepadGestures();
        zones.arrange(l,2200,1000,1);
        int a=GamepadLayout.index("a"), b=GamepadLayout.index("b");
        int first=1<<a, second=1<<b, both=first | second;
        check(zones.count==4,"only adjacent pairs");
        check(faces(zones,l,1840,600,0)==0,"centre remains clear");
        check(faces(zones,l,1840,770,0)==first && faces(zones,l,1925,685,first)==both &&
                faces(zones,l,2010,600,both)==second,"roll A to A+B to B");
        check(faces(zones,l,1925,685,0)==both,"press the gap directly");
        check(GamepadGestures.buttons(l,both)==3,"one report for the pair");
        l.swapAB=true;
        check(GamepadGestures.buttons(l,first)==2 && GamepadGestures.buttons(l,both)==3,"resolve swaps after hit");
        l.hidden[b]=true;
        zones.arrange(l,2200,1000,1);
        check(zones.count==2,"no hidden pair");
        l.hidden[b]=false;
        l.bindings[b]=GamepadBinding.chord("Ctrl");
        zones.arrange(l,2200,1000,1);
        check(zones.count==2 && faces(zones,l,2010,600,0)==-1,"keyboard belongs to its own handler");
        l.bindings[b]=GamepadBinding.pad(3);
        zones.arrange(l,2200,1000,1);
        check(zones.count==2,"no accidental extra button on custom chord");
        l.reset();
        l.moveTo(GamepadLayout.index("home"),1925,685,2200,1000,1);
        zones.arrange(l,2200,1000,1);
        check(zones.count==3 && faces(zones,l,1925,685,first)==-1,"a control over the gap wins");
        l.reset();
        l.moveTo(b,1300,500,2200,1000,1);
        zones.arrange(l,2200,1000,1);
        check(zones.count==2,"distant buttons disconnect");
        l.dualKeys=false;
        zones.arrange(l,2200,1000,1);
        check(zones.count==0,"disabled");
        zones.arrange(new GamepadLayout(GamepadLayout.FIGHT,"fight"),2200,1000,1);
        check(zones.count==4,"rectangular cluster");
        int h=GamepadHid.HAT_NONE;
        for (int i:new int[]{4,3,2,1,0,7,6,5,4}) {
            double angle=Math.toRadians(i*45);
            h=GamepadGestures.hat((float)Math.sin(angle),-(float)Math.cos(angle),1,true,h);
            check(h==i,"rolled direction "+i);
        }
        check(GamepadGestures.hat(0,.2f,1,false,8)==8 && GamepadGestures.hat(0,.2f,1,true,8)==4,
                "smaller fighting centre");
        check(GamepadGestures.hat(.38f,-1,1,true,0)==0 && GamepadGestures.hat(.38f,-1,1,true,1)==1,
                "no flicker at sector edge");
        check(GamepadGestures.hat(0,0,1,true,1)==8,"release at centre");
        System.out.println("Gamepad gesture zones, remaps and direction rolls verified");
    }
}
