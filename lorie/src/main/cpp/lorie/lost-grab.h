/*
 * A game locks the pointer into its picture: a grab confined to a window. X releases that when the window goes, but
 * Wine confines to a window of its own desktop process. A game that hangs while it ends has closed its window and
 * still holds the pointer, with the game's (often invisible) cursor: the whole desktop looks dead.
 *
 * So the confined grab of a process that had managed windows and has none any more ends after LOST_GRAB_WAIT.
 * A tool that picks a place on the screen (a screenshot, xkill) holds the pointer without a window too, but does not
 * confine it. A game that opens its window anew (another resolution) is back before the time is over.
 * ponytail: only windows in _NET_CLIENT_LIST count. If a game ever goes on in an override-redirect window, look for
 * viewable children of the root as well.
 */
#ifndef LOST_GRAB_WAIT
#define LOST_GRAB_WAIT 2000 /* ms */
#endif

static pid_t windowPids[256], lostGrabPid;
static int nWindowPids;
static OsTimerPtr lostGrabTimer;

static pid_t grabPid(DeviceIntPtr dev) {
    GrabPtr grab = dev ? dev->deviceGrab.grab : NULL;
    ClientPtr client = grab && !dev->deviceGrab.fromPassiveGrab && !dev->deviceGrab.implicitGrab
                       ? clients[CLIENT_ID(grab->resource)] : NULL;
    pid_t pid = client ? GetClientPid(client) : 0;
    return pid > 0 ? pid : 0;
}

static pid_t confiningPid(void) {
    pid_t pid = grabPid(inputInfo.pointer);
    return pid && inputInfo.pointer->deviceGrab.grab->confineTo ? pid : 0;
}

static Bool hasWindow(pid_t pid) {
    for (int i = 0; i < nWindowPids; i++)
        if (windowPids[i] == pid)
            return TRUE;
    return FALSE;
}

static CARD32 lostGrabFired(OsTimerPtr t, CARD32 now, void *arg) {
    DeviceIntPtr pointer = inputInfo.pointer, keyboard = inputInfo.keyboard;
    pid_t pid = confiningPid();
    WindowPtr w;

    if (!pid || pid != lostGrabPid || hasWindow(pid))
        return 0;
    LogMessageVerb(X_INFO, 0, "pid %d has no window any more and still held the pointer: released\n", (int) pid);
    w = pointer->deviceGrab.grab->confineTo;
    pointer->deviceGrab.DeactivateGrab(pointer);
    if (grabPid(keyboard) == pid)
        keyboard->deviceGrab.DeactivateGrab(keyboard);
    /* Invisible, but it would go on taking the clicks of what is below it. Wine maps it again for the next game. */
    if (w->drawable.class == InputOnly && w->overrideRedirect)
        UnmapWindow(w, FALSE);
    return 0;
}

/* _NET_CLIENT_LIST changed */
static void lostGrabCheck(PropertyPtr list) {
    pid_t pid = confiningPid();
    Bool had = pid && hasWindow(pid);

    if (!list || list->format != 32)
        return; /* the window manager restarts: it knows no windows, the programs still have them */
    nWindowPids = 0;
    for (uint32_t i = 0; i < list->size && nWindowPids < (int) (sizeof(windowPids) / sizeof(windowPids[0])); i++) {
        WindowPtr w;
        if (dixLookupWindow(&w, ((CARD32 *) list->data)[i], serverClient, DixGetAttrAccess) == Success && wClient(w))
            windowPids[nWindowPids++] = GetClientPid(wClient(w));
    }
    if (had && !hasWindow(pid)) {
        lostGrabPid = pid;
        lostGrabTimer = TimerSet(lostGrabTimer, 0, LOST_GRAB_WAIT, lostGrabFired, NULL);
    }
}
