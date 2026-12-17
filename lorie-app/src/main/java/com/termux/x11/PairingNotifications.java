package com.termux.x11;

/** The first prompt belongs to the pairing page. Only its step 2 button may take the user to Settings. */
final class PairingNotifications {
    enum Action { NONE, REQUEST, ENABLE_APP, ENABLE_CHANNEL, START }

    private boolean prepare, open, requested;
    private Action waiting = Action.NONE;
    private Action returned = Action.NONE;

    void showPage(boolean offerPermission) {
        prepare = offerPermission;
        open = false;  // A result for a previous page must not open Settings on this one.
        returned = Action.NONE;
    }

    void open() { open = true; }

    boolean needsCheck() {
        return waiting == Action.NONE && (prepare || open);
    }

    Action next(boolean granted, boolean appEnabled, boolean channelEnabled) {
        if (!needsCheck()) return Action.NONE;
        prepare = false;
        if (!granted && !requested && returned == Action.NONE) {
            requested = true;
            waiting = Action.REQUEST;
            return Action.REQUEST;
        }
        if (!open) return Action.NONE;
        open = false;
        Action previous = returned;
        returned = Action.NONE;
        // Don't bounce back into a settings screen the user just left disabled.
        if (!granted || !appEnabled) return previous == Action.NONE ? Action.ENABLE_APP : Action.NONE;
        if (!channelEnabled) return previous == Action.ENABLE_CHANNEL ? Action.NONE : Action.ENABLE_CHANNEL;
        return Action.START;
    }

    void permissionAnswered() {
        if (waiting == Action.REQUEST) waiting = Action.NONE;
    }

    void visitingSettings(Action target) {
        waiting = target;
        open = true;
    }

    void settingsReturned() {
        if (waiting != Action.ENABLE_APP && waiting != Action.ENABLE_CHANNEL) return;
        if (open) returned = waiting;
        waiting = Action.NONE;
    }
}
