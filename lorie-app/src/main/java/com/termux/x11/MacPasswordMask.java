// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

/** A live, length-preserving mask. Even the newest keystroke must never reach the desktop pixels. */
final class MacPasswordMask implements CharSequence {
    private final CharSequence source;
    MacPasswordMask(CharSequence source) { this.source=source; }
    @Override public int length() { return source.length(); }
    @Override public char charAt(int index) {
        if (index<0 || index>=length()) throw new IndexOutOfBoundsException();
        return '•';
    }
    @Override public String subSequence(int start,int end) {
        if (start<0 || start>end || end>length()) throw new IndexOutOfBoundsException();
        char[] dots=new char[end-start];
        java.util.Arrays.fill(dots,'•');
        return new String(dots);
    }
    @Override public String toString() { return subSequence(0,length()); }
}
