package io.github.n2ray.xdesk.input;

/**
 * What XDesk's own shell does with a semantic action from a gesture (INPUT.md §3.4, SHORTCUTS.md §5).
 *
 * <p>A whole desktop (X, a Mac) gets keys for most actions instead: the Router sends those and never asks here
 * (Router.desktopAction). What is left is XDesk's own work - the window list, leaving the content, the screens - and
 * that is what this table decides. It lives here, not in the shell, so a test can assert that every action the gesture
 * engines can emit has an answer: a gesture that falls through a switch does nothing, and reads as broken rather than
 * as unbuilt (INPUT.md §2.2, the live shell dropped everything but app switching).
 */
public final class PadActions {
    private PadActions() { }

    /** Nothing to do here: the action belongs to the content, or the shell has no such thing. */
    public static final int NOTHING = 0;
    /** Step through the windows of the desk: arg +1 the next, -1 the previous, 0 the fingers lifted (finish). */
    public static final int WINDOW_STEP = 1;
    /** The window list, shown for a moment and let go again (a peek at everything that is open). */
    public static final int WINDOW_LIST = 2;
    /** Show the desktop behind the windows. */
    public static final int SHOW_DESKTOP = 3;
    /** The next (arg +1) or previous (-1) screen. A gap until XDesk has more than one content screen
     * (SHORTCUTS.md §5 marks it 📝); the shell says so instead of dropping it. */
    public static final int SCREEN_STEP = 4;
    /** The content's own Back, as the Back key of an Android app. */
    public static final int BACK = 5;
    /** Leave the content: its window goes away and the desktop is back. */
    public static final int LEAVE_CONTENT = 6;

    /**
     * @param action one of {@link Input}'s semantic actions
     * @param arg its argument, if it has one
     * @param desktop the content is a whole desktop (X, a Mac): the Router sent keys for everything it could
     * @param secondScreen another screen is there to switch to
     */
    public static int plan(int action, int arg, boolean desktop, boolean secondScreen) {
        switch (action) {
            case Input.BACK:
                // A desktop's Back is Alt+Left (the Router's); an app's is its own Back key
                return desktop ? NOTHING : BACK;
            case Input.FORWARD:
                return NOTHING;
            case Input.HOME:
                // A desktop's Home is Ctrl+Alt+D (the Router's); over an app's window it means the desktop behind it
                return desktop ? NOTHING : SHOW_DESKTOP;
            case Input.OVERVIEW:
                // X has no overview of its own: XDesk's is the window list
                return WINDOW_LIST;
            case Input.SWITCHER:
                return WINDOW_LIST;
            case Input.SWITCH_APP:
                // arg 0 is the fingers lifting, which finishes a step - unless a desktop's Alt is held by the Router
                return desktop && arg != 0 ? NOTHING : WINDOW_STEP;
            case Input.SWITCH_SCREEN:
                return secondScreen ? SCREEN_STEP : NOTHING;
            case Input.CLOSE_WINDOW:
                return desktop ? NOTHING : LEAVE_CONTENT;
            case Input.ZOOM:
            case Input.FULLSCREEN:
                return NOTHING;
            default:
                return NOTHING;
        }
    }

    public static String name(int plan) {
        switch (plan) {
            case NOTHING: return "nothing";
            case WINDOW_STEP: return "windowStep";
            case WINDOW_LIST: return "windowList";
            case SHOW_DESKTOP: return "showDesktop";
            case SCREEN_STEP: return "screenStep";
            case BACK: return "back";
            case LEAVE_CONTENT: return "leaveContent";
            default: return "plan" + plan;
        }
    }
}
