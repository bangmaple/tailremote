package io.github.bangmaple.tailremote;

import android.text.Editable;
import android.text.InputType;
import android.text.Selection;
import android.view.KeyEvent;
import android.view.View;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;

/** Keeps the words typed on the screen keyboard like a text field, and hands on what changed at their end after each edit. */
abstract class Typing extends BaseInputConnection {
    private String sent = "";
    private int batch;

    Typing(View view, EditorInfo info) {
        super(view, true);
        info.inputType = InputType.TYPE_CLASS_TEXT;
        info.imeOptions = EditorInfo.IME_ACTION_NONE | EditorInfo.IME_FLAG_NO_ENTER_ACTION | EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN;
        info.initialSelStart = info.initialSelEnd = 0;
    }

    /** The letter before the cursor goes. */
    abstract void erase();
    void eraseNext() {}
    abstract void write(String text);
    /** A key that is no letter goes down. False when it means nothing here. */
    abstract boolean press(KeyEvent event);

    boolean isEmpty() { return sent.isEmpty(); }

    private boolean sync() {
        if (batch > 0) return true;
        Editable text = getEditable();
        String now = text.toString();
        Wire.Change change = new Wire.Change(sent, now);
        sent = now;
        for (int i = 0; i < change.erase; i++) erase();
        if (!change.type.isEmpty()) write(change.type);
        // Enter begins anew; old words are of no use to the keyboard.
        if (now.endsWith("\n") || now.length() > 2000) {
            sent = "";
            text.clear();
        }
        return true;
    }

    @Override
    public boolean beginBatchEdit() {
        batch++;
        return true;
    }

    @Override
    public boolean endBatchEdit() {
        if (batch > 0) batch--;
        sync();
        return batch > 0;
    }

    @Override
    public boolean setComposingText(CharSequence text, int cursor) {
        super.setComposingText(text, cursor);
        return sync();
    }

    @Override
    public boolean commitText(CharSequence text, int cursor) {
        super.commitText(text, cursor);
        return sync();
    }

    @Override
    public boolean deleteSurroundingText(int before, int after) {
        if (getEditable().length() == 0) {
            for (int i = 0; i < before; i++) erase();
            for (int i = 0; i < after; i++) eraseNext();
            return true;
        }
        super.deleteSurroundingText(before, after);
        return sync();
    }

    /** The cursor stays at the end, because only the end can be changed over there. */
    @Override
    public boolean setSelection(int start, int end) {
        Editable text = getEditable();
        Selection.setSelection(text, text.length());
        return true;
    }

    @Override
    public boolean sendKeyEvent(KeyEvent event) {
        Editable text = getEditable();
        if (event.getKeyCode() == KeyEvent.KEYCODE_DEL && text.length() > 0) {
            if (event.getAction() != KeyEvent.ACTION_DOWN) return true;
            text.delete(Character.offsetByCodePoints(text, text.length(), -1), text.length());
            return sync();
        }
        return event.getAction() != KeyEvent.ACTION_DOWN || press(event) || super.sendKeyEvent(event);
    }
}
