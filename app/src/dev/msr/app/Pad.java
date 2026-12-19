// The 3DS buttons held: the key events' buttons and the joystick's hat (the RG DS's d-pad), whose
// OR is the PAD word Input.java hands the native half. Pure Java without android.*, so the host
// JVM tests it (tests/app/PadTest.java); Input.java feeds it from the UI thread, its only thread.
package dev.msr.app;

final class Pad {
    // Where each change of the PAD word goes (Input.pad on the device).
    interface Sink {
        void pad(int bits);
    }

    // The hat axes of one joystick motion event's samples: `n` samples, 0 the oldest, n - 1 the
    // event's current values.
    interface Hats {
        float x(int sample);
        float y(int sample);
    }

    // PAD bits of the d-pad (Input.RIGHT, LEFT, UP, DOWN; HID shared memory "PAD State", bits 4-7).
    static final int RIGHT = 1 << 4, LEFT = 1 << 5, UP = 1 << 6, DOWN = 1 << 7;

    private int keys;  // the buttons held, from key events
    private int hat;   // the d-pad, from the joystick's hat axes

    int bits() {
        return keys | hat;
    }

    // The d-pad of one hat sample: -1 left/up, +1 right/down, a direction past half way.
    static int hatBits(float hx, float hy) {
        return (hx < -0.5f ? LEFT : 0) | (hx > 0.5f ? RIGHT : 0) | (hy < -0.5f ? UP : 0)
                | (hy > 0.5f ? DOWN : 0);
    }

    // A key event's button `bit` pressed or released: the PAD word to the sink.
    void key(int bit, boolean down, Sink out) {
        if (down) keys |= bit;
        else keys &= ~bit;
        out.pad(bits());
    }

    // One motion event's hat samples, oldest first. Android batches ACTION_MOVE samples into one
    // event, the older ones as its history, so a d-pad press and its release can arrive in one
    // event. Each sample whose d-pad differs from the one before is handed to the sink in order;
    // the native half's latch (boundary::write_sample) then keeps a press shorter than a guest
    // frame for the next frame. With no change the word is still handed once (the native half
    // drops an unchanged word).
    void hats(int n, Hats h, Sink out) {
        boolean sent = false;
        for (int i = 0; i < n; ++i) {
            final int b = hatBits(h.x(i), h.y(i));
            if (b == hat) continue;
            hat = b;
            out.pad(bits());
            sent = true;
        }
        if (!sent) out.pad(bits());
    }

    // The window lost the focus: nothing is held any more. An unfocused window gets no key
    // events, so a button released while it is away would stay held for the game. The native half
    // is told by Input.focusLost (which also centres the stick); no word goes to a sink here. A
    // button still down when the focus returns counts as up until it is pressed again.
    void release() {
        keys = 0;
        hat = 0;
    }
}
