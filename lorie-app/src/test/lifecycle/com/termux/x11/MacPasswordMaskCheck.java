// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

public final class MacPasswordMaskCheck {
    public static void main(String[] args) {
        StringBuilder text=new StringBuilder();
        MacPasswordMask mask=new MacPasswordMask(text);
        if (mask.length()!=0) throw new AssertionError();
        for (char c : "a!汉字\ud83d\ude00".toCharArray()) {
            text.append(c);
            if (mask.length()!=text.length() || mask.charAt(text.length()-1)!='•' ||
                !mask.toString().matches("•+") || !mask.subSequence(1,text.length()).matches("•*"))
                throw new AssertionError();
        }
        text.delete(1,4);
        if (!"•••".equals(mask.toString())) throw new AssertionError();
        text.setLength(0);
        if (!mask.toString().isEmpty()) throw new AssertionError();
    }
}
