// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import com.termux.x11.screenshare.MacPerformance;

import android.app.Activity;
import android.app.Dialog;
import android.content.Context;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.view.Gravity;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import com.termux.x11.app.R;
import java.util.Locale;

/** Phone-only controls. The session owns the timeout, fullscreen transitions and IME. */
final class XdesxPhoneControls {
    interface Actions {
        boolean canPlay();
        boolean playing();
        void gameControls(boolean custom);
        void touchpad();
        void prepareCapture();
        boolean canSwitchRenderer();
        boolean landscapeTrackpad();
        void setLandscapeTrackpad(boolean enabled);
        boolean leaveFullscreenOnChange();
        void setLeaveFullscreenOnChange(boolean enabled);
        boolean canStartPhoneDesktop();
        boolean usingPhoneDesktop();
        void startPhoneDesktop();
        void keyboard();
        void rotatePhone(boolean landscape);
        void exitFullscreen();
        void toggleGame();
        Runnable quitTarget();
        String displaySummary();
        void bringBack();
        void recover();
        boolean hasWindowLayers();
        boolean restoreDisplay();
        void permissions();
        XdesxCast wireless();
        /** False when the phone has to be set up first, which then has the screen. */
        boolean wirelessReady();
        void openWireless(Runnable open);
        /** The desktop is on a cable: no wireless display meanwhile. */
        boolean onCable();
        void endSession();
        void idleMinutes(int minutes);
        void menuDismissed();
        void outputsChanged();
        /** Text entry in a dialog of these controls started or ended. */
        void typingChanged();
    }

    private enum RowKind { ACTION, PAGE, DESTRUCTIVE }
    private enum Page { MORE, CAPTURE, CONTROLS, PLATFORM, APPS, GUIDE, TIMEOUT, KEYS, WIRELESS, AUDIO, SCREEN, HELP, RECOVERY, UPDATE, END, QUIT }
    private static final int WRAP = -2, MATCH = -1;
    private static final int[] MINUTES = {1, 5, 10, 15, 0};
    private final Activity host;
    private final OpenPlatform platform;
    private final Runnable platformChanged = this::refreshPlatform;
    private OpenPlatform.Entry shownSession;
    private AllowedApps allowedApps;
    private ScrollView scrolled;
    private Page scrolledPage;
    private String shownPlatform;
    private boolean touched, late;
    private final PhoneControlBar bar;
    private final DesktopCapture capture;
    private android.widget.Chronometer timer;
    private CaptureToolbar captureTools;
    private final LinearLayout root;
    private boolean rail,railLeft;
    private final PhoneFunctionKeys functionKeys;
    private final Actions actions;
    private Context labels;
    private Locale locale;
    private String palette;
    private boolean dark, fullscreen, nativeApp, gameAvailable, gameActive, keyboardVisible, phoneDesktop, cable;
    private int minutes, width, height;
    private float fontScale;
    private Dialog sheet;
    private Page page;
    private Runnable end, quit;
    private LinearLayout profileTabs;
    private PhoneKeyEditor keyEditor;
    private Dialog nameForm;

    XdesxPhoneControls(Activity host, LinearLayout root, PhoneFunctionKeys functionKeys, DesktopCapture capture, Actions actions) {
        this.host = host;
        platform = OpenPlatform.get(host);
        platform.listen(platformChanged);
        this.functionKeys = functionKeys;
        this.capture = capture;
        this.actions = actions;
        this.root=root;
        AudioRoute.get(host).setListener(new AudioRoute.Listener() {
            public void onOutputsChanged() {
                actions.outputsChanged();
                if (showing() && (page == Page.MORE || page == Page.AUDIO)) renderSheet();
            }
            public void onAudioMessage(String message) {
                android.widget.Toast.makeText(host,message,android.widget.Toast.LENGTH_LONG).show();
            }
        });
        bar = new PhoneControlBar(host);
        root.addView(bar, MATCH, WRAP);
        update(null, false, false, false, false, false, 5);
    }

    int railWidth() { return rail ? bar.getLayoutParams().width : 0; }

    /** Landscape: a rail on the camera's edge. Portrait: a strip at the top as tall as the camera hole, where a
     *  two-handed grip does not reach (the bottom corners did, and opened More by mistake). */
    void placeToolbar(boolean side,boolean left,android.graphics.Rect cutout) {
        boolean moved=rail!=side || railLeft!=left || root.indexOfChild(bar)!=(side && !left?root.getChildCount()-1:0);
        bar.setCutout(cutout);
        int width=side?Math.max(dp(ClassicTheme.RAIL_WIDTH_DP),cutout.width()):MATCH;
        int height=side?MATCH:Math.max(dp(ClassicTheme.STRIP_HEIGHT_DP),cutout.bottom);
        if (!moved) {
            android.view.ViewGroup.LayoutParams lp=bar.getLayoutParams();
            if (lp.width!=width || lp.height!=height) {
                lp.width=width; lp.height=height;
                bar.setLayoutParams(lp);
            }
            return;
        }
        rail=side;
        railLeft=left;
        root.removeView(bar);
        bar.setOrientation(side?LinearLayout.VERTICAL:LinearLayout.HORIZONTAL);
        root.addView(bar,side && !left?root.getChildCount():0,new LinearLayout.LayoutParams(width,height));
        renderBar();
    }

    void update(XdesxPanelState panel, boolean fullscreen, boolean nativeApp, boolean gameAvailable, boolean gameActive, boolean keyboardVisible, int idleMinutes) {
        Configuration config = host.getResources().getConfiguration();
        Locale l = panel == null ? config.getLocales().get(0) : panel.locale();
        boolean night = panel == null ? (config.uiMode & Configuration.UI_MODE_NIGHT_MASK) ==
                Configuration.UI_MODE_NIGHT_YES : panel.isDark();
        boolean appearance = !Style.desktopPalette.equals(palette) || !l.equals(locale) || night != dark || fontScale != config.fontScale ||
                width != config.screenWidthDp || height != config.screenHeightDp;
        boolean toolbar = appearance || fullscreen != this.fullscreen || nativeApp != this.nativeApp ||
                gameAvailable != this.gameAvailable || gameActive != this.gameActive || keyboardVisible != this.keyboardVisible ||
                actions.usingPhoneDesktop() != phoneDesktop;
        boolean refreshSheet = appearance || minutes != idleMinutes || ((page == Page.MORE || page == Page.CONTROLS || page == Page.CAPTURE) && nativeApp != this.nativeApp);
        palette = Style.desktopPalette;
        dark = night;
        locale = l;
        fontScale = config.fontScale;
        width = config.screenWidthDp;
        height = config.screenHeightDp;
        this.fullscreen = fullscreen;
        this.nativeApp = nativeApp;
        this.gameAvailable = gameAvailable;
        this.gameActive = gameActive;
        this.keyboardVisible = keyboardVisible;
        phoneDesktop = actions.usingPhoneDesktop();
        minutes = idleMinutes;
        if (appearance) {
            Configuration local = new Configuration(config);
            local.setLocale(l);
            labels = host.createConfigurationContext(local);
        }
        if (appearance && captureTools != null) captureTools.style(labels,dark);
        if (toolbar) renderBar();
        if (page==Page.QUIT && !nativeApp) {
            quit=null;
            page=Page.MORE;
            refreshSheet=true;
        }
        boolean onCable = actions.onCable();
        if (refreshSheet && showing()) renderSheet();
        if (onCable != cable) { cable = onCable; wirelessChanged(); }
    }

    void showPlatform() { show(Page.PLATFORM); }

    boolean showing() { return sheet != null && sheet.isShowing(); }
    boolean typing() { return nameForm != null && nameForm.isShowing() || allowedApps != null; }

    void confirmEnd(Runnable confirmed) {
        end = confirmed;
        show(Page.END);
    }

    void close() {
        if (timer != null) timer.stop();
        platform.forget(platformChanged);
        AudioRoute.get(host).setListener(null);
        if (sheet != null) sheet.dismiss();
        if (bar.getParent() instanceof LinearLayout) ((LinearLayout)bar.getParent()).removeView(bar);
    }

    private int dp(int value) { return Math.round(host.getResources().getDisplayMetrics().density * value); }
    private int ink() { return Style.TEXT; }
    private int muted() { return Style.TEXT_DIM; }
    private int surface() { return Style.BACKGROUND; }
    private int card() { return Style.SURFACE; }
    private int danger() { return ClassicTheme.danger(dark); }
    private String text(int id) { return labels.getString(id); }
    private String interval(int n) {
        return n == 0 ? text(R.string.xu_pad_never) : labels.getString(R.string.xu_pad_minutes, n);
    }

    private GradientDrawable shape(int color, int radius) {
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(color);
        bg.setCornerRadius(dp(radius));
        return bg;
    }

    private Drawable ripple(int color, int radius) {
        return new RippleDrawable(ColorStateList.valueOf(ClassicTheme.press(dark)),
                shape(color, radius), shape(Color.WHITE, radius));
    }

