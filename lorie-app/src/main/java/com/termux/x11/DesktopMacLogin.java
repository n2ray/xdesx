// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.graphics.Rect;
import android.os.CancellationSignal;
import android.text.InputType;
import android.text.method.TransformationMethod;
import android.view.Gravity;
import android.view.View;
import android.view.inputmethod.EditorInfo;
import android.widget.*;
import com.termux.x11.app.R;
import com.termux.x11.screenshare.ScreenSharePasswords;
import com.termux.x11.screenshare.ScreenShareStore;
import java.util.Arrays;
import java.util.function.Consumer;

/** Lives for one open of one Mac task. Only the masked desktop pixels cross the X11 proxy. */
final class DesktopMacLogin {
    private final XdesxMacActivity owner;
    private final XdesxWindow window;
    private final ScreenShareStore.Host host;
    private final Consumer<char[]> result;
    private final CancellationSignal auth=new CancellationSignal();
    private EditText secret;
    private char[] saving;
    private boolean closed, registered;

    DesktopMacLogin(XdesxMacActivity owner,XdesxWindow window,ScreenShareStore.Host host,Consumer<char[]> result) {
        this.owner=owner;
        this.window=window;
        this.host=host;
        this.result=result;
    }

    private XdesxActivity phone() {
        XdesxActivity phone=((XdesxApp)owner.getApplication()).desktopController;
        return phone==null || phone.isFinishing() || phone.isDestroyed() ? null : phone;
    }

    void start() {
        if (window==null || !window.loginEditor(true)) {
            Toast.makeText(owner,R.string.xd_ss_login_unavailable,Toast.LENGTH_LONG).show();
            cancel();
            return;
        }
        registered=true;
        XdesxActivity phone=phone();
        if (phone==null || !ScreenSharePasswords.has(owner,host.id)) { form(); return; }
        owner.status(owner.getString(R.string.xd_ss_login_phone));
        phone.wakePhone();
        ScreenSharePasswords.load(phone,host.id,auth,owner.getString(R.string.xd_ss_unlock_title,host.label()),
                (pass,error) -> {
                    if (pass!=null || closed) { finish(pass); return; }
                    if ("invalidated".equals(error))
                        Toast.makeText(owner,R.string.xd_ss_password_invalidated,Toast.LENGTH_LONG).show();
                    form();
                });
    }

    private int dp(int size) { return Style.dp(owner,size); }

    private void form() {
        if (closed || owner.isFinishing() || owner.isDestroyed()) { cancel(); return; }
        ScrollView scroll=new ScrollView(owner);
        scroll.setBackgroundColor(Style.BACKGROUND);
        scroll.setFillViewport(true);
        LinearLayout box=new LinearLayout(owner) {
            @Override protected void onMeasure(int width,int height) {
                int limit=dp(424);
                super.onMeasure(MeasureSpec.getSize(width)>limit ?
                    MeasureSpec.makeMeasureSpec(limit,MeasureSpec.EXACTLY) : width,height);
            }
        };
        box.setOrientation(LinearLayout.VERTICAL);
        box.setGravity(Gravity.CENTER_VERTICAL);
        box.setPadding(dp(20),dp(16),dp(20),dp(16));
        scroll.addView(box,new FrameLayout.LayoutParams(-1,-2,Gravity.CENTER_HORIZONTAL));
        box.addView(Style.label(owner,owner.getString(R.string.xd_ss_login_title,host.label()),Style.TEXT,Style.TEXT_TITLE));
        TextView who=Style.label(owner,owner.getString(R.string.xd_ss_login_who,host.account,host.host),
                Style.TEXT_DIM,Style.TEXT_BODY);
        who.setPadding(0,dp(6),0,dp(18));
        box.addView(who);

        secret=new androidx.appcompat.widget.AppCompatEditText(owner) {
            @Override public boolean onTextContextMenuItem(int id) { return false; }
        };
        secret.setSingleLine();
        secret.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        // PasswordTransformationMethod can briefly reveal the last character on a captured display.
        secret.setTransformationMethod(new TransformationMethod() {
            @Override public CharSequence getTransformation(CharSequence text,View view) {
                return text==null ? null : new MacPasswordMask(text);
            }
            @Override public void onFocusChanged(View view,CharSequence text,boolean focused,int dir,Rect rect) {}
        });
        secret.setLongClickable(false);
        secret.setSaveEnabled(false);
        secret.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO);
        secret.setImportantForContentCapture(View.IMPORTANT_FOR_CONTENT_CAPTURE_NO);
        secret.setImeOptions(EditorInfo.IME_ACTION_GO | EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING |
                EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN);
        secret.setHint(R.string.xd_ss_password);
        secret.setTextColor(Style.TEXT);
        secret.setHintTextColor(Style.TEXT_DIM);
        secret.setTextSize(Style.TEXT_BODY);
        secret.setBackground(Style.rounded(owner,Style.SURFACE_RAISED,Style.RADIUS));
        secret.setPadding(dp(14),0,dp(14),0);
        box.addView(secret,-1,dp(48));

