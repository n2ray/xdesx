// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.ArrayList;
import java.util.List;
import java.util.function.Consumer;
import android.content.SharedPreferences;

/** Phone-local shortcut row. A short modifier tap arms one chord, a hold lasts until lift. */
final class PhoneFunctionKeys extends LinearLayout {
    interface Sink { void key(int scan, boolean down); }
    private FrameLayout root;
    private View pad,viewport;
    private final View handle;
    private Sink sink;
    private Consumer<String> insertText;
    private final LinearLayout row;
    private final Map<String,TextView> catalog=new LinkedHashMap<>();
    private final List<String> visible=new ArrayList<>();
    private final SharedPreferences preferences;
    final KeyProfiles profiles;
    private final HorizontalScrollView scroll;
    private final Map<Integer,Key> keys=new LinkedHashMap<>();
    private boolean side,dark;
    private static final String POSITION_X="function-key-position-x", POSITION_Y="function-key-position-y",
            PROFILES="function-key-profiles";
    private float fractionX, fractionY;
    private final int slop;

    public PhoneFunctionKeys(android.content.Context context) {
        super(context);
        String moveLabel=context.getString(com.termux.x11.app.R.string.xu_move_keys);
        slop=ViewConfiguration.get(getContext()).getScaledTouchSlop();
        setGravity(Gravity.CENTER_VERTICAL);
        setPadding(dp(3),dp(2),dp(3),dp(2));
        setClickable(true);
        TextView grip = new Grip(context);
        grip.setText("⠿");grip.setGravity(Gravity.CENTER);grip.setContentDescription(moveLabel);
        handle=grip;
        addView(grip,dp(ClassicTheme.KEY_GRIP_DP),-1);
        scroll=new HorizontalScrollView(getContext()) {
            private int tickX;
            private long lastTick;
            @Override public boolean dispatchTouchEvent(MotionEvent event) {
                int action=event.getActionMasked();
                if (action==MotionEvent.ACTION_DOWN) tickX=getScrollX();
                boolean handled=super.dispatchTouchEvent(event);
                if (action==MotionEvent.ACTION_MOVE && Math.abs(getScrollX()-tickX)>=dp(44)
                        && event.getEventTime()-lastTick>=45) {
                    tickX=getScrollX();
                    lastTick=event.getEventTime();
                    performHapticFeedback(android.os.Build.VERSION.SDK_INT>=34
                            ? android.view.HapticFeedbackConstants.SEGMENT_FREQUENT_TICK
                            : android.view.HapticFeedbackConstants.CLOCK_TICK);
                }
                return handled;
            }
        };
        scroll.setHorizontalScrollBarEnabled(false);
        row=new LinearLayout(getContext());scroll.addView(row);
        addView(scroll,new LayoutParams(0,-1,1));
        int[] scans={29,56,53,105,108,103,106,15,1,28,57,14,111};
        String[] labels={"Ctrl","Alt","/","←","↓","↑","→","Tab","Esc","↵","Space","⌫","Del"};
        for(int i=0;i<scans.length;i++) addKey(scans[i],labels[i]);

        addText("@");
        addKey(42,"Shift");
        addKey(Router.MAC_COMMAND,"⌘").setContentDescription("Command");
        addKey(Router.MAC_OPTION,"⌥").setContentDescription("Option");
        addKey(Router.MAC_CONTROL,"⌃").setContentDescription("Control");
        // ⌘ on a Mac, Ctrl elsewhere. The catalog's names are saved, so they are not the translated labels.
        addShortcut(46,"Copy",android.R.string.copy);addShortcut(47,"Paste",android.R.string.paste);
        addShortcut(45,"Cut",android.R.string.cut);addShortcut(30,"SelectAll",android.R.string.selectAll);
        addShortcut(44,"Undo",com.termux.x11.app.R.string.xu_key_undo);
        addKey(102,"Home");addKey(107,"End");
        addKey(104,"PgUp");addKey(109,"PgDn");
        for(int i=0;i<10;i++) addKey(59+i,"F"+(i+1));
        addKey(87,"F11");addKey(88,"F12");
        addKey(125,"Super");
        addKey(110,"Ins");addKey(58,"Caps");addKey(127,"Menu");
        for(String literal:new String[]{"~","|","\\","-","_","$","#","&","*","[","]","{","}",
                "`","'","\"","=","+",":",";","<",">","(",")","!","^","%"}) addText(literal);
        preferences=getContext().getSharedPreferences("xdesx-phone",0);
        loadPosition();
        // function-key-order: the only one before 1.1.0-beta.33
        profiles=new KeyProfiles(preferences.getString(PROFILES,null),preferences.getString("function-key-order",null));
        showProfile();
        setVisibility(GONE);
    }