    private TextView label(String value, int sp, int color, boolean medium) {
        TextView v = new TextView(host);
        v.setText(value);
        v.setTextSize(sp);
        v.setTextColor(color);
        if (medium) v.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        return v;
    }

    private Drawable icon(int resource, int color, int size) {
        Drawable icon = host.getDrawable(resource).mutate();
        icon.setTint(color);
        icon.setBounds(0, 0, dp(size), dp(size));
        return icon;
    }

    private void renderBar() {
        if (timer != null) { timer.stop(); timer = null; }
        bar.removeAllViews();
        bar.setBackgroundColor(Style.SURFACE_RAISED);
        if (rail) bar.setPadding(0,0,0,0);
        else bar.setPadding(dp(8), dp(4), dp(8), dp(4));
        barAction(R.string.xu_pad_keyboard, R.drawable.xd_ic_keyboard, keyboardVisible, actions::keyboard);
        barAction(R.string.xu_fn_keys,R.drawable.xu_fn_keys,functionKeys.getVisibility()==View.VISIBLE,() -> {
            functionKeys.toggle();
            renderBar();
        });
        if (capture.recording() && !toolsVisible()) addTimer();
        else if (phoneDesktop || nativeApp || actions.onCable() || capture.available() || toolsVisible())
            barAction(R.string.xu_capture_tools,R.drawable.xu_camera,toolsVisible(),
                    () -> { if (toolsVisible()) hideCaptureTools(); else quickCapture(); });
        if (fullscreen) barAction(R.string.xu_exit_fullscreen, R.drawable.xu_bar_window, true, actions::exitFullscreen);
        if (gameAvailable) barAction(gameActive ? R.string.xu_pad_exit_game : R.string.xu_direct_game_input,
                R.drawable.xu_bar_game, gameActive, actions::toggleGame);
        // Only there does it change anything: the pad has its own half in portrait, and all of the phone with another screen
        if (rail && phoneDesktop) {
            boolean enabled = actions.landscapeTrackpad();
            barAction(R.string.xu_phone_landscape_trackpad, enabled ? R.drawable.xu_trackpad : R.drawable.xu_trackpad_off,
                    enabled, () -> {
                actions.setLandscapeTrackpad(!actions.landscapeTrackpad());
                renderBar();
            });
        }
        boolean landscape = host.getResources().getConfiguration().orientation == Configuration.ORIENTATION_LANDSCAPE;
        barAction(landscape ? R.string.xu_switch_portrait : R.string.xu_switch_landscape,
                landscape ? R.drawable.xu_rotate_to_landscape : R.drawable.xu_rotate_to_portrait, false, () -> actions.rotatePhone(!landscape));
        if (platform.current() != null)
            barAction(R.string.ai_title, R.drawable.xd_ic_platform, true, this::showPlatform);
        barAction(R.string.xu_pad_more, R.drawable.xu_pad_more, platform.current()!=null, () -> show(Page.MORE));
        if(page==Page.MORE && showing())bar.post(() -> {
            if(page==Page.MORE && showing())renderSheet();
        });
    }

    /** A wireless display came or went, or a receiver was found. */
    void wirelessChanged() {
        if (!showing()) return;
        if (page == Page.WIRELESS && actions.onCable()) show(Page.MORE);
        else if (page == Page.WIRELESS || page == Page.MORE) renderSheet();
    }

    /** Says once that there is a new version, unless the user is in the menu already. */
    boolean offerUpdate() {
        if (showing() || typing()) return false;
        show(Page.UPDATE);
        return true;
    }

    void updateChanged() {
        if (showing() && (page == Page.UPDATE || page == Page.MORE)) renderSheet();
    }

    private String updateStatus() {
        AppUpdate update = AppUpdate.get(host);
        String version = update.available();
        switch (update.state()) {
            case CHECKING: return text(R.string.xu_update_checking);
            case DOWNLOADING: return update.percent() + " %";
            case READY: return text(R.string.xu_update_ready);
            default: return version != null ? labels.getString(R.string.xu_update_new,version) : AppUpdate.current();
        }
    }

    private void updatePage(LinearLayout body) {
        AppUpdate update = AppUpdate.get(host);
        AppUpdate.Phase state = update.state();
        String version = update.available();
        note(body,version != null ? labels.getString(R.string.xu_update_detail,version,AppUpdate.current()) :
                labels.getString(update.checked() ? R.string.xu_update_current : R.string.xu_update_installed,AppUpdate.current()));
        if (update.problem() != AppUpdate.Problem.NONE) note(body,text(update.problem() == AppUpdate.Problem.CHECK ?
                R.string.xu_update_check_failed : update.problem() == AppUpdate.Problem.DOWNLOAD ?
                R.string.xu_update_download_failed : R.string.xu_update_install_failed));
        if (state == AppUpdate.Phase.DOWNLOADING) {
            row(body,text(R.string.xu_update_downloading),R.drawable.xu_update,update.percent()+" %",RowKind.ACTION,() -> {}).setEnabled(false);
            row(body,text(R.string.xu_cancel),R.drawable.xd_ic_close,null,RowKind.ACTION,update::cancel);
        } else if (version != null && state != AppUpdate.Phase.CHECKING) {
            row(body,text(state == AppUpdate.Phase.READY ? R.string.xu_update_continue : R.string.xu_update_install),R.drawable.xu_update,null,RowKind.ACTION,update::update);
        } else {
            boolean checking = state == AppUpdate.Phase.CHECKING;
            row(body,text(checking ? R.string.xu_update_checking : R.string.xu_update_check),R.drawable.xu_update,null,RowKind.ACTION,
                    () -> update.check(true)).setEnabled(!checking);
        }
        row(body,text(R.string.xu_update_notes),R.drawable.xu_toolbar_help,null,RowKind.ACTION,() -> run(() -> {
            try {
                host.startActivity(new android.content.Intent(android.content.Intent.ACTION_VIEW,android.net.Uri.parse(update.page())));
            } catch (android.content.ActivityNotFoundException e) {
                android.widget.Toast.makeText(host,update.page(),android.widget.Toast.LENGTH_LONG).show();
            }
        }));
        switchRow(body,R.string.xu_update_auto,0,update.automatic(),update::setAutomatic);
    }

    void showCapture() {
        actions.prepareCapture();
        show(Page.CAPTURE);
    }

    private boolean toolsVisible() {
        return captureTools != null && captureTools.getVisibility()==View.VISIBLE;
    }

    private void hideCaptureTools() {
        captureTools.setVisibility(View.GONE);
        renderBar(); // Keep stop and elapsed time on the rail even when the strip is closed.
    }

    void gameControlsChanged() {
        if (captureTools!=null) captureTools.playing(actions.playing());
    }

    void quickCapture() {
        actions.prepareCapture();
        if (!capture.available()) { show(Page.CAPTURE); return; }
        if (captureTools==null) {
            captureTools=new CaptureToolbar(functionKeys,bar,capture,
                    this::showCapture,this::hideCaptureTools);
            captureTools.style(labels,dark);
        } else captureTools.update(labels);
        gameControlsChanged();
        captureTools.setVisibility(View.VISIBLE);
        renderBar();
    }

    void captureChanged() {
        if (host.isFinishing() || host.isDestroyed()) return;
        if (toolsVisible()) {
            if (capture.available()) captureTools.update(labels);
            else hideCaptureTools();
        } else if ((timer != null) != capture.recording()) renderBar();
        if (showing() && page == Page.CAPTURE) renderSheet();
    }

    private void addTimer() {
        timer = new android.widget.Chronometer(host);
        timer.setBase(capture.startedAt());
        timer.setTextSize(11);
        timer.setTextColor(danger());
        timer.setGravity(Gravity.CENTER);
        timer.setCompoundDrawables(null,icon(R.drawable.xu_record_stop,danger(),14),null,null);
        String stop = text(R.string.xu_record_stop) + " · " +
                text(capture.withSound()?R.string.capture_sound:R.string.capture_mute);
        timer.setContentDescription(stop);
        timer.setTooltipText(stop);
        timer.setTag(7);
        timer.setTag(R.drawable.xu_pad_more,R.drawable.xu_record_stop);
        timer.setOnClickListener(v -> capture.stop());
        bar.addView(timer,rail ? new LinearLayout.LayoutParams(MATCH,dp(ClassicTheme.RAIL_BUTTON_DP)) :
                new LinearLayout.LayoutParams(0,dp(48),1));
        timer.start();
    }

    private void gamePage(LinearLayout body) {
        if (actions.playing()) row(body,text(R.string.xu_games_touchpad),R.drawable.xu_trackpad,
                null,RowKind.ACTION,() -> run(actions::touchpad));
        if (!actions.canPlay()) {
            note(body,text(R.string.xu_games_unavailable));
            return;
        }
        if (nativeApp) row(body,text(R.string.xu_games_gamepad),R.drawable.xu_gamepad,
                null,RowKind.ACTION,() -> run(() -> actions.gameControls(false)));
        else note(body,text(R.string.xu_games_fullscreen));
        row(body,text(R.string.xu_games_custom),R.drawable.xu_fn_keys,
                null,RowKind.ACTION,() -> run(() -> actions.gameControls(true)));
        note(body,text(phoneDesktop ? R.string.xu_games_inner : R.string.xu_games_outer));
    }

