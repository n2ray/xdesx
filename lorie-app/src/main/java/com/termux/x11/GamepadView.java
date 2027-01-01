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
import android.graphics.drawable.GradientDrawable;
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
        void hid(boolean needed);
        void capture();
        void state(int buttons, int hat, int lx, int ly, int rx, int ry, int lt, int rt);
        /** Nothing pressed. */
        void end();
        /** The player left the gamepad. */
        void exit();
    }

    // Unlike the app chrome, the controls can cover both black and white in the same frame.
    private static final int INK=0xff08101d, CAP=0xff111d2e, WHITE=0xfff6f9ff,
            ICE=0xff94e4ff, RIM=0xffdce9ff, SELECTED=0xff63e8ff;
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
    private GamepadMonitor monitor;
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
        menuScroll = new ScrollView(c);
        menuScroll.setBackground(Style.shell(c.getResources().getDisplayMetrics().density,14));
        menuScroll.setElevation(dp(6));
        menuScroll.addView(menu, new ScrollView.LayoutParams(-1, -2));
        menuScroll.setVisibility(GONE);
        LayoutParams mp = new LayoutParams(dp(292), -2, Gravity.CENTER);
        mp.topMargin = mp.bottomMargin = dp(12);
        addView(menuScroll, mp);

        editBar = row(c);
        // A narrow screen clips a wide toolbar: it scrolls sideways rather than losing its last buttons
        editScroll = new HorizontalScrollView(c);
        editScroll.setHorizontalScrollBarEnabled(true);
        editScroll.setHorizontalFadingEdgeEnabled(true);
        editScroll.setFadingEdgeLength(dp(14));
        editScroll.setElevation(dp(5));
        editScroll.addView(editBar);
        LayoutParams bp = new LayoutParams(-1, -2, Gravity.TOP);
        bp.setMargins(dp(6),dp(6),dp(6),dp(6));
        addView(editScroll, bp);
        editScroll.setVisibility(GONE);
        buildEditBar();

        editHint = Style.label(c, "", WHITE, 11);
        editHint.setGravity(Gravity.CENTER);
        editHint.setPadding(dp(10),dp(4),dp(10),dp(4));
        GradientDrawable hint=new GradientDrawable();
        hint.setColor(0xe5111d2e);
        hint.setCornerRadius(dp(12));
        editHint.setBackground(hint);
        editHint.setVisibility(GONE);
        LayoutParams hp = new LayoutParams(-2,-2,Gravity.BOTTOM|Gravity.CENTER_HORIZONTAL);
        hp.setMargins(dp(6),dp(6),dp(6),dp(6));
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
        applyLayout();
    }

    void hide() {
        releaseAll();
        if (preview) trial();
        closeMenu();
        if (target!=null) removeTarget();
        if (editing) stopEditing(false);
        pkg=null;
    }

    boolean editing() { return editing || preview || menuScroll.getVisibility()==VISIBLE; }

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
        new GamepadOptions(menu).actions(this::closeMenu,() -> { closeMenu(); host.exit(); });
        String style=layout.usesHid()?" · "+GamepadOptions.style(layout):"";
        item(c.getString(R.string.xd_pad_controls)+style+"  ›",() -> {
            menuScroll.scrollTo(0,0);
            controlOptions();
        });
        item(c.getString(R.string.xd_pad_menu_layout)+" · "+layout.name+"  ›",this::layoutMenu);
        item(R.string.xd_pad_edit, () -> {
            closeMenu();
            startEditing();
        });
        item(R.string.xd_pad_test, this::startTest);
        item(R.string.xd_pad_capture, () -> { closeMenu(); host.capture(); });
        if (host.nativePad() && layout.usesHid()) {
            item(c.getString(GameControls.hidReady() ? R.string.xd_pad_connected : R.string.xd_pad_pending,
                    GamepadHid.NAME) + "  ›", this::connectionHelp);
        }
        item((store.haptics()?"✓  ":"○  ")+c.getString(R.string.xd_pad_haptics_label), () -> {
            store.setHaptics(!store.haptics());
            openMenu();
        });
        menuScroll.scrollTo(0,0);
        menuScroll.setVisibility(VISIBLE);
    }

    private void controlOptions() {
        menu.removeAllViews();
        item(R.string.xd_pad_done,this::openMenu);
        // Keep the stock preset intact until the first change.
        GamepadLayout draft=layout.copy(layout.id,layout.name);
        new GamepadOptions(menu).controls(draft,
                () -> draft.swapLeft(pad.getWidth(),pad.getHeight(),pad.sizeFactor),() -> {
            saveEdits(layout,draft);
            pad.refreshLabels();
            controlOptions();
        });
    }

    private void layoutMenu() {
        menu.removeAllViews();
        menuScroll.scrollTo(0,0);
        Context c=getContext();
        item(R.string.xd_pad_cancel,this::openMenu);
        for (GamepadLayout option:store.all()) {
            if (!host.nativePad() && option.needsAndroid()) continue;
            item((option==layout?"✓  ":"")+option.name, () -> {
                use(option);
                openMenu();
            });
        }
        item(R.string.xd_pad_new, () -> {
            use(store.add(layout, store.nextName(c.getString(R.string.xd_pad_name_n))));
            openMenu();
        });
        if (!GamepadLayout.builtIn(layout.id)) {
            item(R.string.xd_pad_delete, Style.DANGER, () -> {
                store.remove(layout);
                use(store.forApp(pkg,custom));
                openMenu();
            });
        }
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

    private void connectionHelp() {
        menu.removeAllViews();
        item(R.string.xd_pad_resume,this::closeMenu);
        Context c=getContext();
        TextView hint=Style.label(c,c.getString(R.string.xd_pad_connection_help, GamepadHid.NAME),Style.TEXT,13);
        hint.setPadding(dp(10),dp(6),dp(10),dp(12));
        hint.setSingleLine(false);
        menu.addView(hint);
        menuScroll.scrollTo(0,0);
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
        applyLayout();
    }

    private void saveEdits(GamepadLayout source, GamepadLayout draft) {
        layout=store.forEditing(pkg,source);
        layout.set(draft);
        store.save();
    }

    private void applyLayout() {
        host.hid(layout.usesHid());
        pad.refreshLabels();
        for (int i=0;i<GamepadLayout.N;i++) {
            if (!layout.hidden[i] && !layout.bindings[i].matches(aspect)) {
                Toast.makeText(getContext(),R.string.xd_pad_recalibrate,Toast.LENGTH_SHORT).show();
                break;
            }
        }
    }

    // ---- the editor ----

    private void buildEditBar() {
        TextView swap=barButton(editBar,"⇅",0x207f7f7f,this::flipToolbar);
        swap.setContentDescription(getContext().getString(R.string.xd_pad_flip_toolbar));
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
                    (layout.bindings[selected].kind==GamepadBinding.HID || layout.bindings[selected].kind==GamepadBinding.TOUCH)) {
                chooseBinding();
                return;
            }
            layout.hidden[selected] = !layout.hidden[selected];
            if (GamepadLayout.CONTROLS[selected].extra()) selected=-1;
            showSelected();
        });
        barButton(editBar, R.string.xd_pad_reset_one, () -> {
            if (selected < 0) return;
            layout.resetControl(selected,defaults());
            showSelected();
        });
        barButton(editBar,R.string.xd_pad_reset_all,() -> {
            layout.set(defaults());
            selected=-1;
            showSelected();
        });
        showSelected();
    }

    private void flipToolbar() {
        LayoutParams bar=(LayoutParams)editScroll.getLayoutParams(), hint=(LayoutParams)editHint.getLayoutParams();
        boolean top=bar.gravity==Gravity.TOP;
        bar.gravity=top?Gravity.BOTTOM:Gravity.TOP;
        hint.gravity=Gravity.CENTER_HORIZONTAL|(top?Gravity.TOP:Gravity.BOTTOM);
        editScroll.setLayoutParams(bar);
        editHint.setLayoutParams(hint);
    }

    private GamepadLayout defaults() {
        return new GamepadLayout(host.nativePad()?layout.template:GamepadLayout.KEYBOARD,layout.name);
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
        if (keep) {
            saveEdits(before,layout);
            applyLayout();
        } else layout=before;
        before = null;
        editing = false;
        selected = -1;
        editScroll.setVisibility(GONE);
        editHint.setVisibility(GONE);
        if (!keep) pad.refreshLabels();
    }

    private void showSelected() {
        if (editLabel != null) {
            String name = "—";
            if (selected >= 0) {
                GamepadLayout.Control c = GamepadLayout.CONTROLS[selected];
                if (c.kind==GamepadLayout.STICK_L) name=getContext().getString(R.string.xd_pad_left_stick);
                else if (c.kind==GamepadLayout.STICK_R) name=getContext().getString(R.string.xd_pad_right_stick);
                else if (c.kind==GamepadLayout.DPAD) name=getContext().getString(R.string.xd_pad_dpad);
                else name=c.label;
                if (layout.bindings[selected].kind!=GamepadBinding.HID) name+=" → "+layout.bindings[selected].label;
                else if (layout.buttonMask(selected)!=0)
                    name=getContext().getString(R.string.xd_pad_signal,layout.caption(selected),
                            GamepadLayout.buttonNames(layout.buttonMask(selected)));
            }
            editLabel.setText(getContext().getString(R.string.xd_pad_selected, name));
        }
        if (hideButton != null) {
            hideButton.setText(getContext().getString(selected >= 0 && layout.hidden[selected] ? R.string.xd_pad_show : R.string.xd_pad_hide));
            hideButton.setEnabled(selected >= 0 && GamepadLayout.CONTROLS[selected].kind != GamepadLayout.MENU);
            hideButton.setAlpha(selected >= 0 && GamepadLayout.CONTROLS[selected].kind != GamepadLayout.MENU ? 1f : 0.4f);
        }
        pad.refreshLabels();
    }

    private void startTest() {
        closeMenu();
        trial();
    }

    private void trial() {
        pad.release();
        preview=!preview;
        trialButton.setText(!preview ? R.string.xd_pad_trial :
                editing ? R.string.xd_pad_edit : R.string.xd_pad_test_done);
        for (int i=0;i<editBar.getChildCount();i++) {
            View v=editBar.getChildAt(i);
            if (v!=trialButton) v.setVisibility(preview?GONE:VISIBLE);
        }
        LayoutParams bar=(LayoutParams)editScroll.getLayoutParams();
        bar.width=preview ? -2 : -1;
        if (preview) bar.gravity|=Gravity.CENTER_HORIZONTAL;
        else bar.gravity&=~Gravity.HORIZONTAL_GRAVITY_MASK;
        editScroll.setLayoutParams(bar);
        editScroll.scrollTo(0,0);
        editScroll.setVisibility(preview || editing ? VISIBLE : GONE);
        editHint.setVisibility(preview || editing ? VISIBLE : GONE);
        if (preview) {
            monitor=new GamepadMonitor(editHint,layout,pad::pressed,pad.trail);
            monitor.update(0,0,0,0,0,0,0);
        } else {
            editHint.removeCallbacks(monitor);
            monitor=null;
            editHint.setText(getContext().getString(R.string.xd_pad_edit_hint,layout.name));
        }
        if (overlay) setBackgroundColor(preview ? 0x9908101d : 0);
        pad.refreshLabels();
    }

    private void addKey() {
        for (int i=0;i<GamepadLayout.N;i++) {
            if (!GamepadLayout.CONTROLS[i].extra() || !layout.hidden[i]) continue;
            selected=i;
            // Only bind() reveals the slot. Cancelling leaves the layout unchanged.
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
        if (host.nativePad() && !control.directional()) item(R.string.xd_pad_pad_bind,() -> {
            menuScroll.scrollTo(0,0);
            new GamepadOptions(menu).picker(layout,layout.bindings[selected].mask,this::chooseBinding,this::bind);
        });
        if (host.nativePad() && !control.extra() && layout.bindings[selected]!=GamepadBinding.ORIGINAL)
            item(R.string.xd_pad_original,() -> bind(GamepadBinding.ORIGINAL));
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
        int faces=-1;
        /** Where it went down: a floating stick's centre. */
        float ox, oy, x, y;
        /** Editing: from the finger to the control's centre; and whether it moved enough to be a drag. */
        float dx, dy;
        boolean dragging;
    }

    private final class Pad extends View {
        private final GamepadGestures gestures=new GamepadGestures();
        private final String[] arrows={"↑","↗","→","↘","↓","↙","←","↖"};
        private int dpad=GamepadHid.HAT_NONE;
        private final StringBuilder trail=new StringBuilder(10);
        private final Runnable clearTrail=() -> { trail.setLength(0); invalidate(); };
        private final SparseArray<Touch> touches = new SparseArray<>(GamepadLayout.N);
        private final Touch[] fingers = new Touch[32]; // Android pointer IDs are 0..31.
        private final float dp=getResources().getDisplayMetrics().density;
        private final int slop=android.view.ViewConfiguration.get(getContext()).getScaledTouchSlop();
        private float sizeFactor=1;
        private final String[] captions=new String[GamepadLayout.N];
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
            for (int i=0;i<fingers.length;i++) fingers[i]=new Touch();
            line.setStyle(Paint.Style.STROKE);
            line.setStrokeCap(Paint.Cap.ROUND);
            dashed.setStyle(Paint.Style.STROKE);
            dashed.setStrokeWidth(Math.max(1f, Style.dp(c, 1.5f)));
            dashed.setPathEffect(new DashPathEffect(new float[]{Style.dp(c, 6), Style.dp(c, 5)}, 0));
            text.setTextAlign(Paint.Align.CENTER);
            text.setFakeBoldText(true);
        }

        /** Resolve the labels on a layout change, not during pointer movement. */
        private void refreshLabels() {
            gestures.arrange(layout,getWidth(),getHeight(),sizeFactor);
            for (int i=0;i<GamepadLayout.N;i++) {
                GamepadBinding binding=layout.bindings[i];
                GamepadLayout.Control control=GamepadLayout.CONTROLS[i];
                String label=layout.caption(i);
                if (!binding.matches(aspect)) label="!";
                else if (binding.kind==GamepadBinding.TOUCH) {
                    // Distinguish mapped buttons without changing the saved touch target.
                    String key=control.kind==GamepadLayout.STICK_L ? "L" :
                            control.kind==GamepadLayout.STICK_R ? "R" : control.label;
                    label=key+binding.label;
                }
                if (label.length()>5 && label.indexOf('+')>=0)
                    label=label.replace("Ctrl+","⌃").replace("Shift+","⇧").replace("Alt+","⌥");
                captions[i]=label;
            }
            invalidate();
        }

        void release() {
            touches.clear();
            output.release();
            if (sentAny) host.end();
            sentAny = false;
            buttons = 0;
            hat = dpad = GamepadHid.HAT_NONE;
            removeCallbacks(clearTrail);
            trail.setLength(0);
            lx = ly = rx = ry = lt = rt = 0;
            if (preview) monitor.update(buttons,lx,ly,rx,ry,lt,rt);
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
            else if (preview) node.setContentDescription(getContext().getString(
                    editing ? R.string.xd_pad_edit : R.string.xd_pad_test_done));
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
            float W = getWidth(), H = getHeight(), f = sizeFactor;
            int a = e.getActionMasked();
            if (a==MotionEvent.ACTION_DOWN && touches.size()>0) release();
            if (a == MotionEvent.ACTION_CANCEL) {
                release();
                return true;
            }
            if (a == MotionEvent.ACTION_DOWN || a == MotionEvent.ACTION_POINTER_DOWN) {
                int k = e.getActionIndex();
                float x = e.getX(k), y = e.getY(k);
                int hit = layout.hit(x, y, W, H, f, false, tmp);
                int faces=gestures.faces(layout,hit,x,y,0);
                if (faces>0) hit=Integer.numberOfTrailingZeros(faces);
                if (hit<0 && overlay && !editing && !preview && a==MotionEvent.ACTION_DOWN) return false;
                if (hit >= 0 && GamepadLayout.CONTROLS[hit].kind == GamepadLayout.MENU) {
                    return preview || performClick();
                }
                if (hit>=0 && !layout.bindings[hit].matches(aspect)) {
                    Toast.makeText(getContext(),R.string.xd_pad_recalibrate,Toast.LENGTH_SHORT).show();
                    return true;
                }
                if (hit >= 0 && (faces>0 || !pressed(hit))) {
                    if (store.haptics()) performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                    Touch t=fingers[e.getPointerId(k)];
                    t.control = hit;
                    t.faces=faces;
                    t.ox = t.x = x;
                    t.oy = t.y = y;
                    touches.put(e.getPointerId(k), t);
                }
            } else if (a == MotionEvent.ACTION_MOVE) {
                // Android batches fast rolls into one event. Preserve intermediate digital changes only.
                for (int h=0;h<e.getHistorySize();h++) if (move(e,h,W,H,f)) update(W,H,f);
                move(e,-1,W,H,f);
            } else if (a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_POINTER_UP) {
                touches.remove(e.getPointerId(e.getActionIndex()));
            }
            update(W,H,f);
            invalidate();
            return true;
        }

        private boolean move(MotionEvent e,int history,float w,float h,float f) {
            boolean changed=false;
            for (int k=0;k<e.getPointerCount();k++) {
                Touch t=touches.get(e.getPointerId(k));
                if (t==null) continue;
                boolean direction=GamepadLayout.CONTROLS[t.control].kind==GamepadLayout.DPAD;
                if (history>=0 && t.faces<0 && !direction) continue;
                float x=history<0 ? e.getX(k) : e.getHistoricalX(k,history);
                float y=history<0 ? e.getY(k) : e.getHistoricalY(k,history);
                if (x==t.x && y==t.y) continue;
                if (!preview && history<0 && layout.bindings[t.control].kind==GamepadBinding.LOOK)
                    output.look((x-t.x)*layout.sensitivity,(y-t.y)*layout.sensitivity);
                t.x=x;
                t.y=y;
                if (t.faces>=0) {
                    int hit=layout.hit(x,y,w,h,f,false,tmp);
                    int next=Math.max(0,gestures.faces(layout,hit,x,y,t.faces));
                    if (next!=t.faces && Integer.bitCount(next)==2 && store.haptics())
                        performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK);
                    changed|=t.faces!=next;
                    t.faces=next;
                } else if (direction && history>=0) {
                    layout.box(t.control,w,h,f,tmp);
                    changed|=GamepadGestures.hat(x-tmp[0],y-tmp[1],tmp[2],layout.fighting,dpad)!=dpad;
                }
            }
            return changed;
        }

        /** The state from the fingers, sent when it changed. */
        private void update(float W, float H, float f) {
            int nb = 0, nh = GamepadHid.HAT_NONE, nlx = 0, nly = 0, nrx = 0, nry = 0, nlt = 0, nrt = 0;
            int direction=GamepadHid.HAT_NONE;
            for (int k = 0; k < touches.size(); k++) {
                Touch t = touches.valueAt(k);
                GamepadLayout.Control c = GamepadLayout.CONTROLS[t.control];
                layout.box(t.control, W, H, f, b);
                GamepadBinding binding=layout.bindings[t.control];
                float cx = layout.floatingSticks && c.kind!=GamepadLayout.DPAD ? t.ox : b[0];
                float cy = layout.floatingSticks && c.kind!=GamepadLayout.DPAD ? t.oy : b[1];
                if (c.kind==GamepadLayout.DPAD)
                    direction=GamepadGestures.hat(t.x-cx,t.y-cy,b[2],layout.fighting,dpad);
                if (c.directional() && (c.kind!=GamepadLayout.DPAD || binding.kind==GamepadBinding.TOUCH))
                    layout.stick((t.x-cx)/b[2],(t.y-cy)/b[3],axes);
                if (!preview && binding.kind!=GamepadBinding.HID) {
                    switch (binding.kind) {
                        case GamepadBinding.CHORD:
                            for (int scan:binding.scans) output.press(scan);
                            break;
                        case GamepadBinding.DIRECTIONS:
                            output.direction(binding,c.kind==GamepadLayout.DPAD ? direction :
                                    GamepadLayout.hat(axes[0],axes[1],32767));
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
                    case GamepadLayout.BUTTON:
                        int mask=t.faces>=0 ? GamepadGestures.buttons(layout,t.faces) : layout.buttonMask(t.control);
                        int pull=c.kind==GamepadLayout.TRIGGER ? GamepadLayout.trigger(t.y-t.oy,b[3]) : 255;
                        if ((mask & (1<<(GamepadLayout.L2-1)))!=0) nlt=Math.max(nlt,pull);
                        if ((mask & (1<<(GamepadLayout.R2-1)))!=0) nrt=Math.max(nrt,pull);
                        if (pull>=128) nb|=mask;
                        break;
                    case GamepadLayout.DPAD:
                        nh=direction;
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
            if (direction!=dpad && direction!=GamepadHid.HAT_NONE &&
                    (preview || layout.fighting && layout.showTrail)) {
                if (trail.length()==10) trail.deleteCharAt(0);
                trail.append(arrows[direction]);
                if (!preview) {
                    removeCallbacks(clearTrail);
                    postDelayed(clearTrail,1300);
                }
            }
            dpad=direction;
            if (preview) {
                monitor.update(nb,nlx,nly,nrx,nry,nlt,nrt);
                return;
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
            float W = getWidth(), H = getHeight(), f = sizeFactor;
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
                    Touch t=fingers[e.getPointerId(0)];
                    t.dragging=false;
                    t.control = hit;
                    t.faces=-1;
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
                if (!t.dragging && Math.hypot(x - t.ox, y - t.oy) > slop) t.dragging = true;
                if (t.dragging) {
                    layout.moveTo(t.control, x + t.dx, y + t.dy, W, H, f);
                    invalidate();
                }
            } else if (a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_CANCEL
                    || a == MotionEvent.ACTION_POINTER_UP && touches.get(e.getPointerId(k))!=null) {
                touches.clear();
            }
            return true;
        }

        @Override protected void onSizeChanged(int w, int h, int ow, int oh) {
            // The screen turned: fingers would be held by controls that moved
            if (touches.size() > 0) release();
            sizeFactor=Math.min(1.13f,GamepadLayout.sizeFactor(GamepadLayout.unit(w,h),
                    getResources().getDisplayMetrics().ydpi));
            gestures.arrange(layout,w,h,sizeFactor);
        }

        @Override protected void onDraw(Canvas canvas) {
            float w=getWidth(), h=getHeight(), f=sizeFactor;
            boolean edit=editing && !preview;
            if (edit) canvas.drawColor(0x55061020);
            int alpha=Math.round(layout.opacity*255);
            if (edit) gestures.arrange(layout,w,h,f);
            line.setStrokeCap(Paint.Cap.BUTT);
            for (int i=0;i<gestures.count;i++) {
                GamepadGestures.Link link=gestures.links[i];
                boolean lit=false;
                if (!edit) for (int k=0;k<touches.size();k++) lit|=touches.valueAt(k).faces==link.controls;
                float dx=link.ux*link.half, dy=link.uy*link.half;
                line.setColor(lit ? SELECTED : ICE);
                line.setAlpha(lit ? 236 : edit ? 144 : Math.max(42,alpha/2));
                line.setStrokeWidth(2*link.radius);
                canvas.drawLine(link.x-dx,link.y-dy,link.x+dx,link.y+dy,line);
            }
            line.setStrokeCap(Paint.Cap.ROUND);
            for (int i=0;i<GamepadLayout.N;i++) {
                GamepadLayout.Control c=GamepadLayout.CONTROLS[i];
                if (preview && c.kind==GamepadLayout.MENU) continue;
                if (layout.hidden[i] && (!edit || c.extra())) continue;
                layout.box(i,w,h,f,b);
                int a=layout.hidden[i] ? 12 : edit ? 180 : c.kind==GamepadLayout.MENU ? Math.max(alpha,144) : alpha;
                Touch t=edit ? null : touchOf(i);
                switch (c.kind) {
                    case GamepadLayout.STICK_L:
                    case GamepadLayout.STICK_R: drawStick(canvas,i,t,a); break;
                    case GamepadLayout.DPAD: drawDpad(canvas,t,a); break;
                    default: drawButton(canvas,i,t,a);
                }
                if (edit && (layout.hidden[i] || selected==i)) drawSelection(canvas,i);
            }
        }

        private Touch touchOf(int i) {
            for (int k=0;k<touches.size();k++) {
                Touch t=touches.valueAt(k);
                if (t.faces>=0 ? (t.faces & (1<<i))!=0 : t.control==i) return t;
            }
            return null;
        }

        boolean pressed(int i) { return touchOf(i)!=null; }

        private void drawSelection(Canvas canvas,int i) {
            float rad=GamepadLayout.corner(i,b);
            r.set(b[0]-b[2],b[1]-b[3],b[0]+b[2],b[1]+b[3]);
            if (selected!=i) {
                dashed.setColor(0x8cffffff);
                canvas.drawRoundRect(r,rad,rad,dashed);
                return;
            }
            line.setStrokeWidth(4*dp);
            line.setColor(INK);
            canvas.drawRoundRect(r,rad,rad,line);
            line.setStrokeWidth(2*dp);
            line.setColor(SELECTED);
            canvas.drawRoundRect(r,rad,rad,line);
            fill.setColor(SELECTED);
            canvas.drawCircle(r.left,b[1],3*dp,fill);
            canvas.drawCircle(r.right,b[1],3*dp,fill);
        }

        /** A dark keycap and outside keyline bound a light inner rim on any game background. */
        private void cap(Canvas canvas,float cx,float cy,float hx,float hy,float corner,
                         int color,int alpha,int rim,int rimAlpha) {
            float stroke=Math.min(1.25f*dp,Math.min(hx,hy)*.16f);
            r.set(cx-hx,cy-hy,cx+hx,cy+hy);
            r.inset(stroke,stroke);
            fill.setColor(color);
            fill.setAlpha(alpha);
            canvas.drawRoundRect(r,corner,corner,fill);
            line.setColor(INK);
            line.setAlpha(Math.min(245,rimAlpha+32));
            line.setStrokeWidth(stroke*2.6f);
            canvas.drawRoundRect(r,corner,corner,line);
            line.setColor(rim);
            line.setAlpha(rimAlpha);
            line.setStrokeWidth(stroke);
            canvas.drawRoundRect(r,corner,corner,line);
        }

        private void label(Canvas canvas,String value,float x,float y,float size,float width,int color,int alpha) {
            text.setTextSize(size);
            float measured=text.measureText(value);
            if (measured>width) text.setTextSize(size*width/measured);
            float baseline=y-(text.descent()+text.ascent())*.5f;
            if (color!=INK) {
                text.setStyle(Paint.Style.FILL_AND_STROKE);
                text.setStrokeWidth(dp*1.65f);
                text.setColor(INK);
                text.setAlpha(alpha*3/4);
                canvas.drawText(value,x,baseline,text);
                text.setStyle(Paint.Style.FILL);
            }
            text.setColor(color);
            text.setAlpha(alpha);
            canvas.drawText(value,x,baseline,text);
        }

        private int accent(int button) {
            switch (button) {
                case GamepadLayout.A: return 0xff8ef4ae;
                case GamepadLayout.B: return 0xffff9697;
                case GamepadLayout.X: return 0xff8fc6ff;
                case GamepadLayout.Y: return 0xffffd477;
                default: return ICE;
            }
        }

        private void drawButton(Canvas canvas,int i,Touch t,int a) {
            GamepadLayout.Control c=GamepadLayout.CONTROLS[i];
            GamepadBinding binding=layout.bindings[i];
            boolean down=t!=null, face=c.face() && binding.kind==GamepadBinding.HID;
            int color=face ? accent(layout.faceButton(i)) : ICE;
            float hx=b[2], hy=b[3];
            cap(canvas,b[0],b[1],hx,hy,GamepadLayout.corner(i,b),
                    down?color:CAP,down?244:Math.min(235,59+a),down?WHITE:face?color:RIM,
                    down?255:Math.min(222,42+a));
            float size=Math.min(hy*1.13f,Math.max(13*dp,GamepadLayout.unit(getWidth(),getHeight())*.051f));
            label(canvas,captions[i],b[0],b[1],size,hx*1.72f,down?INK:face?color:WHITE,
                    down?255:Math.min(255,60+a*3/2));
            if (down && c.kind==GamepadLayout.TRIGGER && binding.kind==GamepadBinding.HID) {
                float pull=GamepadLayout.trigger(t.y-t.oy,hy)/255f;
                line.setColor(INK);
                line.setStrokeWidth(2*dp);
                canvas.drawLine(b[0]-hx*.6f,b[1]+hy*.61f,b[0]+hx*(1.2f*pull-.6f),b[1]+hy*.61f,line);
            }
        }

        private void drawStick(Canvas canvas,int i,Touch t,int a) {
            float cx=b[0],cy=b[1],radius=b[2],knob=radius*.48f;
            boolean live=t!=null;
            if (live && layout.floatingSticks) {
                cx=GamepadLayout.clamp(t.ox,radius,getWidth()-radius);
                cy=GamepadLayout.clamp(t.oy,radius,getHeight()-radius);
            }
            cap(canvas,cx,cy,radius,radius,radius,CAP,Math.min(208,35+a*3/4),
                    live?ICE:RIM,live?238:Math.min(212,48+a));
            line.setColor(live?ICE:RIM);
            line.setAlpha(Math.min(218,30+a));
            line.setStrokeWidth(dp*1.65f);
            float start=radius*.77f,end=radius*.87f;
            canvas.drawLine(cx,cy-start,cx,cy-end,line);
            canvas.drawLine(cx,cy+start,cx,cy+end,line);
            canvas.drawLine(cx-start,cy,cx-end,cy,line);
            canvas.drawLine(cx+start,cy,cx+end,cy,line);
            float x=cx,y=cy;
            if (live) {
                float dx=t.x-(layout.floatingSticks?t.ox:cx),dy=t.y-(layout.floatingSticks?t.oy:cy);
                float travel=(radius-knob-1.5f*dp)/Math.max(radius,(float)Math.hypot(dx,dy));
                x+=dx*travel;
                y+=dy*travel;
            }
            cap(canvas,x,y,knob,knob,knob,live?ICE:0xff394b63,live?250:Math.min(245,74+a),
                    live?WHITE:RIM,live?255:Math.min(230,52+a));
            GamepadBinding binding=layout.bindings[i];
            String value=binding==GamepadBinding.ORIGINAL ? (GamepadLayout.CONTROLS[i].kind==GamepadLayout.STICK_L?"L":"R")
                    : captions[i];
            label(canvas,value,x,y,knob*.84f,knob*1.78f,live?INK:WHITE,live?255:Math.min(255,58+a*3/2));
        }

        private void drawDpad(Canvas canvas,Touch t,int a) {
            float s=b[2], half=.34f*s, shift=s-half;
            int h=t==null ? GamepadHid.HAT_NONE : dpad;
            cap(canvas,b[0],b[1],s,s,s,CAP,Math.min(200,24+a*2/3),RIM,Math.min(165,24+a/2));
            if (layout.fighting) {
                float radius=s*.57f;
                r.set(b[0]-radius,b[1]-radius,b[0]+radius,b[1]+radius);
                line.setStrokeCap(Paint.Cap.BUTT);
                line.setStrokeWidth(.74f*s);
                for (int i=0;i<8;i++) {
                    boolean lit=h==i;
                    float angle=i*45-90;
                    line.setColor(lit ? ICE : 0xff394b63);
                    line.setAlpha(lit ? 246 : Math.min(196,42+a));
                    canvas.drawArc(r,angle-21,42,false,line);
                    float x=b[0]+radius*(float)Math.cos(Math.toRadians(angle));
                    float y=b[1]+radius*(float)Math.sin(Math.toRadians(angle));
                    label(canvas,arrows[i],x,y,s*.33f,s*.38f,lit ? INK : WHITE,lit ? 255 : Math.min(245,88+a));
                }
                line.setStrokeCap(Paint.Cap.ROUND);
                if (!preview && trail.length()>0) {
                    float y=b[1]-s-14*dp;
                    if (y<12*dp) y=b[1]+s+14*dp;
                    float width=Math.min(getWidth()*.45f,(12+trail.length()*8)*dp);
                    float x=GamepadLayout.clamp(b[0],width,getWidth()-width);
                    cap(canvas,x,y,width,12*dp,12*dp,INK,215,ICE,140);
                    label(canvas,trail.toString(),x,y,15*dp,width*1.85f,WHITE,255);
                }
                return;
            }
            dpadPill(canvas,b[0],b[1]-shift,half,"▲",h==7 || h==0 || h==1,a);
            dpadPill(canvas,b[0],b[1]+shift,half,"▼",h>=3 && h<=5,a);
            dpadPill(canvas,b[0]-shift,b[1],half,"◀",h>=5 && h<=7,a);
            dpadPill(canvas,b[0]+shift,b[1],half,"▶",h>=1 && h<=3,a);
        }

        private void dpadPill(Canvas canvas,float x,float y,float half,String arrow,boolean lit,int a) {
            cap(canvas,x,y,half,half,half*.6f,lit?ICE:CAP,lit?250:Math.min(238,56+a),RIM,Math.min(215,39+a));
            label(canvas,arrow,x,y,half*1.12f,half*1.12f,lit?INK:WHITE,lit?255:Math.min(255,60+a*3/2));
        }
    }
}
