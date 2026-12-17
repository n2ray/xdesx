// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.text.Editable;
import android.text.Selection;
import android.view.KeyEvent;
import android.view.View;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import java.util.function.BooleanSupplier;

/** Phone IME client for a Mac login. The visible editor remains the only password buffer. */
final class MacPhoneIme extends BaseInputConnection {
    private final View host;
    private final EditText field;
    private final BooleanSupplier current;
    private boolean closed;
    private int batches;

    MacPhoneIme(View host, EditText field, EditorInfo out, BooleanSupplier current) {
        super(host,true);
        this.host=host;
        this.field=field;
        this.current=current;
        out.inputType=field.getInputType();
        out.imeOptions=field.getImeOptions();
        out.initialSelStart=field.getSelectionStart();
        out.initialSelEnd=field.getSelectionEnd();
    }

    private boolean valid() { return !closed && current.getAsBoolean(); }

    // Reject delayed edits after blur/submit, even if the same Mac becomes active again.
    @Override public Editable getEditable() { return valid() ? field.getText() : null; }

    @Override public boolean beginBatchEdit() {
        if (!valid()) return false;
        batches++;
        return true;
    }

    @Override public boolean endBatchEdit() {
        if (batches==0) return false;
        if (--batches>0) return true;
        Editable text=getEditable();
        if (text!=null) host.getContext().getSystemService(InputMethodManager.class).updateSelection(host,
                Selection.getSelectionStart(text),Selection.getSelectionEnd(text),
                getComposingSpanStart(text),getComposingSpanEnd(text));
        return false;
    }

    @Override public boolean performEditorAction(int action) {
        if (!valid()) return false;
        if (action!=EditorInfo.IME_ACTION_GO && action!=EditorInfo.IME_ACTION_DONE &&
                action!=EditorInfo.IME_ACTION_UNSPECIFIED) return false;
        field.onEditorAction(EditorInfo.IME_ACTION_GO);
        return true;
    }

    @Override public boolean sendKeyEvent(KeyEvent event) {
        if (!valid()) return false;
        if (event.getKeyCode()==KeyEvent.KEYCODE_ENTER || event.getKeyCode()==KeyEvent.KEYCODE_NUMPAD_ENTER) {
            if (event.getAction()==KeyEvent.ACTION_DOWN && event.getRepeatCount()==0)
                performEditorAction(EditorInfo.IME_ACTION_GO);
            return true;
        }
        // Never dispatch through the desktop controller's Linux / remote key fallback.
        return field.dispatchKeyEvent(event);
    }

    @Override public void closeConnection() {
        closed=true;
        super.closeConnection();
    }
}