    private void capturePage(LinearLayout body) {
        String source = actions.displaySummary();
        if (!source.isEmpty()) note(body,source);
        if (capture.available()) {
            if (!capture.recording() && !capture.busy()) {
                if (capture.canRecordSound()) {
                    note(body,text(R.string.capture_mix_scope));
                    row(body,text(R.string.capture_with_sound),R.drawable.xd_ic_sound,null,RowKind.ACTION,
                            () -> run(() -> capture.start(true)));
                } else if (capture.wirelessOutput()) note(body,text(R.string.capture_no_sound));
                row(body,text(R.string.xu_record_start),R.drawable.xu_record,null,RowKind.ACTION,
                        () -> run(() -> capture.start(false)));
            }
            row(body,text(R.string.xu_screenshot),R.drawable.xu_camera,null,RowKind.ACTION,
                    () -> run(capture::screenshot));
            row(body,text(toolsVisible()?R.string.xu_capture_hide:R.string.xu_capture_tools),
                    R.drawable.xu_record,null,RowKind.ACTION,
                    () -> run(toolsVisible()?this::hideCaptureTools:this::quickCapture));
            note(body,text(R.string.xu_record_scope));
        } else if (actions.canSwitchRenderer()) {
            note(body,text(R.string.xu_capture_layers));
            row(body,text(R.string.xu_capture_switch),R.drawable.xd_ic_display,null,RowKind.ACTION,() -> {
                if (!actions.canSwitchRenderer() || !actions.restoreDisplay()) {
                    android.widget.Toast.makeText(host,text(R.string.xu_desktop_recovery_failed),
                            android.widget.Toast.LENGTH_LONG).show();
                    return;
                }
                // A request alone never authorizes capture. The WM must have repainted this same surface.
                body.postDelayed(() -> {
                    if (showing() && page == Page.CAPTURE) {
                        actions.prepareCapture();
                        if (!capture.available()) renderSheet();
                    }
                },1000);
            });
        } else note(body,text(R.string.capture_unavailable));
        if (capture.recording())
            row(body,text(R.string.xu_record_stop),R.drawable.xu_record_stop,
                    text(capture.withSound()?R.string.capture_sound:R.string.capture_mute),RowKind.DESTRUCTIVE,
                    () -> run(capture::stop));
        else if (capture.busy()) note(body,text(R.string.xu_record_saving));
        android.net.Uri saved = capture.lastSaved();
        if (saved != null) {
            row(body,text(R.string.xu_record_view),0,null,RowKind.ACTION,() -> openSaved(saved,false));
            row(body,text(R.string.xu_record_share),0,null,RowKind.ACTION,() -> openSaved(saved,true));
        }
    }

    private void openSaved(android.net.Uri uri,boolean share) {
        try {
            android.content.Intent intent;
            if (share) {
                intent = new android.content.Intent(android.content.Intent.ACTION_SEND)
                        .setType(host.getContentResolver().getType(uri))
                        .putExtra(android.content.Intent.EXTRA_STREAM,uri);
            } else intent = new android.content.Intent(android.content.Intent.ACTION_VIEW,uri);
            intent.addFlags(android.content.Intent.FLAG_GRANT_READ_URI_PERMISSION);
            host.startActivity(share ? android.content.Intent.createChooser(intent,null) : intent);
        } catch (android.content.ActivityNotFoundException | SecurityException e) {
            android.widget.Toast.makeText(host,text(R.string.xu_record_open_failed),android.widget.Toast.LENGTH_SHORT).show();
        }
    }

    private void barAction(int title, int image, boolean active, Runnable click) {
        int color = title == R.string.xu_quit_app ? ClassicTheme.quit(dark) : ink();
        if (active) color = ClassicTheme.active(dark);
        ImageButton button = new ImageButton(host);
        button.setImageDrawable(icon(image, color, 22));
        button.setSelected(active);
        // Lowest priority moves into More first. Keep the escape routes on the rail.
        int priority=title==R.string.xu_pad_more ? 7 : title==R.string.ai_title ? 6 : title==R.string.xu_pad_exit_game ? 6 :
                title==R.string.xu_exit_fullscreen ? 5 : title==R.string.xu_direct_game_input ? 4 :
                title==R.string.xu_pad_keyboard ? 3 : title==R.string.xu_phone_landscape_trackpad ? 2 :
                title==R.string.xu_fn_keys ? 1 : 0;
        button.setTag(priority);
        button.setTag(R.drawable.xu_pad_more, image);
        button.setContentDescription(text(title));
        button.setTooltipText(text(title));
        button.setBackground(ripple(Color.TRANSPARENT, ClassicTheme.BUTTON_RADIUS_DP));
        button.setOnClickListener(v -> click.run());
        bar.addView(button, rail ? new LinearLayout.LayoutParams(MATCH, dp(ClassicTheme.RAIL_BUTTON_DP)) :
                new LinearLayout.LayoutParams(0, dp(48), 1));
    }