    void attach(FrameLayout root, View pad, View viewport, Sink sink, Consumer<String> insertText) {
        if (this.root != null) throw new IllegalStateException("Already attached");
        this.root=root;this.pad=pad;this.viewport=viewport;this.sink=sink;this.insertText=insertText;
        root.addView(this,new FrameLayout.LayoutParams(-1,dp(ClassicTheme.KEY_ROW_DP)));
        View.OnLayoutChangeListener reposition=(v,l,t,r,b,ol,ot,or,ob)->place();
        root.addOnLayoutChangeListener(reposition);
        pad.addOnLayoutChangeListener(reposition);
        viewport.addOnLayoutChangeListener(reposition);
    }
    private void showProfile(){
        visible.clear();
        for(String id:profiles.keys().split(" ")) if(catalog.containsKey(id) && !visible.contains(id)) visible.add(id);
        rebuildRow();
        scroll.scrollTo(0,0);
    }
    /** The profiles were edited or another one was chosen. */
    void profilesChanged(){
        preferences.edit().putString(PROFILES,profiles.save()).apply();
        showProfile();
    }
    private Key addKey(int scan,String label) {
        Key key=new Key(scan,label);
        keys.put(scan,key);
        catalog.put(label,key);
        return key;
    }
    private void addShortcut(int scan,String id,int label) {
        Key key=addKey(scan,id);
        key.shortcut=true;
        key.setText(label);
    }
    CharSequence label(String id){return catalog.get(id).getText();}
    CharSequence description(String id){return catalog.get(id).getContentDescription();}
    private void addText(String literal){
        TextView key=new TextView(getContext());
        key.setText(literal);key.setGravity(Gravity.CENTER);key.setTextSize(14);
        key.setFocusable(false);key.setOnClickListener(v -> { tick(v); insertText.accept(literal); });
        catalog.put(literal,key);
    }
    List<String> editorKeys(boolean active){
        if(active)return new ArrayList<>(visible);
        List<String> more=new ArrayList<>(catalog.keySet());
        more.removeAll(visible);
        return more;
    }
    void moveKey(String id,boolean active,int slot){
        if(!catalog.containsKey(id))return;
        int previous=visible.indexOf(id);
        if(previous>=0){
            visible.remove(previous);
            if(previous<slot)slot--;
        }
        if(active)visible.add(Math.max(0,Math.min(slot,visible.size())),id);
        profiles.setKeys(String.join(" ",visible));
        preferences.edit().putString(PROFILES,profiles.save()).apply();
        rebuildRow();
    }
    private void rebuildRow(){
        release();
        row.removeAllViews();
        for(String id:visible){
            TextView key=catalog.get(id);
            row.addView(key,Math.max(dp(id.length()>3?57:44),dp(16)+Math.round(key.getPaint().measureText(key.getText().toString()))),-1);
        }
    }
    private int dp(int n){return Math.round(getResources().getDisplayMetrics().density*n);}
    void configure(boolean landscape,boolean night) {
        if(side!=landscape)release();
        side=landscape;dark=night;handle.setVisibility(side?VISIBLE:GONE);
        GradientDrawable bg=new GradientDrawable();bg.setColor(ClassicTheme.keySurface(dark));
        bg.setAlpha(side?ClassicTheme.FLOAT_ALPHA:255);
        bg.setCornerRadius(dp(side?ClassicTheme.FLOAT_RADIUS_DP:0));setBackground(bg);
        for(TextView key:catalog.values())key.setTextColor(ClassicTheme.keyText(dark));
        ((TextView)handle).setTextColor(ClassicTheme.keyGrip(dark));
        for(Key k:keys.values())k.paint();
        place();
    }
    void toggle(){boolean show=getVisibility()!=VISIBLE;release();setVisibility(show?VISIBLE:GONE);if(show)place();}
    private void savePosition() {
        preferences.edit().putFloat(POSITION_X,fractionX).putFloat(POSITION_Y,fractionY).apply();
    }

