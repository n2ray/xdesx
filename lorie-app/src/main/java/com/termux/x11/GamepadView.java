// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import com.termux.x11.app.R;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.DashPathEffect;
import android.graphics.Paint;
import android.graphics.RectF;
import android.util.SparseArray;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

/**
 * The phone as a gamepad (GAMEPAD.md §6): the controls of a layout, worked by several fingers at once, each held by the
 * control it went down on; the state goes to a real gamepad device (GamepadHid) whenever it changes. Its menu and the
 * layout editor are in here too: no dialog, which would be a focusable window and take the keys from the external display.
 */
@android.annotation.SuppressLint("ViewConstructor") // Created by GameControls with a live session host.
final class GamepadView extends FrameLayout {
    interface Host extends GamepadOutput.Sink {
        boolean nativePad();
        void capture();
        void state(int buttons, int hat, int lx, int ly, int rx, int ry, int lt, int rt);
        /** Nothing pressed. */
        void end();
        /** The player left the gamepad. */
        void exit();
    }

    private static final int PAD_COLOR = 0xFFE8ECF1, FACE_Y = 0xFFF2B33D;
    private final Host host;
    private final GamepadStore store;
    private final Pad pad;
    private final LinearLayout menu, editBar;
    private final HorizontalScrollView editScroll;
    private final ScrollView menuScroll;
    private TextView editLabel, editHint;
    private TextView hideButton;
    private GamepadLayout layout;
    private String pkg;
    private boolean editing, overlay, custom, preview;
    private float aspect;
    private GamepadTarget target;
    private final GamepadOutput output;
    private TextView trialButton;
    /** The layout as it was when editing began, for Cancel. */
    private GamepadLayout before;
    private int selected = -1;

    GamepadView(Context c, Host host) {
        super(c);
        this.host = host;
        output = new GamepadOutput(host);
        store = new GamepadStore(c);
        layout = store.forApp(null,false);
        setBackgroundColor(0xff141922);
        pad = new Pad(c);
        addView(pad, new LayoutParams(-1, -1));

        menu = new LinearLayout(c);
        menu.setOrientation(LinearLayout.VERTICAL);
        menu.setPadding(dp(6), dp(6), dp(6), dp(6));
        menu.setBackground(Style.shell(c.getResources().getDisplayMetrics().density, 14));
        menuScroll = new ScrollView(c);
        menuScroll.addView(menu, new ScrollView.LayoutParams(-1, -2));
        menuScroll.setVisibility(GONE);
        LayoutParams mp = new LayoutParams(dp(292), -2, Gravity.CENTER);
        mp.topMargin = mp.bottomMargin = dp(12);
        addView(menuScroll, mp);

        editBar = row(c);
        // A narrow screen clips a wide toolbar: it scrolls sideways rather than losing its last buttons
        editScroll = new HorizontalScrollView(c);
        editScroll.setHorizontalScrollBarEnabled(false);
        editScroll.addView(editBar);
        LayoutParams bp = new LayoutParams(-1, -2, Gravity.TOP);
        bp.topMargin = dp(8);
        addView(editScroll, bp);
        editScroll.setVisibility(GONE);
        buildEditBar();

        editHint = Style.label(c, "", 0xffd0d5df, 11);
        editHint.setGravity(Gravity.CENTER);
        editHint.setVisibility(GONE);
        LayoutParams hp = new LayoutParams(-1, -2, Gravity.BOTTOM);
        hp.bottomMargin = dp(8);
        addView(editHint, hp);
    }

    private int dp(float v) {
        return Style.dp(getContext(), v);
    }

    private LinearLayout row(Context c) {
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(dp(6), dp(6), dp(6), dp(6));
        r.setBackground(Style.shell(c.getResources().getDisplayMetrics().density, 14));
        return r;
    }

    private TextView barButton(LinearLayout parent, int text, Runnable r) {
        return barButton(parent, getContext().getString(text), 0x14FFFFFF, r);
    }

    private TextView barButton(LinearLayout parent, int text, int color, Runnable r) {
        return barButton(parent, getContext().getString(text), color, r);
    }

