package com.termux.x11;
oneway interface IXdesxWindowListener {
    void taskEnded(int fullscreenTask);
    void editorRequested(int display, long pressedAt);
}
