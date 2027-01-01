// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.widget.TextView;
import com.termux.x11.app.R;
import java.util.function.IntPredicate;

/** The preview uses the same resolved reports as play, without an input sink. */
final class GamepadMonitor implements Runnable {
    private final TextView label;
    private final GamepadLayout layout;
    private final IntPredicate pressed;
    private final CharSequence trail;
    private final StringBuilder line=new StringBuilder(100);
    private final String idle, direction, last;
    private int lx, ly, rx, ry, lt, rt, mask, held;
    private String keys="";
    private boolean queued;

    GamepadMonitor(TextView label,GamepadLayout layout,IntPredicate pressed,CharSequence trail) {
        this.trail=trail;
        this.label=label;
        this.layout=layout;
        this.pressed=pressed;
        idle=label.getResources().getString(R.string.xd_pad_trial_hint);
        direction=label.getResources().getString(R.string.xd_pad_trace);
        last=label.getResources().getString(R.string.xd_pad_last);
    }

    void update(int buttons,int lx,int ly,int rx,int ry,int lt,int rt) {
        this.lx=lx; this.ly=ly; this.rx=rx; this.ry=ry; this.lt=lt; this.rt=rt;
        int down=0;
        for (int i=0;i<GamepadLayout.N;i++)
            if (!GamepadLayout.CONTROLS[i].directional() && pressed.test(i)) down|=1<<i;
        if (down!=0 && (held!=down || mask!=buttons)) {
            line.setLength(0);
            for (int i=0;i<GamepadLayout.N;i++) if ((down & (1<<i))!=0) {
                if (line.length()>0) line.append(" + ");
                line.append(layout.caption(i));
            }
            if (buttons!=0) line.append("   →   Xbox ").append(GamepadLayout.buttonNames(buttons));
            keys=line.toString();
        }
        held=down;
        mask=buttons;
        if (!queued) {
            queued=true;
            label.postOnAnimation(this);
        }
    }

    @Override public void run() {
        queued=false;
        line.setLength(0);
        if (keys.isEmpty()) line.append(idle);
        else line.append(held==0 ? last : "●").append(' ').append(keys);
        line.append('\n').append(direction).append("  ").append(trail.length()==0 ? "—" : trail)
                .append("    LT ").append(lt*100/255).append("%    RT ").append(rt*100/255).append('%');
        line.append("\nL  ").append(lx*100/32767).append(", ").append(ly*100/32767)
                .append("     R  ").append(rx*100/32767).append(", ").append(ry*100/32767);
        label.setText(line);
    }
}
