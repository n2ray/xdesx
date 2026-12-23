package io.github.n2ray.xdesx.input;

import org.junit.Test;
import static org.junit.Assert.*;

public class ViewportGesturesTest implements ViewportGestures.Target {
    private final FakeScheduler clock = new FakeScheduler();
    private final ViewportGestures gestures = new ViewportGestures(clock,this,1,8,400,300);
    private float zoom=1, dx, dy, pan, clickX;
    private boolean desktop=true, cycleAllowed=true;
    private int starts, ends, downs, ups, cancels, menus, cycles, finishes;

    private int decoration, begins, taps;
    private boolean stale;
    @Override public int fingerTarget() { return decoration; }
    @Override public boolean fingerPress(boolean drag,float x,float y) {
        if (stale) return false;
        if (drag) begins++; else { taps++;clickX=x; }
        return true;
    }

    @Test public void acrossEdgeDragsWithoutLongPressOrCoasting() {
        decoration=ViewportGestures.EDGE_X;
        e(0,Touches.DOWN,0,20);
        e(10,Touches.MOVE,0,26);
        assertEquals(0,begins);
        e(20,Touches.MOVE,0,45);
        e(40,Touches.UP,0,75);
        assertEquals(1,begins);assertEquals(1,ups);assertEquals(0,starts);
        assertEquals(0,downs);
    }
    @Test public void alongEdgeStillScrolls() {
        decoration=ViewportGestures.EDGE_Y;
        e(0,Touches.DOWN,0,10);
        e(20,Touches.MOVE,0,40);
        e(30,Touches.UP,0,50);
        assertEquals(0,begins);assertEquals(1,starts);
    }
    @Test public void assistedTapUsesReleasePointAndCannotBecomeADrag() {
        decoration=ViewportGestures.BUTTON;
        e(0,Touches.DOWN,0,30);
        e(20,Touches.UP,0,34);
        assertEquals(1,taps);assertEquals(34f,clickX,0);
        e(50,Touches.DOWN,0,34);
        e(65,Touches.MOVE,0,56);
        e(90,Touches.UP,0,34);
        assertEquals(1,taps);assertEquals(0,starts);assertEquals(0,downs);
    }
    @Test public void replacedControlCannotFallThroughToAnotherWindow() {
        decoration=ViewportGestures.BUTTON;
        e(0,Touches.DOWN,0,30);
        stale=true;
        e(20,Touches.UP,0,31);
        assertFalse(gestures.tapped());
        assertEquals(0,downs);assertEquals(0,taps);
    }
    @Test public void settingsControlAllowsScrollWithoutClicking() {
        decoration=ViewportGestures.CONTROL;
        e(0,Touches.DOWN,0,30);
        e(20,Touches.UP,0,32);
        assertEquals(1,taps);
        e(60,Touches.DOWN,0,30);
        e(90,Touches.MOVE,0,60);
        e(120,Touches.UP,0,80);
        assertEquals(1,starts);assertEquals(1,taps);assertEquals(0,downs);
    }
    @Test public void cornerCancelReleasesAndPinchDoesNotResize() {
        decoration=ViewportGestures.CORNER;
        e(0,Touches.DOWN,0,10);
        e(20,Touches.MOVE,0,40);
        gestures.cancel();
        assertEquals(1,begins);assertEquals(1,cancels);
        e(50,Touches.DOWN,0,20);
        e(60,Touches.POINTER_DOWN,1,20,60);
        e(90,Touches.MOVE,0,10,75);
        assertTrue(zoom>1);assertEquals(1,begins);
    }
    public float zoom() { return zoom; }
    public void transform(float r,float fx,float fy,float tx,float ty) { zoom*=r; pan+=tx-fx; }
    public void touch(int action,float x,float y) {
        if (action==Touches.DOWN) { downs++; clickX=x; }
        if (action==Touches.UP) ups++;
        if (action==Touches.CANCEL) cancels++;
    }
    public boolean beginScroll(float x,float y) { if (desktop) starts++; return desktop; }
    public void scroll(float x,float y) { dx+=x; dy+=y; }
    public void endScroll() { ends++; }
    public boolean desktopActions() { return desktop; }
    public boolean canCycle() { return cycleAllowed; }
    public void context(float x,float y) { menus++; }
    public void cycle(int step) { cycles+=step; }
    public void finishCycle(boolean cancel) { if (!cancel) finishes++; }