    private final class Grip extends androidx.appcompat.widget.AppCompatTextView {
        private float startX, startY, initialX, initialY;
        private boolean moved;
        private long previousTap;
        private float tapX, tapY;

        Grip(android.content.Context context) {
            super(context);
            setSoundEffectsEnabled(false);
            setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_YES);
        }

        @Override public boolean onTouchEvent(MotionEvent e) {
            if (!side || root == null) return false;
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    startX=e.getRawX(); startY=e.getRawY();
                    initialX=PhoneFunctionKeys.this.getX(); initialY=PhoneFunctionKeys.this.getY();
                    moved=false;
                    break;
                case MotionEvent.ACTION_MOVE:
                    float dx=e.getRawX()-startX, dy=e.getRawY()-startY;
                    if (!moved && dx*dx + dy*dy <= slop*slop) break;
                    View area=floatingArea();
                    int travelX=area.getWidth()-PhoneFunctionKeys.this.getWidth();
                    int travelY=root.getHeight()-PhoneFunctionKeys.this.getHeight();
                    if (travelX>0) fractionX=unit((initialX+dx-area.getLeft())/travelX);
                    if (travelY>0) fractionY=unit((initialY+dy)/travelY);
                    moved=true;
                    place();
                    break;
                case MotionEvent.ACTION_UP:
                    if (moved) {
                        previousTap=0;
                        savePosition();
                    } else {
                        long now=e.getEventTime();
                        int radius=ViewConfiguration.get(getContext()).getScaledDoubleTapSlop();
                        float tx=startX-tapX, ty=startY-tapY;
                        if (previousTap!=0 && now-previousTap<=ViewConfiguration.getDoubleTapTimeout()
                                && tx*tx+ty*ty<=radius*radius) {
                            previousTap=0;
                            performClick();
                        } else {
                            previousTap=now;
                            tapX=startX; tapY=startY;
                        }
                    }
                    break;
                case MotionEvent.ACTION_CANCEL:
                    previousTap=0;
                    loadPosition();
                    place();
                    break;
            }
            return true;
        }

        @Override public boolean performClick() {
            super.performClick();
            fractionX=.5f;
            fractionY=Float.NaN;
            preferences.edit().remove(POSITION_X).remove(POSITION_Y).apply();
            place();
            return true;
        }

        @Override public void onInitializeAccessibilityNodeInfo(android.view.accessibility.AccessibilityNodeInfo node) {
            super.onInitializeAccessibilityNodeInfo(node);
            node.setScrollable(true);
            node.addAction(android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_UP);
            node.addAction(android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_DOWN);
            node.addAction(android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_LEFT);
            node.addAction(android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_RIGHT);
        }

        @Override public boolean performAccessibilityAction(int action, android.os.Bundle args) {
            if (side && root != null) {
                if (action == android.R.id.accessibilityActionScrollLeft) fractionX=unit(fractionX-.1f);
                else if (action == android.R.id.accessibilityActionScrollRight) fractionX=unit(fractionX+.1f);
                else if (action == android.R.id.accessibilityActionScrollUp ||
                        action == android.R.id.accessibilityActionScrollDown) {
                    int travel=Math.max(1,root.getHeight()-PhoneFunctionKeys.this.getHeight());
                    fractionY=unit(PhoneFunctionKeys.this.getY()/travel +
                            (action == android.R.id.accessibilityActionScrollUp ? -.1f : .1f));
                } else return super.performAccessibilityAction(action,args);
                place();
                savePosition();
                return true;
            }
            return super.performAccessibilityAction(action,args);
        }
    }

    private void loadPosition(){
        fractionX=preferences.getFloat(POSITION_X,.5f);
        fractionY=preferences.getFloat(POSITION_Y,Float.NaN);
    }
    private static float unit(float n){return Math.max(0f,Math.min(1f,n));}
    private View floatingArea(){return viewport.getVisibility()==VISIBLE ? viewport : pad;}
    private void place(){
        if(root==null || getVisibility()!=VISIBLE || root.getWidth()<=0)return;
        View area=side ? floatingArea() : pad;
        int left=area.getLeft(),w=side?Math.min(dp(ClassicTheme.FLOAT_WIDTH_DP),area.getWidth()):area.getWidth();
        if(w<=0)return;
        FrameLayout.LayoutParams lp=(FrameLayout.LayoutParams)getLayoutParams();
        if(lp.width!=w){lp.width=w;setLayoutParams(lp);}
        if(side){
            int travelY=Math.max(0,root.getHeight()-lp.height);
            float y=Float.isNaN(fractionY)?area.getTop()+dp(ClassicTheme.FLOAT_MARGIN_DP):fractionY*travelY;
            setX(left+fractionX*(area.getWidth()-w));
            setY(Math.max(0,Math.min(y,travelY)));
        }else{setX(left);setY(pad.getTop());}
    }
    void release(){for(Key k:keys.values()){k.removeCallbacks(k.hold);k.up();k.tracking=false;k.sticky=false;k.paint();}}
    private static void tick(View key) {
        key.performHapticFeedback(android.view.HapticFeedbackConstants.CLOCK_TICK);
    }
    void chordUsed(){for(Key k:keys.values())if(k.sticky){k.sticky=false;k.up();k.paint();}}
    private void promoteModifiers(Key except){
        for(Key k:keys.values())if(k!=except && k.modifier && k.tracking && !k.held){k.removeCallbacks(k.hold);k.startHold();}
    }
    boolean shortcutArmed(){
        promoteModifiers(null);
        for(Key k:keys.values())if(k.modifier && k.down)return true;
        return false;
    }
    private final class Key extends androidx.appcompat.widget.AppCompatTextView {
        final int scan;final boolean modifier;
        boolean down,sticky,tracking,held,shortcut;
        float x,y;
        final Runnable hold=this::startHold;
        Key(int scan,String label){super(PhoneFunctionKeys.this.getContext());this.scan=scan;modifier=scan==29||scan==56||scan==42||scan==125||scan!=Router.scan(scan);
            setText(label);setGravity(Gravity.CENTER);setTextSize(14);setClickable(true);setFocusable(false);}
        void paint(){setTextColor(ClassicTheme.keyText(dark));setBackgroundColor(down?ClassicTheme.keyDown(dark):Color.TRANSPARENT);setSelected(down);}
        void press(){if(!down){if(shortcut)sink.key(Router.MAC_COMMAND,true);sink.key(scan,true);down=true;}paint();}
        void up(){if(down){sink.key(scan,false);if(shortcut)sink.key(Router.MAC_COMMAND,false);down=false;}paint();}
        void startHold(){if(tracking && !held){tick(this);if(!modifier)promoteModifiers(this);held=true;sticky=false;press();getParent().requestDisallowInterceptTouchEvent(true);}}
        @Override public boolean performClick(){
            super.performClick();
            tick(this);
            promoteModifiers(this);
            if(modifier){sticky=!sticky;if(sticky)press();else up();}
            else{press();up();chordUsed();}
            return true;
        }
        @Override public boolean onTouchEvent(MotionEvent e){
            switch(e.getActionMasked()){
                case MotionEvent.ACTION_DOWN:
                    tracking=true;held=false;x=e.getX();y=e.getY();postDelayed(hold,ViewConfiguration.getLongPressTimeout());return true;
                case MotionEvent.ACTION_MOVE:
                    if(!held && Math.hypot(e.getX()-x,e.getY()-y)>slop){tracking=false;removeCallbacks(hold);}return true;
                case MotionEvent.ACTION_CANCEL:
                case MotionEvent.ACTION_UP:
                    removeCallbacks(hold);
                    if(held){up();if(!modifier)chordUsed();}
                    else if(tracking && e.getActionMasked()==MotionEvent.ACTION_UP)performClick();
                    tracking=false;held=false;return true;
                default:return true;
            }
        }
    }
}