    private TextView barButton(LinearLayout parent, String text, int color, Runnable r) {
        TextView b = Style.button(getContext(), text, color, Style.TEXT_SMALL, 10);
        b.setPadding(dp(12), 0, dp(12), 0);
        b.setOnClickListener(v -> {
            Style.tick(v);
            r.run();
        });
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-2, dp(34));
        p.leftMargin = p.rightMargin = dp(3);
        parent.addView(b, p);
        return b;
    }

    // ---- what is shown ----

    void show(String appKey, boolean overlay, boolean custom, float contentAspect) {
        String key=(custom?"custom/":"pad/")+(appKey==null?"":appKey);
        if (key.equals(pkg) && this.overlay==overlay && aspect==contentAspect) return;
        hide();
        pkg=key;
        aspect=contentAspect;
        this.custom=custom;
        this.overlay=overlay;
        setBackgroundColor(overlay ? 0 : 0xff141922);
        layout=store.forApp(pkg,custom);
        if (!host.nativePad() && layout.needsAndroid()) layout=store.find(GamepadLayout.KEYBOARD);
        checkTargets();
        pad.invalidate();
    }

    void hide() {
        releaseAll();
        closeMenu();
        if (target!=null) removeTarget();
        if (editing) stopEditing(false);
        pkg=null;
    }

    boolean editing() { return editing || menuScroll.getVisibility()==VISIBLE; }

    /** Back: closes the menu or the editor first. False when there was neither, and the gamepad should go. */
    boolean back() {
        if (target!=null) { removeTarget(); return true; }
        if (preview) { trial(); return true; }
        if (menuScroll.getVisibility() == VISIBLE) {
            closeMenu();
            return true;
        }
        if (editing) {
            stopEditing(false);
            return true;
        }
        return false;
    }

    /** Every finger lifted: for leaving, a pause, a cancelled touch. */
    void releaseAll() {
        pad.release();
    }

    @Override protected void onDetachedFromWindow() {
        hide();
        super.onDetachedFromWindow();
    }

    // ---- the menu ----

    private void openMenu() {
        pad.release();
        menu.removeAllViews();
        Context c = getContext();
        TextView title = Style.label(c, c.getString(R.string.xd_pad_menu_title, layout.name), Style.TEXT_DIM, 12);
        title.setPadding(dp(10), dp(4), dp(10), dp(8));
        menu.addView(title);
        item(R.string.xd_pad_resume, this::closeMenu);
        item(R.string.xd_pad_capture, () -> { closeMenu(); host.capture(); });
        item(R.string.xd_pad_exit, Style.DANGER, () -> { closeMenu(); host.exit(); });
        item(R.string.xd_pad_edit, () -> {
            closeMenu();
            startEditing();
        });

        item(c.getString(R.string.xd_pad_menu_layout) + " " + layout.name + " ›", () -> {
            menu.removeAllViews();
            item(R.string.xd_pad_cancel,this::openMenu);
            for (GamepadLayout option:store.all()) {
                if (!host.nativePad() && option.needsAndroid()) continue;
                item((option==layout?"✓  ":"")+option.name, () -> {
                    use(option);
                    openMenu();
                });
            }
            menuScroll.scrollTo(0,0);
        });
        item(R.string.xd_pad_new, () -> {
            use(store.add(layout, store.nextName(c.getString(R.string.xd_pad_name_n))));
            openMenu();
        });
        if (!GamepadLayout.builtIn(layout.id)) {
            item(R.string.xd_pad_delete, () -> {
                store.remove(layout);
                use(store.forApp(null,custom));
                openMenu();
            });
        }
        item(c.getString(R.string.xd_pad_menu_opacity) + " " + Math.round(layout.opacity * 100) + "%", () -> {
            layout.opacity = layout.opacity >= GamepadLayout.OPACITY_MAX - 0.01f
                ? GamepadLayout.OPACITY_MIN : GamepadLayout.clamp(Math.round((layout.opacity + 0.1f) * 10) / 10f,
                    GamepadLayout.OPACITY_MIN, GamepadLayout.OPACITY_MAX);
            store.save();
            openMenu();
        });
        item((store.haptics()?"✓  ":"○  ")+c.getString(R.string.xd_pad_haptics_label), () -> {
            store.setHaptics(!store.haptics());
            openMenu();
        });
        item(c.getString(layout.floatingSticks ? R.string.xd_pad_sticks_floating : R.string.xd_pad_sticks_fixed), () -> {
            layout.floatingSticks = !layout.floatingSticks;
            store.save();
            openMenu();
        });
        item(c.getString(R.string.xd_pad_dead_zone, Math.round(layout.deadZone*100)), () -> {
            layout.deadZone=(Math.round(layout.deadZone*20)+1)%9/20f;
            store.save();
            openMenu();
        });
        item(c.getString(R.string.xd_pad_sensitivity, Math.round(layout.sensitivity*100)), () -> {
            layout.sensitivity=layout.sensitivity>=3 ? 0.5f : layout.sensitivity+0.25f;
            store.save();
            openMenu();
        });
        item(R.string.xd_pad_copy, () -> {
            String text = store.copyText(layout);
            ClipboardManager cm = (ClipboardManager) c.getSystemService(Context.CLIPBOARD_SERVICE);
            if (text != null && cm != null) {
                cm.setPrimaryClip(ClipData.newPlainText("xdesx gamepad", text));
                Toast.makeText(c, R.string.xd_pad_copied, Toast.LENGTH_SHORT).show();
            }
        });
        item(R.string.xd_pad_paste, () -> {
            GamepadLayout l = store.paste(clipboard(c), store.nextName(c.getString(R.string.xd_pad_name_n)),host.nativePad());
            if (l == null) {
                Toast.makeText(c, R.string.xd_pad_paste_bad, Toast.LENGTH_SHORT).show();
                return;
            }
            use(l);
            openMenu();
        });
        menuScroll.setVisibility(VISIBLE);
    }

    /** The phone may lack clipboard focus while the game owns the external display. */
    private static String clipboard(Context c) {
        ClipboardManager cm = c.getSystemService(ClipboardManager.class);
        ClipData clip = cm != null ? cm.getPrimaryClip() : null;
        if (clip != null && clip.getItemCount() > 0) {
            CharSequence t = clip.getItemAt(0).getText();
            return t != null ? t.toString() : null;
        }
        ShareHub hub = ShareHub.peek();
        return hub != null ? hub.current() : null;
    }

    private void item(int text, Runnable r) {
        item(getContext().getString(text), Style.TEXT, r);
    }

    private void item(int text, int color, Runnable r) {
        item(getContext().getString(text), color, r);
    }

    private void item(String text, Runnable r) {
        item(text, Style.TEXT, r);
    }

    private void item(String text, int color, Runnable r) {
        TextView b = Style.button(getContext(), text, 0x00000000, 13, 8);
        b.setTextColor(color);
        b.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
        b.setPadding(dp(10), 0, dp(10), 0);
        b.setOnClickListener(v -> {
            Style.tick(v);
            r.run();
        });
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-1, dp(40));
        p.topMargin = dp(2);
        menu.addView(b, p);
    }

    private void closeMenu() {
        menuScroll.setVisibility(GONE);
        menu.removeAllViews();
        menuScroll.scrollTo(0,0);
        if (editing) editScroll.setVisibility(VISIBLE);
    }

    private void use(GamepadLayout l) {
        layout = l;
        store.useFor(pkg,l);
        checkTargets();
        pad.invalidate();
    }

    private void checkTargets() {
        for (int i=0;i<GamepadLayout.N;i++) {
            if (!layout.hidden[i] && !layout.bindings[i].matches(aspect)) {
                Toast.makeText(getContext(),R.string.xd_pad_recalibrate,Toast.LENGTH_SHORT).show();
                break;
            }
        }
    }

    // ---- the editor ----

    private void buildEditBar() {
        barButton(editBar, R.string.xd_pad_cancel, () -> stopEditing(false));
        TextView done = barButton(editBar, R.string.xd_pad_done, Style.ACCENT, () -> stopEditing(true));
        done.setTextColor(Style.buttonText(Style.ACCENT));
        done.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        editLabel = Style.label(getContext(), "", Style.TEXT_DIM, Style.TEXT_SMALL);
        editLabel.setPadding(dp(6), 0, dp(8), 0);
        editLabel.setMaxWidth(dp(156));
        editLabel.setSingleLine(true);
        editLabel.setEllipsize(android.text.TextUtils.TruncateAt.END);
        editBar.addView(editLabel, new LinearLayout.LayoutParams(-2, -2));
        barButton(editBar,R.string.xd_pad_bind,this::chooseBinding);
        barButton(editBar,R.string.xd_pad_add,this::addKey);
        trialButton=barButton(editBar,R.string.xd_pad_trial,this::trial);
        barButton(editBar, R.string.xd_pad_smaller, () -> resize(selected, 1 / 1.1f));
        barButton(editBar, R.string.xd_pad_larger, () -> resize(selected, 1.1f));
        hideButton = barButton(editBar, R.string.xd_pad_hide, () -> {
            if (selected < 0) return;
            if (!host.nativePad() && layout.hidden[selected] &&
                    (layout.bindings[selected]==GamepadBinding.ORIGINAL || layout.bindings[selected].kind==GamepadBinding.TOUCH)) {
                chooseBinding();
                return;
            }
            layout.hidden[selected] = !layout.hidden[selected];
            if (GamepadLayout.CONTROLS[selected].extra()) selected=-1;
            showSelected();
        });
        barButton(editBar, R.string.xd_pad_reset_one, () -> {
            if (selected < 0) return;
            layout.moved[selected] = false;
            layout.scale[selected] = 1f;
            layout.hidden[selected] = false;
            layout.bindings[selected]=defaults().bindings[selected];
            showSelected();
        });
        barButton(editBar,R.string.xd_pad_reset_all,() -> {
            layout.set(defaults());
            selected=-1;
            showSelected();
        });
        showSelected();
    }

    private GamepadLayout defaults() {
        return new GamepadLayout(host.nativePad()?layout.id:GamepadLayout.KEYBOARD,layout.name);
    }

    private void startEditing() {
        pad.release();
        before = layout;
        layout = before.copy(before.id,before.name);
        editing = true;
        selected = -1;
        editScroll.setVisibility(VISIBLE);
        editScroll.scrollTo(0,0);
        editHint.setText(getContext().getString(R.string.xd_pad_edit_hint, layout.name));
        editHint.setVisibility(VISIBLE);
        showSelected();
    }

    private void stopEditing(boolean keep) {
        if (preview) trial();
        pad.release();
        if (keep && GamepadLayout.builtIn(before.id)) {
            // Keep the stock templates reusable across games and target platforms.
            use(store.add(layout,store.nextName(getContext().getString(R.string.xd_pad_name_n))));
        } else {
            if (keep) {
                before.set(layout);
                store.save();
            }
            layout=before;
        }
        before = null;
        editing = false;
        selected = -1;
        editScroll.setVisibility(GONE);
        editHint.setVisibility(GONE);
        pad.invalidate();
    }

    private void showSelected() {
        if (editLabel != null) {
            String name = "—";
            if (selected >= 0) {
                GamepadLayout.Control c = GamepadLayout.CONTROLS[selected];
                name = c.label.isEmpty() ? c.id : c.label;
                if (layout.bindings[selected]!=GamepadBinding.ORIGINAL) name+=" → "+layout.bindings[selected].label;
            }
            editLabel.setText(getContext().getString(R.string.xd_pad_selected, name));
        }
        if (hideButton != null) {
            hideButton.setText(getContext().getString(selected >= 0 && layout.hidden[selected] ? R.string.xd_pad_show : R.string.xd_pad_hide));
            hideButton.setEnabled(selected >= 0 && GamepadLayout.CONTROLS[selected].kind != GamepadLayout.MENU);
            hideButton.setAlpha(selected >= 0 && GamepadLayout.CONTROLS[selected].kind != GamepadLayout.MENU ? 1f : 0.4f);
        }
        pad.invalidate();
    }

    private void trial() {
        pad.release();
        preview=!preview;
        trialButton.setText(preview ? R.string.xd_pad_edit : R.string.xd_pad_trial);
        for (int i=0;i<editBar.getChildCount();i++) {
            View v=editBar.getChildAt(i);
            if (v!=trialButton) v.setVisibility(preview?GONE:VISIBLE);
        }
        editScroll.scrollTo(0,0);
        editHint.setText(preview ? getContext().getString(R.string.xd_pad_trial_hint) :
                getContext().getString(R.string.xd_pad_edit_hint,layout.name));
        pad.invalidate();
    }

    private void addKey() {
        for (int i=0;i<GamepadLayout.N;i++) {
            if (!GamepadLayout.CONTROLS[i].extra() || !layout.hidden[i]) continue;
            selected=i;
            layout.bindings[i]=GamepadBinding.chord(GamepadLayout.CONTROLS[i].label);
            layout.hidden[i]=false;
            showSelected();
            chooseBinding();
            return;
        }
        Toast.makeText(getContext(),R.string.xd_pad_slots_full,Toast.LENGTH_SHORT).show();
    }

    private void bind(GamepadBinding binding) {
        if (target!=null) removeTarget();
        if (binding==null) return;
        closeMenu();
        layout.bindings[selected]=binding;
        layout.hidden[selected]=false;
        showSelected();
    }

    private void removeTarget() {
        removeView(target);
        target=null;
        pad.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_AUTO);
        editScroll.setVisibility(VISIBLE);
        editHint.setVisibility(VISIBLE);
    }

    private void chooseBinding() {
        if (selected<0 || GamepadLayout.CONTROLS[selected].kind==GamepadLayout.MENU) {
            Toast.makeText(getContext(),R.string.xd_pad_select_first,Toast.LENGTH_SHORT).show();
            return;
        }
        pad.release();
        GamepadLayout.Control control=GamepadLayout.CONTROLS[selected];
        editScroll.setVisibility(GONE);
        menu.removeAllViews();
        item(R.string.xd_pad_cancel,this::closeMenu);
        if (host.nativePad() && !control.extra()) item(R.string.xd_pad_original,() -> bind(GamepadBinding.ORIGINAL));
        if (host.nativePad()) item(R.string.xd_pad_target,() -> {
            if (!(aspect>0 && aspect<=20)) {
                Toast.makeText(getContext(),R.string.xd_pad_recalibrate,Toast.LENGTH_SHORT).show();
                return;
            }
            closeMenu();
            editScroll.setVisibility(GONE);
            editHint.setVisibility(GONE);
            pad.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
            target=new GamepadTarget(getContext(),aspect,control.directional(),this::bind);
            addView(target,new LayoutParams(-1,-1));
        });
        if (control.directional()) {
            item("WASD",() -> bind(GamepadBinding.WASD));
            item("↑ → ↓ ←",() -> bind(GamepadBinding.ARROWS));
            item(R.string.xd_pad_look,() -> bind(GamepadBinding.MOUSE));
        } else {
            boolean[] mods=new boolean[GamepadBinding.MODIFIERS.length];
            LinearLayout options=row(getContext());
            menu.addView(options);
            for (int i=0;i<mods.length;i++) {
                int k=i;
                TextView v=barButton(options,GamepadBinding.MODIFIERS[i],0x207f7f7f,() -> {});
                v.setOnClickListener(t -> {
                    mods[k]=!mods[k];
                    v.setTextColor(mods[k]?Style.ACCENT:Style.TEXT);
                    v.setTypeface(mods[k]?android.graphics.Typeface.DEFAULT_BOLD:android.graphics.Typeface.DEFAULT);
                });
            }
            menu.addView(Style.label(getContext(),getContext().getString(R.string.xd_pad_chord_hint),Style.TEXT_DIM,12));
            addKeys(GamepadBinding.MOUSE_BUTTONS,mods);
            addKeys(GamepadBinding.KEYS,mods);
            addKeys(GamepadBinding.EXTRA,mods);
        }
        menuScroll.scrollTo(0,0);
        menuScroll.setVisibility(VISIBLE);
    }

    private void addKeys(String[] labels,boolean[] mods) {
        LinearLayout row=null;
        int n=0;
        for (String label:labels) {
            if (label.isEmpty()) continue;
            if (n++%5==0) {
                row=new LinearLayout(getContext());
                menu.addView(row);
            }
            TextView v=Style.button(getContext(),label,Style.SURFACE_RAISED,12,8);
            v.setPadding(0,0,0,0);
            v.setOnClickListener(t -> {
                StringBuilder name=new StringBuilder();
                for (int i=0;i<mods.length;i++) {
                    if (mods[i] && !GamepadBinding.MODIFIERS[i].equals(label))
                        name.append(GamepadBinding.MODIFIERS[i]).append('+');
                }
                bind(GamepadBinding.chord(name.append(label).toString()));
            });
            LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(0,dp(38),1);
            lp.setMargins(dp(2),dp(2),dp(2),dp(2));
            row.addView(v,lp);
        }
    }

    private void resize(int i, float by) {
        if (i < 0 || i >= GamepadLayout.N) return;
        layout.scale[i] = GamepadLayout.clamp(layout.scale[i] * by, GamepadLayout.SCALE_MIN, GamepadLayout.SCALE_MAX);
        pad.invalidate();
    }

    // ---- the controls ----

    private static final class Touch {
        int control;
        /** Where it went down: a floating stick's centre. */
        float ox, oy, x, y;
        /** Editing: from the finger to the control's centre; and whether it moved enough to be a drag. */
        float dx, dy;
        boolean dragging;
    }

    private final class Pad extends View {
        private final SparseArray<Touch> touches = new SparseArray<>();
        private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG),
            text = new Paint(Paint.ANTI_ALIAS_FLAG), dashed = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final float[] b = new float[4], tmp = new float[4];
        private final RectF r = new RectF();
        private final int[] axes = new int[2];
        private int buttons, hat = GamepadHid.HAT_NONE, lx, ly, rx, ry, lt, rt;
        private boolean sentAny;

        Pad(Context c) {
            super(c);
            setClickable(true);
            setContentDescription(c.getString(R.string.xd_pad_controls_menu));
            line.setStyle(Paint.Style.STROKE);

            line.setStrokeWidth(Math.max(1f, Style.dp(c, 1.5f)));
            dashed.setStyle(Paint.Style.STROKE);
            dashed.setStrokeWidth(Math.max(1f, Style.dp(c, 1.5f)));
            dashed.setPathEffect(new DashPathEffect(new float[]{Style.dp(c, 6), Style.dp(c, 5)}, 0));
            text.setTextAlign(Paint.Align.CENTER);
            text.setFakeBoldText(true);
        }

        private float factor() {
            return Math.min(1.13f,GamepadLayout.sizeFactor(GamepadLayout.unit(getWidth(),getHeight()),
                    getResources().getDisplayMetrics().ydpi));
        }

        void release() {
            touches.clear();
            output.release();
            if (sentAny) host.end();
            sentAny = false;
            buttons = 0;
            hat = GamepadHid.HAT_NONE;
            lx = ly = rx = ry = lt = rt = 0;
            invalidate();
        }

        @Override public boolean performClick() {
            if (target!=null) return false;
            super.performClick();
            if (menuScroll.getVisibility()==VISIBLE) closeMenu();
            else if (preview) trial();
            else if (editing) chooseBinding();
            else openMenu();
            return true;
        }

        @Override public void onInitializeAccessibilityNodeInfo(android.view.accessibility.AccessibilityNodeInfo node) {
            super.onInitializeAccessibilityNodeInfo(node);
            if (menuScroll.getVisibility()==VISIBLE) node.setContentDescription(getContext().getString(android.R.string.cancel));
            else if (preview) node.setContentDescription(getContext().getString(R.string.xd_pad_edit));
            else if (editing) {
                node.setScrollable(true);
                node.addAction(android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_FORWARD);
                node.addAction(android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_BACKWARD);
                node.setContentDescription(getContext().getString(R.string.xd_pad_bind));
                node.setStateDescription(editLabel.getText());
            }
        }

        @Override public boolean performAccessibilityAction(int action, android.os.Bundle args) {
            int step=action==android.view.accessibility.AccessibilityNodeInfo.ACTION_SCROLL_FORWARD ? 1 :
                    action==android.view.accessibility.AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD ? -1 : 0;
            if (step==0 || !editing || preview || target!=null || menuScroll.getVisibility()==VISIBLE)
                return super.performAccessibilityAction(action,args);
            if (selected<0 && step<0) selected=0;
            do {
                selected=(selected+step+GamepadLayout.N)%GamepadLayout.N;
            } while (GamepadLayout.CONTROLS[selected].kind==GamepadLayout.MENU ||
                    GamepadLayout.CONTROLS[selected].extra() && layout.hidden[selected]);
            showSelected();
            sendAccessibilityEvent(android.view.accessibility.AccessibilityEvent.TYPE_VIEW_SELECTED);
            return true;
        }

        @Override public boolean onTouchEvent(MotionEvent e) {
            // With the menu open a touch beside it closes it, and presses nothing
            if (menuScroll.getVisibility() == VISIBLE) {
                if (e.getActionMasked() == MotionEvent.ACTION_DOWN) performClick();
                return true;
            }
            if (editing && !preview) return editTouch(e);
            float W = getWidth(), H = getHeight(), f = factor();
            int a = e.getActionMasked();
            if (a == MotionEvent.ACTION_CANCEL) {
                release();
                return true;
            }
            if (a == MotionEvent.ACTION_DOWN || a == MotionEvent.ACTION_POINTER_DOWN) {
                int k = e.getActionIndex();
                float x = e.getX(k), y = e.getY(k);
                int hit = layout.hit(x, y, W, H, f, false, tmp);
                if (hit<0 && overlay && !editing && a==MotionEvent.ACTION_DOWN) return false;
                if (hit >= 0 && GamepadLayout.CONTROLS[hit].kind == GamepadLayout.MENU) {
                    return performClick();
                }
                if (hit>=0 && !layout.bindings[hit].matches(aspect)) {
                    Toast.makeText(getContext(),R.string.xd_pad_recalibrate,Toast.LENGTH_SHORT).show();
                    return true;
                }
                if (hit >= 0 && touchOf(hit)==null) {
                    if (store.haptics()) performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                    Touch t = new Touch();
                    t.control = hit;
                    t.ox = t.x = x;
                    t.oy = t.y = y;
                    touches.put(e.getPointerId(k), t);
                }
            } else if (a == MotionEvent.ACTION_MOVE) {
                for (int k = 0; k < e.getPointerCount(); k++) {
                    Touch t = touches.get(e.getPointerId(k));
                    if (t == null) continue;
                    if (!preview && layout.bindings[t.control].kind==GamepadBinding.LOOK)
                        output.look((e.getX(k)-t.x)*layout.sensitivity,(e.getY(k)-t.y)*layout.sensitivity);
                    t.x = e.getX(k);
                    t.y = e.getY(k);
                    // A face button slid off onto another: that one now (a thumb rolls from A to B)
                    if (GamepadLayout.CONTROLS[t.control].face() && layout.bindings[t.control]==GamepadBinding.ORIGINAL) {
                        int now = layout.hit(t.x, t.y, W, H, f, false, tmp);
                        if (now >= 0 && now != t.control && GamepadLayout.CONTROLS[now].face() && layout.bindings[now]==GamepadBinding.ORIGINAL) {
                            layout.box(now, W, H, f, tmp);
                            if (GamepadLayout.sdf(now, tmp, t.x, t.y) < 0) t.control = now;
                        }
                    }
                }
            } else if (a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_POINTER_UP) {
                touches.remove(e.getPointerId(e.getActionIndex()));
            }
            if (!preview) update(W,H,f);
            invalidate();
            return true;
        }

        /** The state from the fingers, sent when it changed. */
        private void update(float W, float H, float f) {
            int nb = 0, nh = GamepadHid.HAT_NONE, nlx = 0, nly = 0, nrx = 0, nry = 0, nlt = 0, nrt = 0;
            for (int k = 0; k < touches.size(); k++) {
                Touch t = touches.valueAt(k);
                GamepadLayout.Control c = GamepadLayout.CONTROLS[t.control];
                layout.box(t.control, W, H, f, b);
                GamepadBinding binding=layout.bindings[t.control];
                float cx = layout.floatingSticks && c.kind!=GamepadLayout.DPAD ? t.ox : b[0];
                float cy = layout.floatingSticks && c.kind!=GamepadLayout.DPAD ? t.oy : b[1];
                if (c.directional()) layout.stick((t.x-cx)/b[2],(t.y-cy)/b[3],axes);
                if (binding!=GamepadBinding.ORIGINAL) {
                    switch (binding.kind) {
                        case GamepadBinding.CHORD:
                            for (int scan:binding.scans) output.press(scan);
                            break;
                        case GamepadBinding.DIRECTIONS:
                            output.direction(binding,GamepadLayout.hat(axes[0],axes[1],32767));
                            break;
                        case GamepadBinding.TOUCH:
                            if (binding.matches(aspect)) output.touch(t.control,binding,
                                    c.directional()?axes[0]/32767f:0,c.directional()?axes[1]/32767f:0);
                            break;
                    }
                    continue;
                }
                switch (c.kind) {
                    case GamepadLayout.TRIGGER:
                        int pull=GamepadLayout.trigger(t.y-t.oy,b[3]);
                        if (c.button == GamepadLayout.L2) nlt = pull;
                        else nrt = pull;
                        if (pull<128) break;
                        // fall through: the L2 / R2 button too, for games that read only that
                    case GamepadLayout.BUTTON:
                        nb |= 1 << (c.button - 1);
                        break;
                    case GamepadLayout.DPAD:
                        nh = GamepadLayout.hat(t.x - b[0], t.y - b[1], b[2]);
                        break;
                    case GamepadLayout.STICK_L:
                    case GamepadLayout.STICK_R:
                        if (c.kind == GamepadLayout.STICK_L) {
                            nlx = axes[0];
                            nly = axes[1];
                        } else {
                            nrx = axes[0];
                            nry = axes[1];
                        }
                        break;
                }
            }
            output.flush();
            boolean changed = nb != buttons || nh != hat || nlx != lx || nly != ly || nrx != rx || nry != ry || nlt != lt || nrt != rt;
            if (!changed) return;
            buttons = nb;
            hat = nh;
            lx = nlx;
            ly = nly;
            rx = nrx;
            ry = nry;
            lt = nlt;
            rt = nrt;
            host.state(buttons, hat, lx, ly, rx, ry, lt, rt);
            sentAny = true;
        }

        private boolean editTouch(MotionEvent e) {
            float W = getWidth(), H = getHeight(), f = factor();
            int a = e.getActionMasked();
            int k = e.getActionIndex();
            if (a == MotionEvent.ACTION_DOWN) {
                touches.clear();
                float x = e.getX(), y = e.getY();
                int hit = layout.hit(x, y, W, H, f, true, tmp);
                selected = hit;
                showSelected();
                if (hit >= 0) {
                    layout.box(hit, W, H, f, b);
                    Touch t = new Touch();
                    t.control = hit;
                    t.ox = x;
                    t.oy = y;
                    t.dx = b[0] - x;
                    t.dy = b[1] - y;
                    touches.put(e.getPointerId(0), t);
                }
            } else if (a == MotionEvent.ACTION_MOVE) {
                Touch t = touches.get(e.getPointerId(0));
                if (t == null) return true;
                float x = e.getX(0), y = e.getY(0);
                if (!t.dragging && Math.hypot(x - t.ox, y - t.oy) > GamepadLayout.GRID * H) t.dragging = true;
                if (t.dragging) {
                    layout.moveTo(t.control, x + t.dx, y + t.dy, W, H, f);
                    invalidate();
                }
            } else if (a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_CANCEL
                    || a == MotionEvent.ACTION_POINTER_UP && e.getPointerId(k) == 0) {
                touches.clear();
            }
            return true;
        }

        @Override protected void onSizeChanged(int w, int h, int ow, int oh) {
            // The screen turned: fingers would be held by controls that moved
            if (touches.size() > 0) release();
        }

        @Override protected void onDraw(Canvas canvas) {
            float W = getWidth(), H = getHeight(), f = factor();
            int alpha = Math.round(layout.opacity * 255);
            for (int i = 0; i < GamepadLayout.N; i++) {
                if (layout.hidden[i] && (!editing || preview || GamepadLayout.CONTROLS[i].extra())) continue;
                layout.box(i, W, H, f, b);
                GamepadLayout.Control c = GamepadLayout.CONTROLS[i];
                boolean faint = layout.hidden[i];
                int a = faint ? alpha / 3 : c.kind == GamepadLayout.MENU ? Math.max(alpha, 150) : alpha;
                switch (c.kind) {
                    case GamepadLayout.STICK_L:
                    case GamepadLayout.STICK_R:
                        drawStick(canvas, i, a);
                        break;
                    case GamepadLayout.DPAD:
                        drawDpad(canvas, i, a);
                        break;
                    default:
                        drawButton(canvas, i, c, a);
                }
                if (editing && !preview) {
                    float rad = GamepadLayout.corner(i, b);
                    r.set(b[0] - b[2], b[1] - b[3], b[0] + b[2], b[1] + b[3]);
                    if (i == selected) {

                        fill.setColor(Style.ACCENT);
                        fill.setAlpha(56);
                        canvas.drawRoundRect(r, rad, rad, fill);
                        line.setColor(Style.ACCENT);
                        line.setAlpha(255);
                        line.setStrokeWidth(Math.max(2f, Style.dp(getContext(), 2)));
                        canvas.drawRoundRect(r, rad, rad, line);
                        line.setStrokeWidth(Math.max(1f, Style.dp(getContext(), 1.5f)));
                    } else {
                        dashed.setColor(0x66FFFFFF);
                        canvas.drawRoundRect(r, rad, rad, dashed);
                    }
                }
            }
        }

        private Touch touchOf(int i) {
            for (int k = 0; k < touches.size(); k++) if (touches.valueAt(k).control == i) return touches.valueAt(k);
            return null;
        }

        private void drawButton(Canvas canvas, int i, GamepadLayout.Control c, int a) {
            boolean down = (!editing || preview) && touchOf(i)!=null;
            float rad = GamepadLayout.corner(i, b);
            r.set(b[0] - b[2], b[1] - b[3], b[0] + b[2], b[1] + b[3]);
            float stroke = line.getStrokeWidth();
            r.inset(stroke / 2f, stroke / 2f);
            fill.setColor(down ? Style.ACCENT : PAD_COLOR);
            fill.setAlpha(down ? Math.min(255, a + 80) : Math.round(a * 0.2f));
            canvas.drawRoundRect(r, rad, rad, fill);
            line.setColor(down ? Style.ACCENT : PAD_COLOR);
            line.setAlpha(down ? Math.min(255, a + 80) : Math.round(a * 0.56f));
            canvas.drawRoundRect(r, rad, rad, line);
            text.setColor(c.face() ? faceColor(c.button) : PAD_COLOR);
            text.setAlpha(Math.min(255, Math.round(a * 1.7f)));
            text.setTextSize(Math.min(b[3]*1.05f,GamepadLayout.unit(getWidth(),getHeight())*0.05f));
            GamepadBinding binding=layout.bindings[i];
            String label=binding==GamepadBinding.ORIGINAL ? c.label : binding.matches(aspect) ? binding.label : "!";
            float w=text.measureText(label);
            if (w>b[2]*1.7f) text.setTextSize(text.getTextSize()*b[2]*1.7f/w);
            canvas.drawText(label, b[0], b[1] - (text.descent() + text.ascent()) / 2, text);
        }

        private int faceColor(int button) {
            switch (button) {
                case GamepadLayout.A: return Style.OK;
                case GamepadLayout.B: return Style.DANGER;
                case GamepadLayout.X: return Style.ACCENT_2;
                case GamepadLayout.Y: return FACE_Y;
                default: return PAD_COLOR;
            }
        }

        private void drawStick(Canvas canvas, int i, int a) {
            Touch t = editing && !preview ? null : touchOf(i);
            float cx = b[0], cy = b[1], radius = b[2];
            if (t != null && layout.floatingSticks) {
                cx = t.ox;
                cy = t.oy;
            }
            float stroke = line.getStrokeWidth();
            fill.setColor(PAD_COLOR);
            fill.setAlpha(Math.round(a * 0.2f));
            canvas.drawCircle(cx, cy, radius - stroke / 2f, fill);
            line.setColor(PAD_COLOR);
            line.setAlpha(Math.round(a * 0.56f));
            canvas.drawCircle(cx, cy, radius - stroke / 2f, line);
            float kx = cx, ky = cy;
            if (t != null) {
                float dx = t.x - cx, dy = t.y - cy, len = (float) Math.hypot(dx, dy);
                float m = len > radius ? radius / len : 1f;
                kx = cx + dx * m;
                ky = cy + dy * m;
            }
            fill.setColor(t != null ? Style.ACCENT : PAD_COLOR);
            fill.setAlpha(t != null ? Math.min(255, a + 80) : Math.round(a * 0.45f));
            canvas.drawCircle(kx, ky, radius * 0.42f, fill);
            GamepadBinding binding=layout.bindings[i];
            if (binding!=GamepadBinding.ORIGINAL) {
                text.setTextSize(radius*0.25f);
                text.setColor(PAD_COLOR);
                canvas.drawText(binding.matches(aspect) ? binding.label : "!",kx,ky-(text.descent()+text.ascent())/2,text);
            }
        }

            private void drawDpad(Canvas canvas, int i, int a) {
            float s = b[2], half = 0.733f * s / 2f;
            Touch t=editing && !preview ? null : touchOf(i);
            int h=t==null ? GamepadHid.HAT_NONE : GamepadLayout.hat(t.x-b[0],t.y-b[1],b[2]);
            boolean up = h == 7 || h == 0 || h == 1, right = h >= 1 && h <= 3, down = h >= 3 && h <= 5, left = h >= 5 && h <= 7;
            dpadPill(canvas, b[0], b[1] - s + half, half, half * 1.1f, "▲", up, a);
            dpadPill(canvas, b[0], b[1] + s - half, half, half * 1.1f, "▼", down, a);
            dpadPill(canvas, b[0] - s + half, b[1], half * 1.1f, half, "◀", left, a);
            dpadPill(canvas, b[0] + s - half, b[1], half * 1.1f, half, "▶", right, a);
        }

        private void dpadPill(Canvas canvas, float cx, float cy, float hx, float hy, String label, boolean lit, int a) {
            r.set(cx - hx, cy - hy, cx + hx, cy + hy);
            float rad = Math.min(hx, hy) * 0.85f;
            float stroke = line.getStrokeWidth();
            r.inset(stroke / 2f, stroke / 2f);
            fill.setColor(lit ? Style.ACCENT : PAD_COLOR);
            fill.setAlpha(lit ? Math.min(255, a + 80) : Math.round(a * 0.2f));
            canvas.drawRoundRect(r, rad, rad, fill);
            line.setColor(lit ? Style.ACCENT : PAD_COLOR);
            line.setAlpha(lit ? Math.min(255, a + 80) : Math.round(a * 0.56f));
            canvas.drawRoundRect(r, rad, rad, line);
            text.setColor(PAD_COLOR);
            text.setAlpha(Math.min(255, Math.round(a * 1.7f)));
            text.setTextSize(Math.min(hx, hy) * 0.85f);
            canvas.drawText(label, cx, cy - (text.descent() + text.ascent()) / 2, text);
        }
    }
}
