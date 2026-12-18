// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.app.Activity;
import android.content.Intent;
import android.os.*;
import android.widget.*;
import com.termux.x11.screenshare.*;

/** Root of the Mac window task. The picture joins this task so both move together. */
public final class XdesxMacActivity extends Activity implements ScreenShareSource.WindowResult {
    private static final java.util.Map<String,XdesxMacActivity> owners=new java.util.HashMap<>();
    // The proxy prepares the launch on its socket thread. Activity owners and display updates
    // are accessed on the main thread. Each pending request belongs to exactly one X window.
    private static final java.util.concurrent.ConcurrentMap<String,Runnable> fullscreenRequests =
        new java.util.concurrent.ConcurrentHashMap<>();
    static void prepareFullscreen(String key,Runnable request) {
        fullscreenRequests.put(key,request);
    }
    static void openOnDisplay(String key,int display) {
        new Handler(Looper.getMainLooper()).post(()->{
            XdesxMacActivity owner=owners.get(key);
            if(owner!=null && owner.waitingForMove) {
                // The shell has verified the move. Android can deliver display configuration
                // to this Activity later, so use the verified display for initial video sizing.
                owner.waitingForMove=false;
                owner.open(display);
            }
        });
    }
    static final java.util.concurrent.ConcurrentMap<String,XdesxWindow> cursorWindows=new java.util.concurrent.ConcurrentHashMap<>();
    public static void pictureCursor(String key,android.graphics.Bitmap bitmap,int hotX,int hotY,android.graphics.Rect picture){
        XdesxWindow window=key==null?null:cursorWindows.get(key);
        if(window!=null)window.pictureCursor(bitmap,hotX,hotY,picture);
    }
    private String key,host;
    private boolean waitingForMove;
    private boolean pending;
    private DesktopMacLogin login;
    private Button connect;
    private LinearLayout page;
    private TextView problem;
    void status(String message) {
        connect.setText(message);
        connect.setEnabled(false);
        setContentView(page);
    }
    /** Why the connection ended, above the button for the next try: the phone's toast is easily missed here. */
    static void ended(String host,String reason) {
        for (XdesxMacActivity owner:owners.values()) if (host.equals(owner.host)) {
            owner.problem.setText(reason);
            owner.problem.setVisibility(android.view.View.VISIBLE);
        }
    }
    static void closeWindow(String key) {
        fullscreenRequests.remove(key);
        new Handler(Looper.getMainLooper()).post(()->{
            XdesxMacActivity owner=owners.get(key);
            if(owner!=null){owner.disconnect();owner.finishAndRemoveTask();}
        });
    }
    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        key=getIntent().getStringExtra("window");
        host=getIntent().getStringExtra("host");
        if(key==null || host==null || ScreenShareStore.find(this,host)==null){finish();return;}
        waitingForMove=getIntent().getBooleanExtra("hdmi_first",false) &&
            (state==null || !state.getBoolean("hdmiReady"));
        if(waitingForMove && !fullscreenRequests.containsKey(key)){finishAndRemoveTask();return;}
        owners.put(key,this);
        ScreenShareSource.start(this);
        connect=new Button(this);
        connect.setText(com.termux.x11.app.R.string.xd_ss_connect);
        problem=Style.label(this,"",Style.TEXT,Style.TEXT_BODY);
        problem.setGravity(android.view.Gravity.CENTER);
        int gap=Style.dp(this,20);
        problem.setPadding(gap,0,gap,gap);
        problem.setVisibility(android.view.View.GONE);
        page=new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setGravity(android.view.Gravity.CENTER);
        page.setBackgroundColor(Style.BACKGROUND);
        page.addView(problem,-2,-2);
        page.addView(connect,-2,-2);
        setContentView(page);
        connect.setOnClickListener(v->{
            if (!waitingForMove) open(getDisplay().getDisplayId());
        });
        if(!waitingForMove) open(getDisplay().getDisplayId());
    }
    @Override protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state);
        state.putBoolean("hdmiReady",!waitingForMove);
    }
    // Not onRestart: a connection that fails before its picture opens only pauses this window.
    @Override protected void onResume() {
        super.onResume();
        if (!pending && connect!=null) {
            connect.setText(com.termux.x11.app.R.string.xd_ss_connect);
            connect.setEnabled(true);
        }
    }
    @Override protected void onPostResume() {
        super.onPostResume();
        if(!waitingForMove) return;
        Runnable request=fullscreenRequests.remove(key);
        if(request!=null) request.run();
    }
    private void open(int display){
        if(pending || isFinishing())return;
        pending=true;
        connect.setEnabled(false);
        problem.setVisibility(android.view.View.GONE);
        ScreenShareSource.get().open(ScreenShareSource.key(host),display,this);
    }
    @Override public void requestLogin(ScreenShareStore.Host mac, java.util.function.Consumer<char[]> answer) {
        if (login!=null) login.cancel();
        login=new DesktopMacLogin(this, cursorWindows.get(key), mac, answer);
        login.start();
    }
    @Override public boolean dispatchKeyEvent(android.view.KeyEvent event) {
        if (login!=null && event.getKeyCode()==android.view.KeyEvent.KEYCODE_ESCAPE) {
            if (event.getAction()==android.view.KeyEvent.ACTION_UP) login.cancel();
            return true;
        }
        return super.dispatchKeyEvent(event);
    }
    public void showSession(String id) {
        if (isFinishing() || isDestroyed() || !id.equals(host)) return;

        pending=false;
        login=null;
        // The login has just given the keyboard back, which changes this display's configuration a moment later. When
        // that falls into the opening of the picture, HyperOS leaves the window's size behind as a crop of the task,
        // and fullscreen shows only the top left part of the picture. So the keyboard goes first.
        picture=()->{
            picture=null;
            if (isFinishing() || isDestroyed()) return;
            startActivity(new Intent(this,ScreenShareActivity.class)
                .putExtra(ScreenShareActivity.EXTRA_HOST,id).putExtra("xdesx_input",true).putExtra("xdesx_window",key)
                .addFlags(Intent.FLAG_ACTIVITY_NO_ANIMATION));
        };
        XdesxWindow window=cursorWindows.get(key);
        if (window==null || window.fullscreen() || !hasKeyboard(getResources().getConfiguration())) picture.run();
        else {
            Runnable late=picture; // a keyboard that stays must not keep the picture away
            connect.postDelayed(()->{ if (picture==late) late.run(); },500);
        }
    }
    private Runnable picture;
    private static boolean hasKeyboard(android.content.res.Configuration c) {
        return c.keyboard!=android.content.res.Configuration.KEYBOARD_NOKEYS;
    }
    @Override public void onConfigurationChanged(android.content.res.Configuration c) {
        super.onConfigurationChanged(c);
        if (picture!=null && !hasKeyboard(c)) picture.run();
    }
    public void shown(String key, InputSink input) { }
    public void failed(String key,String reason) {
        if (isDestroyed() || isFinishing()) return;
        finishAndRemoveTask();
        Toast.makeText(this,reason,Toast.LENGTH_LONG).show();
    }
    private void disconnect() {
        if (host==null) return;
        ScreenShareSource source=ScreenShareSource.get();
        source.closeWindowLogin(host,this);
        if (login!=null) login.cancel();
        source.disconnect(host);
        host=null;
    }
    @Override protected void onDestroy() {
        if (owners.remove(key,this)) disconnect();
        else if (login!=null) login.cancel();
        super.onDestroy();
    }
}