        CheckBox remember=new CheckBox(owner);
        if (phone()!=null && ScreenSharePasswords.canSave(owner)) {
            remember.setText(R.string.xd_ss_remember_short);
            remember.setTextColor(Style.TEXT);
            remember.setSaveEnabled(false);
            box.addView(remember,-1,dp(42));
            box.addView(Style.label(owner,owner.getString(R.string.xd_ss_remember_note),Style.TEXT_DIM,Style.TEXT_SMALL));
        }
        LinearLayout actions=new LinearLayout(owner);
        actions.setPadding(0,dp(18),0,0);
        TextView cancel=Style.button(owner,owner.getString(R.string.xd_cancel),Style.SURFACE_RAISED,Style.TEXT_BODY,Style.RADIUS);
        TextView go=Style.button(owner,owner.getString(R.string.xd_ss_connect),Style.ACCENT,Style.TEXT_BODY,Style.RADIUS);
        actions.addView(cancel,new LinearLayout.LayoutParams(0,dp(44),1));
        actions.addView(new Space(owner),dp(12),1);
        actions.addView(go,new LinearLayout.LayoutParams(0,dp(44),1));
        box.addView(actions,-1,-2);
        cancel.setOnClickListener(v -> cancel());
        go.setOnClickListener(v -> submit(remember.isChecked()));
        secret.setOnEditorActionListener((v,action,event) -> { submit(remember.isChecked()); return true; });
        // The editor is on a captured display. Use the already visible phone controller
        // to host the IME, otherwise Android can place it behind the desktop.
        if (phone()!=null) {
            secret.setShowSoftInputOnFocus(false);
            secret.setOnClickListener(v -> {
                XdesxActivity controller=phone();
                if (controller!=null && v==secret && !ImePlacement.hasPhysicalKeyboard())
                    controller.showMacKeyboard(secret);
            });
        }
        owner.setContentView(scroll);
        secret.requestFocus();
        window.loginField(secret);
    }

    private void clearField() {
        if (secret==null) return;
        window.clearLoginField(secret);
        secret.getText().clear();
        secret.clearFocus();
        secret=null;
    }

    private void submit(boolean remember) {
        if (closed || secret==null || secret.length()==0) return;
        char[] typed=new char[secret.length()];
        secret.getText().getChars(0,typed.length,typed,0);
        clearField();
        XdesxActivity phone=phone();
        if (!remember || phone==null) { finish(typed); return; }
        saving=typed;
        owner.status(owner.getString(R.string.xd_ss_login_phone));
        phone.wakePhone();
        ScreenSharePasswords.save(phone,host.id,auth,owner.getString(R.string.xd_ss_save_title,host.label()),typed,
                (unused,error) -> {
                    if (!closed && error!=null)
                        Toast.makeText(owner,R.string.xd_ss_not_saved,Toast.LENGTH_LONG).show();
                    finish(typed);
                });
    }

    void cancel() { finish(null); }

    private void finish(char[] pass) {
        if (closed) {
            if (pass!=null) Arrays.fill(pass,(char)0);
            return;
        }
        closed=true;
        clearField();
        if (pass!=null && (owner.isFinishing() || owner.isDestroyed())) {
            Arrays.fill(pass,(char)0);
            pass=null;
        }
        if (saving!=null && saving!=pass) Arrays.fill(saving,(char)0);
        saving=null;
        if (pass==null) auth.cancel();
        if (registered && !window.loginEditor(false) && pass!=null) {
            // A lost input session cannot safely receive the remote desktop.
            Arrays.fill(pass,(char)0);
            pass=null;
        }
        if (pass!=null) owner.status(owner.getString(R.string.xd_ss_connecting,host.label()));
        result.accept(pass);
    }
}
