// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.content.Context;
import android.widget.LinearLayout;
import android.widget.TextView;
import com.termux.x11.app.R;
import java.util.function.Consumer;
import java.util.function.IntConsumer;

/** Inline controls in the gamepad menu. Never give keyboard focus to a settings window. */
final class GamepadOptions {
    private static final String[] STYLES={"Xbox","Switch","PS"};
    private final LinearLayout menu;
    private final Context c;

    GamepadOptions(LinearLayout menu) {
        this.menu=menu;
        c=menu.getContext();
    }

    private LinearLayout row() {
        LinearLayout row=new LinearLayout(c);
        menu.addView(row);
        return row;
    }

    private TextView button(LinearLayout row,String label,boolean on,Runnable action) {
        TextView b=Style.button(c,label,Style.SURFACE_RAISED,13,9);
        if (on) {
            b.setSelected(true);
            b.setBackground(Style.toggle(c,true,Style.SURFACE_RAISED,9));
            b.setTextColor(Style.ACCENT);
        }
        b.setOnClickListener(v -> { Style.tick(v); action.run(); });
        LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(0,Style.dp(c,40),1);
        int gap=Style.dp(c,2);
        lp.setMargins(gap,gap,gap,gap);
        row.addView(b,lp);
        return b;
    }

    private void hint(String text) {
        TextView label=Style.label(c,text,Style.TEXT_DIM,12);
        int p=Style.dp(c,6);
        label.setPadding(p,p,p,p);
        menu.addView(label);
    }

    void actions(Runnable resume,Runnable exit) {
        LinearLayout row=row();
        button(row,c.getString(R.string.xd_pad_resume),false,resume);
        button(row,c.getString(R.string.xd_pad_exit),false,exit).setTextColor(Style.DANGER);
    }

    private void choices(int selected,IntConsumer select,String... labels) {
        LinearLayout row=row();
        for (int i=0;i<labels.length;i++) {
            int value=i;
            button(row,labels[i],value==selected,() -> { if (value!=selected) select.accept(value); });
        }
    }

    private void adjust(String label,int n,int min,int max,IntConsumer select) {
        LinearLayout row=row();
        TextView minus=button(row,"−",false,() -> select.accept(n-1));
        TextView title=Style.label(c,label,Style.TEXT,13);
        title.setGravity(android.view.Gravity.CENTER);
        row.addView(title,new LinearLayout.LayoutParams(0,-1,4));
        TextView plus=button(row,"+",false,() -> select.accept(n+1));
        minus.setEnabled(n>min);
        plus.setEnabled(n<max);
        minus.setAlpha(n>min?1f:.35f);
        plus.setAlpha(n<max?1f:.35f);
        minus.setContentDescription(label+" −");
        plus.setContentDescription(label+" +");
    }

    static String style(GamepadLayout layout) {
        return STYLES[layout.style];
    }

    void controls(GamepadLayout l,Runnable swapLeft,Runnable save) {
        if (l.usesHid()) {
            choices(l.style,i -> {
                l.style=i;
                l.swapAB=l.swapXY=false;
                save.run();
            },STYLES);
            if (l.style==GamepadLayout.SWITCH) {
                choices(l.swapAB==l.swapXY?(l.swapAB?1:0):-1,i -> {
                    l.swapAB=l.swapXY=i==1;
                    save.run();
                },c.getString(R.string.xd_pad_by_position),c.getString(R.string.xd_pad_by_letter));
            }
            LinearLayout swaps=row();
            boolean ps=l.style==GamepadLayout.PS;
            button(swaps,ps?"× ⇄ ○":"A ⇄ B",l.swapAB,() -> { l.swapAB=!l.swapAB; save.run(); });
            button(swaps,ps?"□ ⇄ △":"X ⇄ Y",l.swapXY,() -> { l.swapXY=!l.swapXY; save.run(); });
            String caps=l.capNames(1<<(GamepadLayout.B-1))+" / "+l.capNames(1<<(GamepadLayout.Y-1));
            hint(c.getString(R.string.xd_pad_signal,caps,"B / Y"));
            button(row(),c.getString(R.string.xd_pad_dual),l.dualKeys,() -> {
                l.dualKeys=!l.dualKeys;
                save.run();
            });
        }
        choices(l.fighting?1:0,i -> { l.fighting=i==1; save.run(); },
                c.getString(R.string.xd_pad_dpad),c.getString(R.string.xd_pad_disc));
        if (l.fighting) button(row(),c.getString(R.string.xd_pad_show_trail),l.showTrail,() -> {
            l.showTrail=!l.showTrail;
            save.run();
        });
        if (!l.hidden[GamepadLayout.index("stick_l")] && !l.hidden[GamepadLayout.index("dpad")])
            button(row(),c.getString(R.string.xd_pad_swap_left),false,() -> { swapLeft.run(); save.run(); });
        hint(c.getString(R.string.xd_pad_curve));
        choices(l.curve,i -> { l.curve=i; save.run(); },c.getString(R.string.xd_pad_linear),
                c.getString(R.string.xd_pad_precise),c.getString(R.string.xd_pad_quick));
        button(row(),c.getString(l.floatingSticks?R.string.xd_pad_sticks_floating:R.string.xd_pad_sticks_fixed),
                false,() -> { l.floatingSticks=!l.floatingSticks; save.run(); });
        adjust(c.getString(R.string.xd_pad_dead_zone,Math.round(l.deadZone*100)),Math.round(l.deadZone*20),
                0,8,n -> { l.deadZone=n/20f; save.run(); });
        adjust(c.getString(R.string.xd_pad_sensitivity,Math.round(l.sensitivity*100)),Math.round(l.sensitivity*4),
                2,12,n -> { l.sensitivity=n/4f; save.run(); });
        adjust(c.getString(R.string.xd_pad_menu_opacity)+" "+Math.round(l.opacity*100)+"%",Math.round(l.opacity*10),
                2,8,n -> { l.opacity=n/10f; save.run(); });
    }

    /** Choose by the current console legends. Persist the actual HID bits, never the translated label. */
    void picker(GamepadLayout l,int mask,Runnable back,Consumer<GamepadBinding> bind) {
        menu.removeAllViews();
        LinearLayout actions=row();
        button(actions,c.getString(R.string.xd_pad_cancel),false,back);
        TextView done=button(actions,c.getString(R.string.xd_pad_done),mask!=0,() -> bind.accept(GamepadBinding.pad(mask)));
        done.setEnabled(mask!=0);
        if (mask==0) done.setAlpha(.4f);
        hint(mask==0?c.getString(R.string.xd_pad_pad_hint):
                c.getString(R.string.xd_pad_signal,l.capNames(mask),GamepadLayout.buttonNames(mask)));
        LinearLayout row=null;
        for (int button:GamepadLayout.PAD_BUTTONS) {
            if (row==null || button==GamepadLayout.LB || button==GamepadLayout.BACK || button==GamepadLayout.L3)
                row=row();
            int bit=1<<(button-1);
            boolean on=(mask&bit)!=0;
            TextView key=button(row,l.capNames(bit),on,() -> picker(l,mask^bit,back,bind));
            if (!on && Integer.bitCount(mask)>=4) {
                key.setEnabled(false);
                key.setAlpha(.35f);
            }
        }
    }
}