    private void e(long ms,int action,int index,float... xs) {
        clock.advance(ms);
        Touches sample = new Touches().set(action,index,ms);
        for(int i=0;i<xs.length;i++) sample.pointer(i,xs[i],50);
        gestures.onTouch(sample);
    }

    @Test public void onlyCompletedTapAnnouncesClick() {
        e(0,Touches.DOWN,0,30);
        assertFalse(gestures.tapped());
        e(30,Touches.UP,0,30);
        assertTrue(gestures.tapped());
        e(80,Touches.DOWN,0,30);
        assertFalse(gestures.tapped());
        e(100,Touches.MOVE,0,90);
        e(120,Touches.UP,0,90);
        assertFalse(gestures.tapped());
        e(150,Touches.DOWN,0,30);
        e(170,Touches.CANCEL,0,30);
        assertFalse(gestures.tapped());
        assertEquals(1,downs);
        assertEquals(1,ups);
    }

    @Test public void doubleTapAnchorsFirstTapAndLongPressDrags() {
        e(0,Touches.DOWN,0,30); e(30,Touches.UP,0,30);
        e(90,Touches.DOWN,0,34); e(120,Touches.UP,0,34);
        assertEquals(2,downs); assertEquals(2,ups); assertEquals(30,clickX,0);
        e(160,Touches.DOWN,0,25); e(600,Touches.MOVE,0,85);
        assertEquals(25,clickX,0); assertEquals(3,downs); assertEquals(0,starts);
        e(660,Touches.CANCEL,0,85); assertEquals(1,cancels);
    }

    @Test public void oneFingerScrollCoastsThenFirstTapOnlyBrakes() {
        e(0,Touches.DOWN,0,0); e(16,Touches.MOVE,0,20); e(32,Touches.MOVE,0,40);
        e(48,Touches.UP,0,60); clock.advance(110);
        assertTrue(dx>60); assertEquals(0,ends);
        e(111,Touches.DOWN,0,5); e(150,Touches.UP,0,5);
        float stopped=dx; clock.advance(400);
        assertEquals(stopped,dx,0); assertEquals(1,ends); assertEquals(0,downs);
        e(401,Touches.DOWN,0,5); e(430,Touches.UP,0,5); assertEquals(1,downs);
    }

    @Test public void pairScrollRetainsLockAndStationaryLiftHasNoInertia() {
        e(0,Touches.DOWN,0,20); e(10,Touches.POINTER_DOWN,1,20,120);
        e(26,Touches.MOVE,0,40,140); e(42,Touches.MOVE,0,50,150);
        // Stretch after committing the scroll must not magnify the view.
        e(58,Touches.MOVE,0,30,190); e(180,Touches.POINTER_UP,1,30,190);
        e(186,Touches.UP,0,30); clock.advance(600);
        assertEquals(1,zoom,0); assertEquals(40,dx,0);
        assertEquals(1,starts); assertEquals(1,ends); assertEquals(0,menus); assertEquals(0,downs);
    }

    @Test public void pairScrollReleaseUsesCentroidEvenAfterOneFingerLifts() {
        e(0,Touches.DOWN,0,10); e(5,Touches.POINTER_DOWN,1,10,110);
        e(21,Touches.MOVE,0,30,130); e(37,Touches.MOVE,0,50,150);
        e(53,Touches.POINTER_UP,1,70,170); e(55,Touches.UP,0,70);
        clock.advance(200); assertTrue(dx>60); assertEquals(0,dy,0); assertEquals(0,ends);
        gestures.cancel(); assertEquals(1,ends);
    }

    @Test public void pinchAndZoomedPanStayDistinct() {
        e(0,Touches.DOWN,0,50); e(5,Touches.POINTER_DOWN,1,50,150);
        e(20,Touches.MOVE,0,25,175); e(30,Touches.MOVE,0,35,185);
        e(40,Touches.POINTER_UP,1,35,185); e(45,Touches.UP,0,35);
        assertEquals(1.5,zoom,.001); assertEquals(0,starts);
        e(50,Touches.DOWN,0,25); e(60,Touches.POINTER_DOWN,1,25,125);
        e(80,Touches.MOVE,0,45,145); e(90,Touches.MOVE,0,30,160);
        e(95,Touches.POINTER_UP,1,30,160); e(100,Touches.UP,0,30);
        assertEquals(1.5,zoom,.001); assertEquals(30,pan,.01); assertEquals(0,menus);
    }

