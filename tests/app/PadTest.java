// Host test of app/src/dev/msr/app/Pad.java: the PAD words the d-pad's
// hat samples and the key events hand the native half. A press and its release batched into one
// motion event both arrive, in order; samples without a change add nothing; keys and hat OR
// together; a focus loss leaves nothing held. Run by tests/app/run.sh; last line "PASS pad" or
// the failures and exit 1.
package dev.msr.app;

import java.util.ArrayList;
import java.util.List;

public final class PadTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (ok) return;
        System.out.println("FAIL " + what);
        ++failures;
    }

    // One event's hat samples, oldest first, each {x, y}.
    private static Pad.Hats hats(float[][] s) {
        return new Pad.Hats() {
            @Override
            public float x(int i) {
                return s[i][0];
            }

            @Override
            public float y(int i) {
                return s[i][1];
            }
        };
    }

    private static List<Integer> event(Pad p, float[][] s) {
        final List<Integer> got = new ArrayList<>();
        p.hats(s.length, hats(s), got::add);
        return got;
    }

    private static boolean is(List<Integer> got, int... want) {
        if (got.size() != want.length) return false;
        for (int i = 0; i < want.length; ++i)
            if (got.get(i) != want[i]) return false;
        return true;
    }

    public static void main(String[] args) {
        final int R = Pad.RIGHT, L = Pad.LEFT, U = Pad.UP, D = Pad.DOWN, A = 1;
        check(R == 1 << 4 && L == 1 << 5 && U == 1 << 6 && D == 1 << 7,
                "the d-pad bits are not PAD State's bits 4-7");
        check(Pad.hatBits(1, 0) == R && Pad.hatBits(-1, 0) == L && Pad.hatBits(0, -1) == U
                && Pad.hatBits(0, 1) == D && Pad.hatBits(0.5f, -0.5f) == 0
                && Pad.hatBits(1, 1) == (R | D), "a hat sample is not its d-pad");

        // A press and its release in one batch: history {right}, current {centre}.
        Pad p = new Pad();
        List<Integer> got = event(p, new float[][] {{1, 0}, {0, 0}});
        check(is(got, R, 0), "a batched press and release do not both arrive in order: " + got);
        check(p.bits() == 0, "the d-pad is held after its release");

        // A tap of up then of left, all in one batch, with repeated samples between.
        p = new Pad();
        got = event(p, new float[][] {{0, 0}, {0, -1}, {0, -1}, {0, 0}, {-1, 0}, {0, 0}});
        check(is(got, U, 0, L, 0), "two taps in one batch are not U, 0, L, 0: " + got);

        // A press that lasts beyond the event: only the change, the hat stays held.
        p = new Pad();
        got = event(p, new float[][] {{0, 0}, {0, 1}});
        check(is(got, D) && p.bits() == D, "a press in the current sample is not D, held: " + got);
        got = event(p, new float[][] {{0, 1}, {0, 1}});
        check(is(got, D), "an event without a change does not hand the word once: " + got);

        // Keys and hat together: A held while the d-pad taps right in one batch.
        p = new Pad();
        final List<Integer> keys = new ArrayList<>();
        p.key(A, true, keys::add);
        check(is(keys, A), "a key press is not handed");
        got = event(p, new float[][] {{1, 0}, {0, 0}});
        check(is(got, A | R, A), "a held key is not kept through a batched hat tap: " + got);
        keys.clear();
        p.key(A, false, keys::add);
        check(is(keys, 0) && p.bits() == 0, "a key release is not handed");

        // A and the d-pad's down held when the focus goes; back, nothing is held.
        p = new Pad();
        keys.clear();
        p.key(A, true, keys::add);
        event(p, new float[][] {{0, 1}});
        check(p.bits() == (A | D), "A and DOWN are not held before the focus loss");
        p.release();
        check(p.bits() == 0, "a button or the d-pad is held after the focus loss");
        keys.clear();
        p.key(1 << 1, true, keys::add);
        check(is(keys, 1 << 1), "the first press after the loss is not B alone: " + keys);
        got = event(p, new float[][] {{0, 0}});
        check(is(got, 1 << 1), "a centred hat after the loss is not B alone: " + got);

        if (failures != 0) {
            System.out.println("FAIL pad: " + failures);
            System.exit(1);
        }
        System.out.println("PASS pad");
    }
}