    private void show(Page requested) {
        if (host.isFinishing() || host.isDestroyed()) return;
        if (requested == Page.APPS && page != Page.APPS) platform.refreshApps();
        boolean typed = typing();
        page = requested;
        if (actions.wireless() != null) actions.wireless().search(page == Page.WIRELESS);
        if (showing()) {
            renderSheet();
            if (typed != typing()) actions.typingChanged();
            return;
        }
        Dialog dialog = new Dialog(host, dark ? android.R.style.Theme_Material_Dialog_NoActionBar :
                android.R.style.Theme_Material_Light_Dialog_NoActionBar) {
            @Override public boolean dispatchTouchEvent(android.view.MotionEvent e) {
                int action = e.getActionMasked();
                if (action == android.view.MotionEvent.ACTION_DOWN) touched = true;
                try { return super.dispatchTouchEvent(e); }
                finally {
                    if (action == android.view.MotionEvent.ACTION_UP || action == android.view.MotionEvent.ACTION_CANCEL) {
                        touched = false;
                        root.post(() -> { if (late && showing()) renderSheet(); }); // after the click, which is posted too
                    }
                }
            }
        };
        touched = false;
        sheet = dialog;
        dialog.setCanceledOnTouchOutside(true);
        dialog.setOnDismissListener(which -> {
            if (nameForm != null) nameForm.dismiss();
            if (sheet == dialog) {
                sheet = null; page = null; end = null; quit = null; scrolled = null;
                if (allowedApps != null) { allowedApps = null; actions.typingChanged(); }
                if (actions.wireless() != null) actions.wireless().search(false);
                actions.menuDismissed();
            }
        });
        Window window = dialog.getWindow();
        window.setGravity(Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        window.setWindowAnimations(0);
        window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        window.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND | WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM);
        WindowManager.LayoutParams attrs = window.getAttributes();
        attrs.dimAmount = .4f;
        window.setAttributes(attrs);
        window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE | WindowManager.LayoutParams.SOFT_INPUT_STATE_HIDDEN);
        dialog.setOnKeyListener((d, key, event) -> {
            if (key != android.view.KeyEvent.KEYCODE_BACK || parentPage() == null) return false;
            if (event.getAction() == android.view.KeyEvent.ACTION_UP) show(parentPage());
            return true;
        });
        renderSheet();
        dialog.show();
        sizeWindow();
    }

    private boolean platformChild() {
        return page == Page.APPS || page == Page.GUIDE;
    }

    /** Where Back leads, null where it closes the sheet. */
    private Page parentPage() {
        if (platformChild()) return Page.PLATFORM;
        return page == Page.TIMEOUT || page == Page.RECOVERY ? Page.SCREEN : page == Page.MORE || page == Page.END ? null : Page.MORE;
    }

    private void sizeWindow() {
        int available = host.getWindowManager().getCurrentWindowMetrics().getBounds().width();
        android.view.WindowMetrics metrics=host.getWindowManager().getCurrentWindowMetrics();
        android.graphics.Insets bars=metrics.getWindowInsets().getInsetsIgnoringVisibility(
                android.view.WindowInsets.Type.systemBars() | android.view.WindowInsets.Type.displayCutout());
        int usableHeight=metrics.getBounds().height()-bars.top-bars.bottom;
        boolean tall = page == Page.KEYS || allowedApps != null;
        // Only the search takes the phone's keyboard, elsewhere it stays with the desktop
        sheet.getWindow().setFlags(allowedApps != null ? 0 : WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM,
                WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM);
        sheet.getWindow().setLayout(Math.min(dp(500), available),tall?Math.min(dp(660),usableHeight):WRAP);
    }

    private void renderSheet() {
        // Drawn anew under a finger, what it is about to tap would be gone
        if (touched && page == scrolledPage && showing()) { late = true; return; }
        late = false;
        AllowedApps turned = allowedApps;
        allowedApps = null;
        ScrollView scroller = new ScrollView(host);
        scroller.setFillViewport(false);
        scroller.setBackground(shape(surface(), ClassicTheme.SHEET_RADIUS_DP));
        scroller.setClipToOutline(true);
        // The same page again, because something on it changed: it stays where the user has scrolled it
        int at = scrolled != null && scrolledPage == page ? scrolled.getScrollY() : 0;
        if (at > 0) scroller.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
            @Override public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or, int ob) {
                v.removeOnLayoutChangeListener(this);
                v.scrollTo(0, at);
            }
        });
        scrolled = scroller;
        scrolledPage = page;
        shownPlatform = platformState();
        LinearLayout body = new LinearLayout(host);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(dp(16),dp(6),dp(16),dp(14));
        scroller.addView(body);
        LinearLayout header = new LinearLayout(host);
        header.setGravity(Gravity.CENTER_VERTICAL);
        body.addView(header, MATCH, WRAP);
        int title = page == Page.CAPTURE ? R.string.xd_pad_capture : page == Page.CONTROLS ? R.string.xu_games_title :
                page == Page.PLATFORM ? R.string.ai_title :
                page == Page.APPS ? R.string.ai_apps : page == Page.GUIDE ? R.string.ai_guide :
                page == Page.QUIT ? R.string.xu_quit_app : page == Page.RECOVERY ? R.string.xu_desktop_recovery : page == Page.UPDATE ? R.string.xu_update : page == Page.END ? R.string.xu_end_the_desktop_session :
                page == Page.HELP ? R.string.xu_toolbar_help : page == Page.AUDIO ? R.string.xu_audio_output : page == Page.WIRELESS ? R.string.xu_wireless_display : page == Page.SCREEN ? R.string.xu_screen : page == Page.KEYS ? R.string.xu_customize_keys : page == Page.TIMEOUT ? R.string.xu_pad_dim : R.string.xu_pad_more;
        TextView heading = label(text(title), ClassicTheme.TITLE_SP, ink(), true);
        heading.setAccessibilityHeading(true);
        header.addView(heading, new LinearLayout.LayoutParams(0, WRAP, 1));
        boolean back = parentPage() != null;
        ImageButton close = new ImageButton(host);
        close.setPadding(dp(12),dp(12),dp(12),dp(12));
        close.setImageDrawable(icon(R.drawable.xd_ic_close, ink(), 20));
        close.setContentDescription(text(R.string.xd_close));
        close.setBackground(ripple(surface(),ClassicTheme.BUTTON_RADIUS_DP));
        close.setOnClickListener(v -> sheet.dismiss());
        if (back) {
            ImageButton previous = new ImageButton(host);
            previous.setImageDrawable(icon(R.drawable.xd_ic_back, ink(), 20));
            previous.setContentDescription(text(R.string.xd_back));
            previous.setBackground(ripple(surface(), ClassicTheme.BUTTON_RADIUS_DP));
            previous.setOnClickListener(v -> show(parentPage()));
            header.addView(previous, 0, new LinearLayout.LayoutParams(dp(48),dp(48)));
        }
        header.addView(close, dp(48), dp(48));
        if (page == Page.KEYS) {
            scroller.removeView(body);
            body.setBackground(shape(surface(),ClassicTheme.SHEET_RADIUS_DP));
            body.addView(label(text(R.string.xu_key_gesture),14,muted(),false));
            addProfileTabs(body);
            keyEditor=new PhoneKeyEditor(host,functionKeys,body,text(R.string.xu_visible_keys),text(R.string.xu_candidate_keys),ink(),card());
            sheet.setContentView(body);
            if(sheet.isShowing())sizeWindow();
            return;
        }
        if (page == Page.APPS && android.os.Build.VERSION.SDK_INT >= 34) {
            scroller.removeView(body);
            body.setBackground(shape(surface(), ClassicTheme.SHEET_RADIUS_DP));
            allowedApps = new AllowedApps(body);
            if (turned != null) allowedApps.search.setText(turned.search.getText());
            sheet.setContentView(body);
            sizeWindow();
            return;
        }
        if (page == Page.PLATFORM || platformChild()) {
            platformPage(body);
        } else if (page == Page.CAPTURE) {
            capturePage(body);
        } else if (page == Page.CONTROLS) {
            gamePage(body);
        } else if (page == Page.QUIT) {
            note(body,text(R.string.xu_confirm_quit));
            row(body,text(R.string.xu_quit_app),R.drawable.xu_bar_quit,null,RowKind.DESTRUCTIVE,() -> {
                Runnable confirmed=quit;
                quit=null;
                if(confirmed!=null)run(confirmed);
            });
            row(body,text(R.string.xu_cancel),0,null,RowKind.ACTION,() -> show(Page.MORE));
        } else if (page == Page.HELP) {
            note(body,text(R.string.xd_pad_hint_move)+"\n"+text(R.string.xd_pad_hint_two)+"\n"+text(R.string.xd_pad_hint_drag));
            note(body,text(R.string.xu_fn_reset));
            helpRow(body, R.string.xu_pad_keyboard, R.drawable.xd_ic_keyboard, R.string.xu_help_keyboard);
            helpRow(body, R.string.xu_fn_keys, R.drawable.xu_fn_keys, R.string.xu_help_keys);
            helpRow(body, R.string.xu_exit_fullscreen, R.drawable.xu_bar_window, R.string.xu_help_fullscreen);
            helpRow(body, R.string.xu_direct_game_input, R.drawable.xu_bar_game, R.string.xu_help_input);
            helpRow(body, R.string.xu_quit_app, R.drawable.xu_bar_quit, R.string.xu_help_quit);
            helpRow(body, R.string.xu_phone_landscape_trackpad, R.drawable.xu_trackpad, R.string.xu_help_trackpad);
            helpRow(body, R.string.xu_switch_landscape, R.drawable.xu_rotate_to_portrait, R.string.xu_help_landscape);
            helpRow(body, R.string.xu_switch_portrait, R.drawable.xu_rotate_to_landscape, R.string.xu_help_portrait);
            helpRow(body, R.string.xu_pad_more, R.drawable.xu_pad_more, R.string.xu_help_more);
        } else if (page == Page.AUDIO) {
            AudioRoute route = AudioRoute.get(host);
            row(body,text(R.string.xd_audio_short_system),!route.failed() && route.selectedKey().isEmpty() ? R.drawable.xu_pad_check : 0,
                    null,RowKind.ACTION,() -> route.select(AudioRoute.KEY_SYSTEM));
            AudioRoute.Output selected = route.failed() ? null : route.selectedOutput();
            for (AudioRoute.Output output : route.outputs())
                row(body,output.deviceName,selected != null && output.key.equals(selected.key) ? R.drawable.xu_pad_check : 0,
                        null,RowKind.ACTION,() -> route.select(output.key));
            if (route.failed()) note(body,text(R.string.xd_audio_not_honoured));
            else if (route.isMissing()) note(body,text(R.string.xd_output_missing));
        } else if (page == Page.WIRELESS) {
            XdesxCast cast = actions.wireless();
            if (cast.active()) {
                note(body,wirelessStatus());
                if (cast.web()) {
                    switchRow(body,R.string.xu_web_control,R.drawable.xd_ic_keyboard,cast.control(),cast::setControl);
                    note(body,text(R.string.xu_web_control_note));
                } else if (cast.offersReceiverTouch()) {
                    switchRow(body,R.string.xu_receiver_touch,R.drawable.xd_ic_keyboard,cast.receiverTouch(),cast::setReceiverTouch);
                    note(body,text(R.string.xu_receiver_touch_note));
                }
                row(body,text(R.string.xu_wireless_disconnect),R.drawable.xd_ic_close,null,RowKind.DESTRUCTIVE,cast::disconnect);
            }
            section(body,R.string.xu_web_display);
            switchRow(body,R.string.xu_web_allow,R.drawable.xd_ic_display,cast.web(),on -> { cast.setWeb(on); renderSheet(); });
            note(body,text(R.string.xu_web_note));
            if (cast.web()) addWebAddresses(body);
            section(body,R.string.xd_wireless_nearby);
            if (cast.found().isEmpty()) note(body,text(cast.searched() ? R.string.xd_wireless_none : R.string.xd_wireless_searching));
            for (WirelessFinder.Receiver r : cast.found())
                row(body,r.name,R.drawable.xd_ic_display,r.host,RowKind.ACTION,() -> run(() -> cast.connect(r.host,r.port,r.name)));
            row(body,text(R.string.xd_wireless_address),0,text(R.string.xd_wireless_address_note),RowKind.ACTION,() -> run(cast::address));
        } else if (page == Page.SCREEN) {
            String screen=actions.displaySummary();
            if(!screen.isEmpty())note(body,text(R.string.xu_render_screen)+"\n"+screen);
            row(body,text(R.string.xu_pad_dim),R.drawable.xd_ic_moon,interval(minutes),RowKind.PAGE,() -> show(Page.TIMEOUT));
            switchRow(body,R.string.xu_leave_fullscreen_on_screen_change,R.drawable.xd_ic_fullscreen,
                    actions.leaveFullscreenOnChange(),actions::setLeaveFullscreenOnChange);
            android.content.SharedPreferences phone = host.getSharedPreferences("xdesx-phone",Context.MODE_PRIVATE);
            switchRow(body,R.string.xu_skip_startup,0,phone.getBoolean(XdesxRuntime.SKIP_STARTUP,false),
                    on -> phone.edit().putBoolean(XdesxRuntime.SKIP_STARTUP,on).apply());
            section(body,R.string.xu_desktop_graphics);
            android.content.SharedPreferences graphics=host.getSharedPreferences(
                    DesktopExperiment.GRAPHICS,android.content.Context.MODE_PRIVATE);
            graphicsSwitch(body,graphics,DesktopExperiment.FAST,R.string.xu_desktop_fast);
            if (graphics.getBoolean(DesktopExperiment.FAST,true)) {
                graphicsSwitch(body,graphics,DesktopExperiment.RESPONSE,R.string.xu_desktop_response);
                graphicsSwitch(body,graphics,DesktopExperiment.COPY,R.string.xu_desktop_copy);
                if (graphics.getBoolean(DesktopExperiment.COPY,true)) {
                    graphicsSwitch(body,graphics,DesktopExperiment.CACHE,R.string.xu_desktop_cache);
                    graphicsSwitch(body,graphics,DesktopExperiment.IDLE,R.string.xu_desktop_idle);
                    if (graphics.getBoolean(DesktopExperiment.IDLE,true))
                        graphicsSwitch(body,graphics,DesktopExperiment.SPARSE,R.string.xu_desktop_sparse);
                }
            }
            note(body,text(R.string.xu_desktop_graphics_note));
            section(body,R.string.xu_mac_experiments);
            macSwitch(body,graphics,MacPerformance.LOW_DELAY,R.string.xu_mac_delay);
            macSwitch(body,graphics,MacPerformance.DIRECT,R.string.xu_mac_direct);
            macSwitch(body,graphics,MacPerformance.WINDOW,R.string.xu_mac_window_rate);
            macSwitch(body,graphics,MacPerformance.SOURCE,R.string.xu_mac_source_rate);
            note(body,text(R.string.xu_mac_experiments_note));
            if (screen.isEmpty()) note(body,text(R.string.xu_screen_trouble_none));
            else {
                section(body,R.string.xu_screen_trouble);
                row(body,text(R.string.xu_bring_back),R.drawable.xd_ic_display,null,RowKind.ACTION,() -> run(actions::bringBack));
                if (actions.hasWindowLayers()) row(body,text(R.string.xu_desktop_recovery),
                        R.drawable.xd_ic_display,null,RowKind.PAGE,() -> show(Page.RECOVERY));
                row(body,text(R.string.xu_restore_native_display),R.drawable.xd_ic_display,text(R.string.xu_restore_native_value),
                        RowKind.ACTION,() -> run(actions::recover));
            }
        } else if (page == Page.TIMEOUT) {
            for (int n : MINUTES) {
                row(body, interval(n), n == minutes ? R.drawable.xu_pad_check : 0, null, RowKind.ACTION, () -> {
                    actions.idleMinutes(n);
                    minutes = n;
                    show(Page.SCREEN);
                });
            }
        } else if (page == Page.RECOVERY) {
            note(body,text(R.string.xu_desktop_recovery_detail));
            row(body,text(R.string.xu_desktop_restore),R.drawable.xd_ic_display,null,RowKind.ACTION,() -> {
                boolean restored = actions.restoreDisplay();
                android.widget.Toast.makeText(host,text(restored ? R.string.xu_desktop_recovery_done :
                        R.string.xu_desktop_recovery_failed),android.widget.Toast.LENGTH_LONG).show();
                if (restored) sheet.dismiss();
            });
            row(body,text(R.string.xu_cancel),0,null,RowKind.ACTION,() -> show(Page.SCREEN));
        } else if (page == Page.UPDATE) {
            updatePage(body);
        } else if (page == Page.END) {
            note(body,text(R.string.xu_all_desktop_windows_will_close_save_your_work_before_conti));
            row(body,text(R.string.xu_end_session),R.drawable.xu_pad_power,null,RowKind.DESTRUCTIVE,() -> {
                Runnable confirmed = end;
                sheet.dismiss();
                if (confirmed != null) confirmed.run();
            });
            row(body,text(R.string.xu_cancel),0,null,RowKind.ACTION,() -> sheet.dismiss());
        } else {
            LinearLayout devices = moreGroup(body, R.string.xu_devices_input);
            if (nativeApp) row(devices,text(R.string.xu_quit_app),R.drawable.xu_bar_quit,
                    null,RowKind.DESTRUCTIVE,() -> {
                        quit=actions.quitTarget();
                        if(quit!=null)show(Page.QUIT);
                    });
            for(int i=0;i<bar.getChildCount();i++){
                View key=bar.getChildAt(i);
                if(key.getVisibility()==View.INVISIBLE && key.getContentDescription()!=null
                        && !text(R.string.ai_title).contentEquals(key.getContentDescription())
                        && !text(R.string.xu_capture_tools).contentEquals(key.getContentDescription()))
                    row(devices,key.getContentDescription().toString(),(Integer)key.getTag(R.drawable.xu_pad_more),null,RowKind.ACTION,() -> run(key::performClick));
            }
            boolean usingPhone = actions.usingPhoneDesktop();
            if (usingPhone || actions.canStartPhoneDesktop()) {
                row(devices,text(usingPhone ? R.string.xu_leave_phone_desktop : R.string.xu_phone_desktop),
                        R.drawable.xd_ic_phone,null,RowKind.ACTION,() -> run(actions::startPhoneDesktop));
            }
            boolean cable = actions.onCable();
            View wireless = row(devices,text(R.string.xu_wireless_display),R.drawable.xd_ic_cast,
                    cable ? text(R.string.xu_wireless_cable) : wirelessStatus(),
                    cable ? RowKind.ACTION : RowKind.PAGE,() -> {
                if (!actions.wirelessReady()) { sheet.dismiss(); return; }
                Dialog origin = sheet;
                actions.openWireless(() -> {
                    if (sheet == origin && showing() && !actions.onCable()) show(Page.WIRELESS);
                });
            });
            wireless.setEnabled(!cable);
            if (cable) wireless.setAlpha(.5f);
            row(devices,text(R.string.xu_games_title),R.drawable.xu_gamepad,null,RowKind.PAGE,() -> show(Page.CONTROLS));
            row(devices,text(R.string.xd_pad_capture),R.drawable.xu_record,
                    capture.recording() ? text(R.string.xu_record_active) : null,RowKind.PAGE,this::showCapture);
            row(devices,text(R.string.xu_screen),R.drawable.xd_ic_display,null,RowKind.PAGE,() -> show(Page.SCREEN));
            row(devices,text(R.string.xu_customize_keys),R.drawable.xu_fn_keys,profileName(functionKeys.profiles.current()),RowKind.PAGE,() -> show(Page.KEYS));
            AudioRoute route = AudioRoute.get(host);
            row(devices,text(R.string.xu_audio_output),R.drawable.xd_ic_sound,route.shortLabel(),
                    route.isCar() ? RowKind.ACTION : RowKind.PAGE,() -> {
                if (route.isCar()) android.widget.Toast.makeText(host,text(R.string.xd_output_car),
                        android.widget.Toast.LENGTH_LONG).show();
                else show(Page.AUDIO);
            });
            LinearLayout system = moreGroup(body, R.string.xu_system_help);
            row(system,text(R.string.xu_connection_permissions),R.drawable.xd_ic_shield,
                    AppSession.get(host).injectorReady() ? text(R.string.xu_authorized) : null,
                    AppSession.get(host).injectorReady() ? RowKind.ACTION : RowKind.PAGE,() -> run(actions::permissions));
            row(system, text(R.string.ai_title), R.drawable.xd_ic_platform, platformStatus(),
                    RowKind.PAGE, this::showPlatform);
            row(system,text(R.string.xu_update_check),R.drawable.xu_update,updateStatus(),RowKind.PAGE,() -> show(Page.UPDATE));
            row(system,text(R.string.xu_toolbar_help),R.drawable.xu_toolbar_help,null,RowKind.PAGE,() -> show(Page.HELP));
            row(system,text(R.string.xu_end_session),R.drawable.xu_pad_power,null,RowKind.DESTRUCTIVE,() -> run(actions::endSession));
        }
        sheet.setContentView(scroller);
        if (sheet.isShowing()) sizeWindow();
    }

    private String platformStatus() {
        OpenPlatform.Entry session = platform.current();
        return session != null ? labels.getString(R.string.ai_running, session.label) :
                text(!platform.enabled() ? R.string.ai_off :
                        platform.ready() ? R.string.ai_ready : platformMissing() != 0 ? R.string.ai_setup : R.string.ai_connecting);
    }

    /** What the user has to do before the platform can connect, 0 when it only takes a moment. */
    private int platformMissing() {
        return !BuiltinLinux.get(host).installed() ? R.string.xu_install_ubuntu_in_settings_first :
                !ShellActivation.get(host).isRunning() ? R.string.ai_no_service : 0;
    }

    private String platformState() { return platformStatus() + platformMissing() + "/" + platform.selectedCount(); }

    private void refreshPlatform() {
        if (shownSession != platform.current()) {
            shownSession = platform.current();
            renderBar();
        }
        if (!showing()) return;
        if (allowedApps != null) allowedApps.later();
        // It also reports every try to connect
        else if ((page == Page.PLATFORM || page == Page.MORE) && !platformState().equals(shownPlatform)) renderSheet();
    }

    private void platformPage(LinearLayout body) {
        if (android.os.Build.VERSION.SDK_INT < 34) { note(body, text(R.string.ai_unsupported)); return; }
        if (page == Page.GUIDE) {
            section(body, R.string.ai_cli);
            note(body, text(R.string.ai_cli_note));
            section(body, R.string.ai_skill);
            note(body, text(R.string.ai_skill_note));
            copyRow(body, text(R.string.ai_skill_ask));
            note(body, text(R.string.ai_skill_run));
            copyRow(body, "npx skills add n2ray/xdesx -g");
            note(body, text(R.string.ai_skill_offline));
            copyRow(body, "/usr/local/share/xdesx/SKILL.md");
            section(body, R.string.ai_remote);
            note(body, text(R.string.ai_ssh));
            section(body, R.string.ai_limits);
            note(body, text(R.string.ai_scope));
            return;
        }
        OpenPlatform.Entry session = platform.current();
        note(body, platformStatus());
        if (session != null)
            row(body, text(R.string.ai_stop), R.drawable.xu_pad_power, null, RowKind.DESTRUCTIVE, platform::stop);
        note(body, text(R.string.ai_intro));
        switchRow(body, R.string.ai_enable, R.drawable.xd_ic_platform, platform.enabled(), platform::enable);
        if (platform.enabled() && !platform.ready()) {
            int missing = platformMissing();
            note(body, text(missing != 0 ? missing : R.string.ai_offline));
            if (missing == R.string.ai_no_service && !AppSession.get(host).injectorReady())
                row(body, text(R.string.xu_connection_permissions), R.drawable.xd_ic_shield, null, RowKind.PAGE, () -> run(actions::permissions));
        }
        row(body, text(R.string.ai_apps), R.drawable.xd_ic_shield,
                labels.getString(R.string.ai_allowed_count, platform.selectedCount()), RowKind.PAGE, () -> show(Page.APPS));
        row(body, text(R.string.ai_guide), R.drawable.xu_toolbar_help, null,
                RowKind.PAGE, () -> show(Page.GUIDE));
    }

    /** The allowlist: the launcher's apps with their icons, filtered by name while the user types. */
    private final class AllowedApps extends android.widget.BaseAdapter {
        private final android.widget.EditText search = new android.widget.EditText(host);
        private final TextView empty = label("", 14, muted(), false), count = label("", 13, muted(), true);
        private final LinearLayout intro = new LinearLayout(host);
        private final TextView clear = label(text(R.string.ai_revoke_all), 13, danger(), true);
        private final android.widget.ListView list = new android.widget.ListView(host);
        private final Runnable refresh = this::refresh;
        private java.util.List<OpenPlatform.Entry> shown = new java.util.ArrayList<>();
        private int on; // so many of those shown are allowed, they come first

        AllowedApps(LinearLayout body) {
            LinearLayout bar = new LinearLayout(host);
            bar.setGravity(Gravity.CENTER_VERTICAL);
            bar.setPaddingRelative(dp(14), 0, 0, 0);
            bar.setBackground(shape(card(), ClassicTheme.RADIUS_DP));
            android.widget.ImageView glass = new android.widget.ImageView(host);
            glass.setImageDrawable(icon(R.drawable.xd_ic_search, muted(), 20));
            bar.addView(glass, dp(20), dp(20));
            search.setSingleLine(true);
            search.setInputType(android.text.InputType.TYPE_CLASS_TEXT);
            search.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_DONE | android.view.inputmethod.EditorInfo.IME_FLAG_NO_FULLSCREEN);
            search.setHint(text(R.string.ai_search));
            search.setTextColor(ink());
            search.setHintTextColor(muted());
            search.setTextSize(ClassicTheme.BODY_SP);
            search.setBackground(null);
            search.setPaddingRelative(dp(12), 0, dp(8), 0);
            bar.addView(search, new LinearLayout.LayoutParams(0, MATCH, 1));
            ImageButton reset = new ImageButton(host);
            reset.setImageDrawable(icon(R.drawable.xd_ic_close, muted(), 18));
            reset.setContentDescription(text(R.string.ai_reset));
            reset.setBackground(ripple(Color.TRANSPARENT, ClassicTheme.BUTTON_RADIUS_DP));
            reset.setVisibility(View.INVISIBLE);
            reset.setOnClickListener(v -> search.setText(""));
            bar.addView(reset, dp(48), dp(48));
            body.addView(bar, MATCH, dp(48));

            intro.setOrientation(LinearLayout.VERTICAL);
            TextView note = label(text(R.string.ai_allow_note), 13, muted(), false);
            note.setPaddingRelative(dp(4), dp(10), dp(4), 0);
            intro.addView(note);
            LinearLayout line = new LinearLayout(host);
            line.setGravity(Gravity.CENTER_VERTICAL);
            line.setPaddingRelative(dp(4), 0, 0, 0);
            line.addView(count, new LinearLayout.LayoutParams(0, WRAP, 1));
            clear.setGravity(Gravity.CENTER);
            clear.setPadding(dp(12), 0, dp(12), 0);
            clear.setFocusable(true);
            clear.setBackground(ripple(Color.TRANSPARENT, ClassicTheme.BUTTON_RADIUS_DP));
            clear.setOnClickListener(v -> new SettingsUi(host).confirm(text(R.string.ai_revoke_all),
                    text(R.string.ai_revoke_note), text(R.string.ai_revoke_all), platform::clear));
            line.addView(clear, WRAP, dp(44));
            intro.addView(line);
            // A list keeps the space of a header that is gone, unless something around it shrinks
            android.widget.FrameLayout header = new android.widget.FrameLayout(host);
            header.addView(intro);

            list.addHeaderView(header, null, false);
            list.setDivider(new android.graphics.drawable.InsetDrawable(new ColorDrawable(Style.LINE), dp(56), 0, 0, 0));
            list.setDividerHeight(1);
            list.setHeaderDividersEnabled(false);
            list.setSelector(new ColorDrawable(Color.TRANSPARENT));
            list.setItemsCanFocus(true);
            list.setAdapter(this);
            empty.setGravity(Gravity.CENTER);
            empty.setPadding(dp(14), dp(28), dp(14), dp(28));
            body.addView(empty, MATCH, WRAP);
            body.addView(list, new LinearLayout.LayoutParams(MATCH, 0, 1));
            search.addTextChangedListener(new android.text.TextWatcher() {
                @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) { }
                @Override public void onTextChanged(CharSequence s, int a, int b, int c) { }
                @Override public void afterTextChanged(android.text.Editable s) {
                    reset.setVisibility(s.length() == 0 ? View.INVISIBLE : View.VISIBLE);
                    refresh();
                    list.setSelection(0);
                }
            });
            refresh();
        }

        /** Once the switch has moved: its row goes to the other part of the list. */
        void later() {
            list.removeCallbacks(refresh);
            list.postDelayed(refresh, 300);
        }

        void refresh() {
            String query = search.getText().toString().trim().toLowerCase(java.util.Locale.ROOT);
            java.util.List<OpenPlatform.Entry> next = platform.apps();
            next.removeIf(entry -> !entry.label.toLowerCase(java.util.Locale.ROOT).contains(query)
                    && !entry.id.toLowerCase(java.util.Locale.ROOT).contains(query));
            int allowed = (int) next.stream().filter(platform::allowed).count();
            if (!next.isEmpty() && next.equals(shown) && allowed == on) return;
            // The first row in view that stays in its part keeps its place, whatever moves above it
            String kept = null;
            int top = 0;
            if (list.getFirstVisiblePosition() > 0) for (int i = 0; i < list.getChildCount() && kept == null; i++) {
                int position = list.getFirstVisiblePosition() + i - 1;
                if (position >= shown.size() || platform.allowed(getItem(position)) != position < on) continue;
                kept = getItem(position).id;
                top = list.getChildAt(i).getTop();
            }
            shown = next;
            on = allowed;
            int selected = platform.selectedCount();
            count.setText(labels.getString(R.string.ai_allowed_count, selected));
            ((View) clear.getParent()).setVisibility(selected == 0 ? View.GONE : View.VISIBLE);
            intro.setVisibility(query.isEmpty() ? View.VISIBLE : View.GONE);
            empty.setText(text(platform.loading() ? R.string.ai_loading : R.string.ai_no_match));
            empty.setVisibility(shown.isEmpty() ? View.VISIBLE : View.GONE);
            notifyDataSetChanged();
            for (int i = 0; kept != null && i < shown.size(); i++) if (shown.get(i).id.equals(kept)) {
                list.setSelectionFromTop(i + 1, top);
                break;
            }
        }

        @Override public int getCount() { return shown.size(); }
        @Override public OpenPlatform.Entry getItem(int position) { return shown.get(position); }
        @Override public long getItemId(int position) { return position; }

        @Override public View getView(int position, View recycled, android.view.ViewGroup parent) {
            LinearLayout item = (LinearLayout) recycled;
            if (item == null) {
                item = new LinearLayout(host);
                item.setOrientation(LinearLayout.VERTICAL);
                TextView others = label(text(R.string.ai_not_added), 13, muted(), true);
                others.setAccessibilityHeading(true);
                others.setPaddingRelative(dp(4), dp(16), dp(4), dp(6));
                item.addView(others);
                LinearLayout row = new LinearLayout(host);
                item.addView(row, MATCH, WRAP);
                row.setGravity(Gravity.CENTER_VERTICAL);
                row.setPaddingRelative(dp(4), 0, 0, 0);
                row.addView(new android.widget.ImageView(host), dp(40), dp(40));
                android.widget.Switch made = new android.widget.Switch(host);
                made.setTextColor(ink());
                made.setTextSize(16);
                made.setMaxLines(2);
                made.setEllipsize(android.text.TextUtils.TruncateAt.END);
                made.setPaddingRelative(dp(12), dp(8), dp(4), dp(8));
                made.setSwitchPadding(dp(12));
                made.setMinHeight(dp(60));
                made.setBackground(ripple(Color.TRANSPARENT, ClassicTheme.RADIUS_DP));
                made.setFilterTouchesWhenObscured(true);
                row.addView(made, new LinearLayout.LayoutParams(0, WRAP, 1));
            }
            item.getChildAt(0).setVisibility(position == on && (on > 0 || search.length() == 0) ? View.VISIBLE : View.GONE);
            LinearLayout row = (LinearLayout) item.getChildAt(1);
            OpenPlatform.Entry entry = getItem(position);
            AppCatalog.get(host).showIcon(entry.item, (android.widget.ImageView) row.getChildAt(0));
            android.widget.Switch toggle = (android.widget.Switch) row.getChildAt(1);
            toggle.setOnCheckedChangeListener(null);
            toggle.setText(entry.label);
            boolean on = platform.allowed(entry);
            if (toggle.isChecked() != on) {
                toggle.setChecked(on);
                toggle.jumpDrawablesToCurrentState();
            }
            toggle.setOnCheckedChangeListener((button, now) -> platform.allow(entry, now));
            return item;
        }
    }

    private LinearLayout moreGroup(LinearLayout body, int title) {
        section(body, title);
        LinearLayout group = new LinearLayout(host);
        group.setOrientation(LinearLayout.VERTICAL);
        GradientDrawable bg = shape(card(), ClassicTheme.RADIUS_DP);
        bg.setStroke(1, Style.LINE);
        group.setBackground(bg);
        GradientDrawable divider = shape(Style.LINE, 0);
        divider.setSize(1, 1);
        group.setDividerDrawable(divider);
        group.setShowDividers(LinearLayout.SHOW_DIVIDER_MIDDLE);
        body.addView(group, MATCH, WRAP);
        return group;
    }

    private String wirelessStatus() {
        XdesxCast cast = actions.wireless();
        if (cast == null) return text(R.string.xu_wireless_off);
        if (cast.active()) return cast.connecting() ? labels.getString(R.string.xd_ss_connecting,cast.name()) : cast.name();
        return text(cast.web() ? R.string.xu_wireless_waiting : R.string.xu_wireless_off);
    }

    private void section(LinearLayout body, int title) {
        TextView heading = label(text(title),13,muted(),true);
        heading.setAccessibilityHeading(true);
        heading.setPaddingRelative(dp(4),dp(10),dp(4),dp(5));
        body.addView(heading);
    }

    private void note(LinearLayout body, String value) {
        TextView note = label(value,14,muted(),false);
        note.setPaddingRelative(dp(14),dp(10),dp(14),dp(4));
        note.setTextIsSelectable(page == Page.GUIDE);
        body.addView(note);
    }

    private void copyRow(LinearLayout body, String value) {
        row(body, value, 0, text(R.string.ai_copy), RowKind.ACTION, () -> copy(value));
    }

    private void copy(String value) {
        host.getSystemService(android.content.ClipboardManager.class)
                .setPrimaryClip(android.content.ClipData.newPlainText("xdesx", value));
        android.widget.Toast.makeText(host, text(R.string.ai_copied), android.widget.Toast.LENGTH_SHORT).show();
    }

    private void addWebAddresses(LinearLayout body) {
        java.util.List<WebAddress> addresses=WebServer.addresses();
        if (addresses.isEmpty()) note(body,text(R.string.xu_web_no_network));
        for (WebAddress a : addresses)
            addWebAddress(body,a.kind==WebAddress.WIFI ? "Wi-Fi" : a.kind==WebAddress.HOTSPOT ? text(R.string.xu_web_hotspot) :
                    a.kind==WebAddress.USB ? "USB" : a.kind==WebAddress.ETHERNET ? "Ethernet" :
                    a.kind==WebAddress.TAILSCALE ? "Tailscale" : null,a.url());
    }
    private void addWebAddress(LinearLayout body, String kind, String url) {
        LinearLayout item=new LinearLayout(host), lines=new LinearLayout(host);
        item.setGravity(Gravity.CENTER_VERTICAL);
        item.setPadding(dp(14),dp(8),dp(14),dp(8));
        item.setBackground(ripple(card(),ClassicTheme.RADIUS_DP));
        lines.setOrientation(LinearLayout.VERTICAL);
        if (kind!=null) lines.addView(label(kind,13,muted(),false));
        lines.addView(label(url,17,ink(),false));
        item.addView(lines,new LinearLayout.LayoutParams(0,WRAP,1));
        item.addView(label(text(R.string.ai_copy),13,muted(),false));
        item.setFocusable(true);
        item.setOnClickListener(v -> copy(url));
        LinearLayout.LayoutParams params=new LinearLayout.LayoutParams(MATCH,WRAP);
        params.topMargin=dp(4);
        body.addView(item,params);
    }

    /** The key bar's profiles: the tab that is lit is the one on the key bar and the one edited below. */
    private void addProfileTabs(LinearLayout body) {
        LinearLayout line=new LinearLayout(host);
        line.setGravity(Gravity.CENTER_VERTICAL);
        android.widget.HorizontalScrollView scroll=new android.widget.HorizontalScrollView(host);
        scroll.setHorizontalScrollBarEnabled(false);
        profileTabs=new LinearLayout(host);
        scroll.addView(profileTabs);
        line.addView(scroll,new LinearLayout.LayoutParams(0,MATCH,1));
        TextView add=label("＋",20,ink(),false);
        add.setGravity(Gravity.CENTER);
        add.setContentDescription(text(R.string.xu_profile_new));
        add.setFocusable(true);
        add.setBackground(ripple(surface(),ClassicTheme.BUTTON_RADIUS_DP));
        add.setOnClickListener(this::newProfile);
        line.addView(add,dp(48),dp(48));
        ImageButton more=new ImageButton(host);
        more.setImageDrawable(icon(R.drawable.xu_pad_more,ink(),22));
        more.setContentDescription(text(R.string.xu_profile_edit));
        more.setBackground(ripple(surface(),ClassicTheme.BUTTON_RADIUS_DP));
        more.setOnClickListener(this::editProfile);
        line.addView(more,dp(48),dp(48));
        body.addView(line,MATCH,dp(48));
        renderProfileTabs();
    }

    private String profileName(int i) {
        String name=functionKeys.profiles.name(i);
        return name.isEmpty() ? text(R.string.xu_profile_default) : name;
    }

    private void renderProfileTabs() {
        KeyProfiles profiles=functionKeys.profiles;
        profileTabs.removeAllViews();
        for (int i=0;i<profiles.size();i++) {
            int index=i;
            boolean chosen=i==profiles.current();
            TextView tab=label(profileName(i),15,chosen ? Style.onSelected : ink(),chosen);
            tab.setSingleLine(true);
            tab.setGravity(Gravity.CENTER);
            tab.setMinWidth(dp(56));
            tab.setPadding(dp(14),0,dp(14),0);
            tab.setBackground(ripple(chosen ? Style.ACCENT_SOFT : card(),ClassicTheme.BUTTON_RADIUS_DP));
            tab.setSelected(chosen);
            tab.setFocusable(true);
            tab.setOnClickListener(v -> { if (index!=profiles.current()) changeProfiles(() -> profiles.select(index)); });
            LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(WRAP,dp(40));
            lp.topMargin=dp(4);
            lp.setMarginEnd(dp(6));
            profileTabs.addView(tab,lp);
            if (chosen) tab.post(() -> {
                View scroll=(View)profileTabs.getParent();
                if (tab.getLeft()<scroll.getScrollX() || tab.getRight()>scroll.getScrollX()+scroll.getWidth())
                    ((android.widget.HorizontalScrollView)scroll).smoothScrollTo(tab.getLeft()-dp(40),0);
            });
        }
    }

    private void changeProfiles(Runnable change) {
        change.run();
        functionKeys.profilesChanged();
        if (!showing() || page != Page.KEYS) return;
        renderProfileTabs();
        keyEditor.refresh();
    }

    private android.widget.PopupMenu menu(View anchor) {
        return new android.widget.PopupMenu(new android.view.ContextThemeWrapper(host,dark ?
                android.R.style.Theme_Material : android.R.style.Theme_Material_Light),anchor);
    }

    private void newProfile(View anchor) {
        KeyProfiles profiles=functionKeys.profiles;
        android.widget.PopupMenu menu=menu(anchor);
        menu.getMenu().add(0,0,0,text(R.string.xu_profile_copy));
        menu.getMenu().add(0,1,1,text(R.string.xu_profile_start));
        menu.setOnMenuItemClickListener(item -> {
            String keys=item.getItemId()==0 ? profiles.keys() : KeyProfiles.START;
            askName(R.string.xu_profile_new,null,-1,name -> profiles.add(name,keys));
            return true;
        });
        menu.show();
    }

    private void editProfile(View anchor) {
        KeyProfiles profiles=functionKeys.profiles;
        android.widget.PopupMenu menu=menu(anchor);
        menu.getMenu().add(0,0,0,text(R.string.xu_profile_rename));
        menu.getMenu().add(0,1,1,text(R.string.xu_profile_left)).setEnabled(profiles.canMove(-1));
        menu.getMenu().add(0,2,2,text(R.string.xu_profile_right)).setEnabled(profiles.canMove(1));
        menu.getMenu().add(0,3,3,text(R.string.xu_profile_delete)).setEnabled(profiles.size()>1);
        menu.setOnMenuItemClickListener(item -> {
            switch (item.getItemId()) {
                case 0: askName(R.string.xu_profile_rename,profileName(profiles.current()),profiles.current(),profiles::rename); break;
                case 1: changeProfiles(() -> profiles.move(-1)); break;
                case 2: changeProfiles(() -> profiles.move(1)); break;
                default:
                    new SettingsUi(host).confirm(labels.getString(R.string.xu_profile_delete_ask,profileName(profiles.current())),
                            null,text(R.string.xu_profile_delete),SettingsUi.LEVEL_DANGER,() -> changeProfiles(profiles::delete),null);
            }
            return true;
        });
        menu.show();
    }

    private void askName(int title, String value, int except, java.util.function.Consumer<String> take) {
        // Keys of an external keyboard go to the desktop unless it is told that this field takes them
        Runnable ended=() -> root.post(actions::typingChanged);
        nameForm=new SettingsUi(host).input(text(title),null,text(R.string.xu_profile_name),value,
                android.text.InputType.TYPE_CLASS_TEXT,text(android.R.string.ok),name -> {
            if (!functionKeys.profiles.accepts(name,except,text(R.string.xu_profile_default))) {
                android.widget.Toast.makeText(host,labels.getString(R.string.xu_profile_name_taken,KeyProfiles.NAME_MAX),
                        android.widget.Toast.LENGTH_LONG).show();
                return false;
            }
            changeProfiles(() -> take.accept(name));
            ended.run();
            return true;
        },ended);
        actions.typingChanged();
    }

    private void macSwitch(LinearLayout body,android.content.SharedPreferences prefs,String key,int label) {
        switchRow(body,label,0,prefs.getBoolean(key,false),on -> prefs.edit().putBoolean(key,on).apply());
    }

    private void graphicsSwitch(LinearLayout body,android.content.SharedPreferences prefs,
                                String key,int label) {
        switchRow(body,label,0,prefs.getBoolean(key,DesktopExperiment.graphicsDefault(key)),on -> {
            prefs.edit().putBoolean(key,on).apply();
            renderSheet();
        });
    }

    private void switchRow(LinearLayout body, int title, int image, boolean checked,
                           java.util.function.Consumer<Boolean> changed) {
        android.widget.Switch toggle=new android.widget.Switch(host);
        toggle.setText(text(title));
        if (image != 0) toggle.setCompoundDrawablesRelative(icon(image,Style.ACCENT,20),null,null,null);
        toggle.setCompoundDrawablePadding(dp(12));
        toggle.setTextColor(ink());
        toggle.setTextSize(ClassicTheme.BODY_SP);
        toggle.setSwitchPadding(dp(12));
        toggle.setPaddingRelative(dp(image != 0 ? 14 : 46),dp(8),dp(14),dp(8));
        toggle.setMinHeight(dp(56));
        toggle.setBackground(ripple(card(),ClassicTheme.RADIUS_DP));
        toggle.setChecked(checked);
        if (page == Page.PLATFORM) toggle.setFilterTouchesWhenObscured(true);
        toggle.setOnCheckedChangeListener((button,on) -> changed.accept(on));
        LinearLayout.LayoutParams params=new LinearLayout.LayoutParams(MATCH,WRAP);
        params.topMargin=dp(4);
        body.addView(toggle,params);
    }

    private void helpRow(LinearLayout body, int title, int image, int description) {
        LinearLayout row = new LinearLayout(host);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPaddingRelative(dp(12), dp(8), dp(12), dp(8));
        row.setScreenReaderFocusable(true);
        android.widget.ImageView glyph = new android.widget.ImageView(host);
        glyph.setImageDrawable(icon(image, title == R.string.xu_quit_app ? danger() : ink(), 24));
        row.addView(glyph, dp(24), dp(24));
        LinearLayout copy = new LinearLayout(host);
        copy.setOrientation(LinearLayout.VERTICAL);
        copy.setPaddingRelative(dp(14), 0, 0, 0);
        copy.addView(label(text(title), 16, ink(), true));
        copy.addView(label(text(description), 14, muted(), false));
        row.addView(copy, new LinearLayout.LayoutParams(0, WRAP, 1));
        body.addView(row, MATCH, WRAP);
    }

    private void run(Runnable action) {
        sheet.dismiss();
        action.run();
    }

    private View row(LinearLayout parent, String title, int image, String value, RowKind kind, Runnable click) {
        boolean destructive = kind == RowKind.DESTRUCTIVE;
        int color = destructive ? danger() : ink();
        LinearLayout row = new LinearLayout(host);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(14),dp(8),dp(14),dp(8));
        row.setMinimumHeight(dp(ClassicTheme.TARGET_DP));
        boolean selected = (page == Page.TIMEOUT || page == Page.AUDIO) && image == R.drawable.xu_pad_check;
        row.setBackground(ripple(page == Page.MORE ? Color.TRANSPARENT : selected ? Style.ACCENT_SOFT : card(), ClassicTheme.RADIUS_DP));
        TextView name = label(title,ClassicTheme.BODY_SP,selected ? Style.onSelected : color,selected || page == Page.MORE);
        name.setGravity(Gravity.CENTER_VERTICAL);
        if (image != 0) {
            name.setCompoundDrawablesRelative(icon(image,destructive ? danger() : Style.ACCENT,20),null,null,null);
            name.setCompoundDrawablePadding(dp(12));
        } else if (page != Page.GUIDE) name.setPaddingRelative(dp(32),0,0,0);
        row.addView(name,new LinearLayout.LayoutParams(0,WRAP,1));
        if (value != null) {
            TextView detail = label(value,13,muted(),false);
            detail.setPaddingRelative(dp(8),0,0,0);
            detail.setMaxWidth(Math.min(dp(180), host.getResources().getDisplayMetrics().widthPixels / 2));
            detail.setMaxLines(2);
            detail.setEllipsize(android.text.TextUtils.TruncateAt.END);
            row.addView(detail);
        }
        if (kind == RowKind.PAGE) {
            android.widget.ImageView arrow = new android.widget.ImageView(host);
            arrow.setImageDrawable(icon(R.drawable.xd_ic_chevron_down, muted(), 16));
            arrow.setRotation(parent.getLayoutDirection() == View.LAYOUT_DIRECTION_RTL ? 90 : -90);
            arrow.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
            LinearLayout.LayoutParams end = new LinearLayout.LayoutParams(dp(16),dp(16));
            end.setMarginStart(dp(6));
            row.addView(arrow,end);
        }
        row.setContentDescription(value == null ? title : title+", "+value);
        row.setFocusable(true);
        row.setSelected(selected);
        row.setOnClickListener(v -> click.run());
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(MATCH,WRAP);
        lp.topMargin = page == Page.MORE ? 0 : dp(4);
        parent.addView(row,lp);
        return row;
    }
}
