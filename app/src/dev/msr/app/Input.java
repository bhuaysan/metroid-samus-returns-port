// The RG DS's buttons and the lower panel's touch, turned into the 3DS's. Main.java hands this
// class the activity's key and joystick events and the touches of its SurfaceView on display 0,
// the lower panel that shows the 3DS bottom screen; the native half (app/jni/input.cpp) maps a
// touch to bottom-screen pixels and writes the sample into the boundary's input block
// (runtime/shared/boundary.h), from which the guest copies it into HID's shared memory once per
// frame. Everything here runs on the UI thread: the block has one writer.
package dev.msr.app;

import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;

final class Input {
    private Input() { }

    // The PAD bits of HID shared memory ("PAD State"), bits 0-11.
    static final int A = 1, B = 1 << 1, SELECT = 1 << 2, START = 1 << 3, RIGHT = Pad.RIGHT,
            LEFT = Pad.LEFT, UP = Pad.UP, DOWN = Pad.DOWN, R = 1 << 8, L = 1 << 9, X = 1 << 10,
            Y = 1 << 11;

    // The buttons held, from key events and the joystick's hat (Pad.java), and where the PAD
    // word goes.
    private static final Pad PAD = new Pad();
    private static final Pad.Sink SINK = Input::pad;

    static native void pad(int bits);
    static native void touch(boolean down, float x, float y);
    static native void stick(float x, float y);
    static native void thumb(int which, boolean down);
    static native void menu(boolean down);
    static native void lost();

    // The activity's window lost the focus (Main.onWindowFocusChanged). No key or joystick event
    // reaches an unfocused window, so every button, the d-pad, the stick and the clicks are
    // released now (Pad.release; app/jni/input.cpp, lost); the touch is not, the view's own
    // ACTION_UP or ACTION_CANCEL ends it.
    static void focusLost() {
        PAD.release();
        lost();
    }

    // The RG DS's controller ("retrogame_joypad") through its key layout
    // (/system/usr/keylayout/Vendor_484b_Product_1101.kl on the device: 304 BUTTON_A, 305
    // BUTTON_B, 307 BUTTON_X, 308 BUTTON_Y, 310/311 L1/R1, 314 SELECT, 315 START; its d-pad is the
    // hat axes HAT_X/HAT_Y). A LAYOUT CHOICE, for the owner to check: each face button goes to the
    // 3DS button of the same name - KEYCODE_BUTTON_A is 3DS A, B is B, X is X, Y is Y - which is
    // right if the buttons labelled A/B/X/Y on the RG DS send those codes, as their names say.
    // If the owner finds A and B (or X and Y) swapped, swap them here. L2/R2, the stick clicks, C,
    // Z and MODE have no button among the 3DS's twelve and are left to Android. The left analog
    // stick (AXIS_X/AXIS_Y) is the circle pad (app/jni/input.h, stick_cpad); the right stick is
    // not mapped (the old 3DS has no second stick; no saved page says the game reads one). L3,
    // the left stick's click (KEYCODE_BUTTON_THUMBL), is the mark key - "it stutters here" goes
    // into the guest's log and the run's recording (key()); it never reaches the game. R3, the
    // right stick's click (KEYCODE_BUTTON_THUMBR), shows or hides the counter of new pictures a
    // second (app/jni/counter.h); it never reaches the game either. L3+R3 together saves a
    // savestate, SELECT+L3+R3 loads the last one (app/jni/chord.h, which decides it natively:
    // thumb()). L3 alone is still the mark and R3 alone the counter, acting now at their release,
    // since a held click may still become a chord; a chord fires once at the press that completes
    // it and never repeats while held.
    static int bit(int keyCode) {
        switch (keyCode) {
            case KeyEvent.KEYCODE_BUTTON_A: return A;
            case KeyEvent.KEYCODE_BUTTON_B: return B;
            case KeyEvent.KEYCODE_BUTTON_X: return X;
            case KeyEvent.KEYCODE_BUTTON_Y: return Y;
            case KeyEvent.KEYCODE_BUTTON_L1: return L;
            case KeyEvent.KEYCODE_BUTTON_R1: return R;
            case KeyEvent.KEYCODE_BUTTON_SELECT: return SELECT;
            case KeyEvent.KEYCODE_BUTTON_START: return START;
            case KeyEvent.KEYCODE_DPAD_UP: return UP;
            case KeyEvent.KEYCODE_DPAD_DOWN: return DOWN;
            case KeyEvent.KEYCODE_DPAD_LEFT: return LEFT;
            case KeyEvent.KEYCODE_DPAD_RIGHT: return RIGHT;
            default: return 0;
        }
    }

