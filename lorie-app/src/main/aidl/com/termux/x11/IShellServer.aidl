package com.termux.x11;

import com.termux.x11.IInjector;
import android.os.ParcelFileDescriptor;

/** The process xdesx starts by itself through wireless debugging, see ShellServer. */
interface IShellServer {
    /** The APK install this process was started from. Ids stay fixed: a newer app must be able to ask an older server. */
    int version() = 1;
    /** Ends any earlier session and returns an injector for a new one. */
    IInjector newSession() = 2;
    /** Ends this process. For a server of another version. */
    void exit() = 3;
    /** Ends any earlier wireless session and returns an injector for a new one, next to the app session: see WirelessDisplay. */
    IInjector newWirelessSession() = 4;
    /** Ends any earlier split-stage session and returns an injector for a new one: see SplitStageActivity (DISPLAY.md §15). */
    IInjector newSplitSession() = 5;
    /**
     * Runs one command as the shell user in this process and returns its output ("" on success with no output, null
     * when the command could not run). The app is the only caller (onTransact checks its uid); it needs this for the
     * few things only the shell user may do: device_config, dumpsys.
     */
    String run(String command) = 6;
    /** A private lifetime socket. Returns the pairing data once and revokes access on EOF. */
    ParcelFileDescriptor openInterface() = 7;
}