    @Test public void rightTapAndThreeFingerSwitchHaveIndependentPermissions() {
        cycleAllowed=false;
        e(0,Touches.DOWN,0,20); e(15,Touches.POINTER_DOWN,1,20,70);
        e(40,Touches.POINTER_UP,1,20,70); e(48,Touches.UP,0,20); assertEquals(1,menus);
        e(70,Touches.DOWN,0,100); e(75,Touches.POINTER_DOWN,1,100,130);
        e(80,Touches.POINTER_DOWN,2,100,130,160); e(95,Touches.MOVE,0,25,55,85);
        e(99,Touches.POINTER_UP,2,25,55,85); e(103,Touches.POINTER_UP,1,25,55); e(110,Touches.UP,0,25);
        assertEquals(0,cycles); assertEquals(0,starts); assertEquals(1,menus);
        cycleAllowed=true;
        e(140,Touches.DOWN,0,100); e(145,Touches.POINTER_DOWN,1,100,130);
        e(150,Touches.POINTER_DOWN,2,100,130,160); e(165,Touches.MOVE,0,25,55,85);
        e(170,Touches.POINTER_UP,2,25,55,85); e(180,Touches.POINTER_UP,1,25,55); e(190,Touches.UP,0,25);
        assertEquals(1,cycles); assertEquals(1,finishes);
    }

    @Test public void geometryChangeDiscardsQueuedWheelAndDoesNotClickOnOldLift() {
        e(0,Touches.DOWN,0,20);
        e(10,Touches.MOVE,0,40);
        gestures.cancel(); // The viewport moved before the scheduled wheel frame.
        e(16,Touches.UP,0,40);
        clock.advance(800);
        assertEquals(0,dx,0);
        assertEquals(1,ends);
        assertEquals(0,downs);
        e(810,Touches.DOWN,0,60);
        e(820,Touches.UP,0,60);
        assertEquals(1,downs);
        assertEquals(60,clickX,0);
    }

    @Test public void surfaceLossDisarmsPendingHoldAndStopsActiveFling() {
        e(0,Touches.DOWN,0,30);
        gestures.cancel();
        clock.advance(500);
        assertEquals(0,downs);
        e(510,Touches.DOWN,0,0);
        e(526,Touches.MOVE,0,20);
        e(542,Touches.MOVE,0,40);
        e(558,Touches.UP,0,60);
        clock.advance(600);
        assertTrue(dx>60);
        gestures.cancel();
        float atLoss=dx;
        clock.advance(850);
        assertEquals(atLoss,dx,0);
        assertEquals(1,ends);
    }

    @Test public void longPressLiftingIsTheRightClickAndMovingDrags() {
        e(0,Touches.DOWN,0,40); e(500,Touches.UP,0,42);
        assertEquals(1,menus); assertEquals(0,downs); assertEquals(0,ups); assertEquals(0,starts);
        e(600,Touches.DOWN,0,40); e(1000,Touches.MOVE,0,60); e(1020,Touches.MOVE,0,80); e(1040,Touches.UP,0,80);
        assertEquals(1,downs); assertEquals(1,ups); assertEquals(1,menus);
        assertEquals(40,clickX,0);   // the button went down where the finger did, before it moved
    }

    @Test public void longPressOnAnAppThatTakesTouchesIsOneClick() {
        desktop=cycleAllowed=false;
        e(0,Touches.DOWN,0,40); e(500,Touches.UP,0,41);
        assertEquals(1,downs); assertEquals(1,ups); assertEquals(0,menus);
    }

    @Test public void nativeAppKeepsDirectTouchAndPinchInsteadOfWheel() {
        desktop=cycleAllowed=false;
        e(0,Touches.DOWN,0,20); e(20,Touches.MOVE,0,44); e(30,Touches.UP,0,50);
        assertEquals(1,downs); assertEquals(1,ups); assertEquals(0,starts);
        e(40,Touches.DOWN,0,20); e(45,Touches.POINTER_DOWN,1,20,120);
        e(55,Touches.MOVE,0,40,140); e(65,Touches.MOVE,0,15,165);
        e(75,Touches.POINTER_UP,1,15,165); e(80,Touches.UP,0,15);
        assertEquals(1.5,zoom,.001); assertEquals(0,menus); assertEquals(0,starts);
    }
}