    // A key event: true when it was one of the 3DS's buttons (and is consumed).
    static boolean key(KeyEvent e) {
        // L3 the mark key, R3 the counter's key; together the savestates.
        if (e.getKeyCode() == KeyEvent.KEYCODE_BUTTON_THUMBL
                || e.getKeyCode() == KeyEvent.KEYCODE_BUTTON_THUMBR) {
            final int which = e.getKeyCode() == KeyEvent.KEYCODE_BUTTON_THUMBL ? 0 : 1;
            if (e.getAction() == KeyEvent.ACTION_DOWN && e.getRepeatCount() == 0) thumb(which, true);
            else if (e.getAction() == KeyEvent.ACTION_UP) thumb(which, false);
            return true;
        }
        // The key with Anbernic's mark opens the menu. On the RG DS it is scancode 68,
        // KEYCODE_F10 through the joypad's key layout; BUTTON_MODE is the same key's name on the
        // Plus. The press and the release are both consumed.
        if (e.getKeyCode() == KeyEvent.KEYCODE_F10
                || e.getKeyCode() == KeyEvent.KEYCODE_BUTTON_MODE) {
            if (e.getAction() == KeyEvent.ACTION_DOWN && e.getRepeatCount() == 0) menu(true);
            else if (e.getAction() == KeyEvent.ACTION_UP) menu(false);
            return true;
        }
        final int b = bit(e.getKeyCode());
        if (b == 0) return false;
        if (e.getAction() == KeyEvent.ACTION_DOWN) PAD.key(b, true, SINK);
        else if (e.getAction() == KeyEvent.ACTION_UP) PAD.key(b, false, SINK);
        else pad(PAD.bits());
        return true;
    }

    // A joystick motion event: its hat axes are the d-pad (-1 left/up, +1 right/down), its X and
    // Y axes the left stick, the circle pad. Every hat sample of the event's batch, its history
    // first, goes to the d-pad in order (Pad.hats), so a press and release batched together both
    // reach the game; the stick takes the current sample only (a position, not an edge: the newest
    // is the one that counts).
    static boolean motion(MotionEvent e) {
        if ((e.getSource() & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK
                || e.getAction() != MotionEvent.ACTION_MOVE) return false;
        HATS.e = e;
        HATS.history = e.getHistorySize();
        PAD.hats(HATS.history + 1, HATS, SINK);
        HATS.e = null;
        stick(e.getAxisValue(MotionEvent.AXIS_X), e.getAxisValue(MotionEvent.AXIS_Y));
        return true;
    }

    // One event's hat samples for Pad.hats: 0 .. history - 1 its history, history the current.
    private static final class EventHats implements Pad.Hats {
        MotionEvent e;
        int history;

        private float axis(int axis, int sample) {
            return sample < history ? e.getHistoricalAxisValue(axis, sample) : e.getAxisValue(axis);
        }

        @Override
        public float x(int sample) {
            return axis(MotionEvent.AXIS_HAT_X, sample);
        }

        @Override
        public float y(int sample) {
            return axis(MotionEvent.AXIS_HAT_Y, sample);
        }
    }

    private static final EventHats HATS = new EventHats();

    // The touches of the bottom screen's view: the first finger is the 3DS's one touch point.
    static final View.OnTouchListener TOUCH = (v, e) -> {
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_MOVE:
            case MotionEvent.ACTION_POINTER_DOWN:
            case MotionEvent.ACTION_POINTER_UP:
                touch(true, e.getX(0), e.getY(0));
                break;
            default:  // ACTION_UP, ACTION_CANCEL
                touch(false, 0, 0);
                break;
        }
        return true;
    };
}
