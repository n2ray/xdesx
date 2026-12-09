package io.github.n2ray.xdesk.input;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNotEquals;

import org.junit.Test;

/**
 * Every gesture of SHORTCUTS.md §5, from the action the gesture engine emits (the same ones gestures.json records) to
 * what the live shell does with it. The bug this guards against is not a wrong decision but a missing one: the shell
 * that ran until 1.0 dropped every action but app switching, so three fingers up and all four-finger gestures did
 * nothing at all (INPUT.md 2.2.1).
 */
public class PadActionsTest {
    private static final boolean DESKTOP = true, WINDOW = false, SECOND_SCREEN = true, ONE_SCREEN = false;

    private static void gesture(String name, int action, int arg, int onDesktop, int onWindow) {
        assertEquals(name + " over a desktop", PadActions.name(onDesktop),
                PadActions.name(PadActions.plan(action, arg, DESKTOP, SECOND_SCREEN)));
        assertEquals(name + " over an app's window", PadActions.name(onWindow),
                PadActions.name(PadActions.plan(action, arg, WINDOW, SECOND_SCREEN)));
    }

    /** SHORTCUTS.md §5, the table row by row. */
    @Test public void everyDocumentedGestureHasAnAnswer() {
        // 三指上滑 / 总览
        gesture("three fingers up (overview)", Input.OVERVIEW, 0, PadActions.WINDOW_LIST, PadActions.WINDOW_LIST);
        // 三指下滑 / 回桌面: the desktop gets Ctrl+Alt+D from the Router; over a window XDesk shows the desktop
        gesture("three fingers down (home)", Input.HOME, 0, PadActions.NOTHING, PadActions.SHOW_DESKTOP);
        // 三指左右滑 / 切应用: the desktop holds Alt and steps (Router); over a window XDesk steps its own
        gesture("three fingers sideways (app switching)", Input.SWITCH_APP, 1, PadActions.NOTHING, PadActions.WINDOW_STEP);
        gesture("three fingers sideways, lifted", Input.SWITCH_APP, 0, PadActions.WINDOW_STEP, PadActions.WINDOW_STEP);
        // 四指上滑 / 切换器
        gesture("four fingers up (switcher)", Input.SWITCHER, 0, PadActions.WINDOW_LIST, PadActions.WINDOW_LIST);
        // 四指左右滑 / 切换当前屏 (📝 until there is more than one content screen)
        gesture("four fingers sideways (screen)", Input.SWITCH_SCREEN, 1, PadActions.SCREEN_STEP, PadActions.SCREEN_STEP);
    }

    /** A single screen has nothing to switch to; the shell is told so rather than being asked to invent one. */
    @Test public void screenSwitchNeedsASecondScreen() {
        assertEquals(PadActions.NOTHING, PadActions.plan(Input.SWITCH_SCREEN, 1, DESKTOP, ONE_SCREEN));
        assertEquals(PadActions.SCREEN_STEP, PadActions.plan(Input.SWITCH_SCREEN, 1, DESKTOP, SECOND_SCREEN));
    }

    /**
     * No action the engines can emit may fall into the default: that is exactly how the dead gestures happened. The
     * ones that legitimately answer "nothing" are those the content owns (an app's own keys) or that XDesk has no
     * thing for yet - and those are listed here one by one, so a new action cannot join them by accident.
     */
    @Test public void noActionFallsThrough() {
        int[] all = {Input.BACK, Input.HOME, Input.OVERVIEW, Input.SWITCHER, Input.SWITCH_APP,
            Input.SWITCH_SCREEN, Input.ZOOM, Input.FORWARD, Input.CLOSE_WINDOW, Input.FULLSCREEN};
        for (int action : all) {
            for (boolean desktop : new boolean[]{DESKTOP, WINDOW}) {
                int plan = PadActions.plan(action, 1, desktop, SECOND_SCREEN);
                assertNotEquals("no plan for " + Input.actionName(action) + " (desktop=" + desktop + ")", 99, plan);
                switch (action) {
                    case Input.BACK:
                        assertEquals(Input.actionName(action), desktop ? PadActions.NOTHING : PadActions.BACK, plan);
                        break;
                    case Input.HOME:
                        assertEquals(Input.actionName(action), desktop ? PadActions.NOTHING : PadActions.SHOW_DESKTOP, plan);
                        break;
                    case Input.OVERVIEW:
                    case Input.SWITCHER:
                        assertEquals(Input.actionName(action), PadActions.WINDOW_LIST, plan);
                        break;
                    case Input.SWITCH_APP:
                        assertEquals(Input.actionName(action), desktop ? PadActions.NOTHING : PadActions.WINDOW_STEP, plan);
                        break;
                    case Input.SWITCH_SCREEN:
                        assertEquals(Input.actionName(action), PadActions.SCREEN_STEP, plan);
                        break;
                    case Input.CLOSE_WINDOW:
                        assertEquals(Input.actionName(action), desktop ? PadActions.NOTHING : PadActions.LEAVE_CONTENT, plan);
                        break;
                    default:
                        // Zoom and fullscreen are the content's own gestures; a desktop gets them as keys from the
                        // Router, a window has no such thing yet
                        assertEquals(Input.actionName(action), PadActions.NOTHING, plan);
                        break;
                }
            }
        }
    }

    /** An unknown number is not an action; it must still be answered, not crash a gesture. */
    @Test public void unknownActionsAreAnswered() {
        assertEquals(PadActions.NOTHING, PadActions.plan(0, 0, DESKTOP, SECOND_SCREEN));
        assertEquals(PadActions.NOTHING, PadActions.plan(1234, 0, WINDOW, SECOND_SCREEN));
    }
}
