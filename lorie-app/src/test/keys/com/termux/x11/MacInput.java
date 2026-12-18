package com.termux.x11;

/** What Router asks of a Mac's input. */
interface MacInput extends InputSink {
    void semanticKeys(boolean on);
}
