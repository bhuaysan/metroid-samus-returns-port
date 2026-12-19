// Host test of app/src/dev/msr/app/Volume.java: which key events step
// the music volume. A press steps once, a release and other keys never, a held key's repeats at
// most once per Volume.REPEAT_MS. Run by tests/app/run.sh; last line "PASS volume" or the first
// failures and exit 1. Also when a step up counts as refused and whether it asks again with the
// panel (once per press).
package dev.msr.app;

public final class VolumeTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (ok) return;
        System.out.println("FAIL " + what);
        ++failures;
    }

    public static void main(String[] args) {
        final int up = Volume.KEY_UP, down = Volume.KEY_DOWN;
        final int D = Volume.ACTION_DOWN, U = 1, MULTIPLE = 2;  // KeyEvent.ACTION_UP 1, MULTIPLE 2
        check(D == 0, "ACTION_DOWN is not KeyEvent's 0");
        // android.view.KeyEvent's values (API level 1), which Main passes on unchanged.
        check(up == 24 && down == 25, "the key codes are not KEYCODE_VOLUME_UP/DOWN (24, 25)");
        check(Volume.isVolumeKey(up) && Volume.isVolumeKey(down), "a volume key is not one");
        check(!Volume.isVolumeKey(164), "KEYCODE_VOLUME_MUTE (164) is taken; it goes to Android");
        check(!Volume.isVolumeKey(96) && !Volume.isVolumeKey(0), "BUTTON_A or 0 is a volume key");

        Volume v = new Volume();
        check(v.step(up, D, 0, 1000) == 1, "a press of UP does not step up");
        check(v.step(up, U, 0, 1080) == 0, "a release steps");
        check(v.step(down, D, 0, 1100) == -1, "a press of DOWN 20 ms later does not step down");
        check(v.step(96, D, 0, 5000) == 0, "another key steps");
        check(v.step(up, MULTIPLE, 0, 6000) == 0, "ACTION_MULTIPLE steps");

        // A held key: Android repeats it every 50 ms after 400 ms; steps at most every REPEAT_MS.
        v = new Volume();
        int steps = 0;
        long t = 10_000;
        steps += Math.abs(v.step(up, D, 0, t));
        for (int r = 1; r <= 40; ++r) steps += Math.abs(v.step(up, D, r, t + 400 + 50L * (r - 1)));
        // 0.4 + 39 * 0.05 = 2.35 s held: the press at 0, then repeats at 400, 650, ... 2350 ms
        final long held = 400 + 50L * 39;
        final long want = 1 + 1 + (held - 400) / Volume.REPEAT_MS;
        check(steps == want, "a held key stepped " + steps + " times, want " + want);
        check(Volume.REPEAT_MS >= 50, "REPEAT_MS does not slow Android's 50 ms repeat");

        // Repeats exactly REPEAT_MS apart all step; one ms sooner does not.
        v = new Volume();
        check(v.step(down, D, 0, 0) == -1, "the first press at time 0 does not step");
        check(v.step(down, D, 1, Volume.REPEAT_MS - 1) == 0, "a repeat sooner than REPEAT_MS steps");
        check(v.step(down, D, 2, Volume.REPEAT_MS) == -1, "a repeat REPEAT_MS later does not step");

        // A new press always steps, also right after a step (two quick taps are two steps).
        v = new Volume();
        check(v.step(up, D, 0, 500) == 1 && v.step(up, U, 0, 520) == 0
                  && v.step(up, D, 0, 560) == 1, "a second press 60 ms later does not step");

        // A repeat with no step before it (its press went elsewhere, e.g. before the activity had
        // focus) steps once, then paces - also right after boot, at an uptime below REPEAT_MS.
        v = new Volume();
        check(v.step(up, D, 7, 3000) == 1, "a repeat with no press before it does not step");
        check(v.step(up, D, 8, 3050) == 0, "the next repeat 50 ms later steps");
        v = new Volume();
        check(v.step(up, D, 3, 100) == 1, "a first repeat at uptime 100 ms does not step");

        // Refused: a step up that left the volume where it was, below the maximum (the safe
        // headphone level); not a step down, not at the maximum, not a step that moved.
        check(Volume.refused(1, 10, 10, 15), "a step up held at 10 of 15 is not refused");
        check(!Volume.refused(1, 15, 15, 15), "a step up at the maximum is refused");
        check(!Volume.refused(-1, 0, 0, 15), "a step down at 0 is refused");
        check(!Volume.refused(1, 4, 5, 15), "a step up that moved is refused");
        // The panel for a refused step, once per press (Main keeps the last asked down time): a
        // hold that starts below the safe level and is refused on a repeat asks once; its later
        // repeats do not; the next press asks again.
        long asked = Long.MIN_VALUE;
        final long hold = 5000, next = 9000;
        check(Volume.askWithPanel(hold, asked), "a hold refused first on a repeat does not ask");
        asked = hold;
        check(!Volume.askWithPanel(hold, asked), "a later repeat of the same hold asks again");
        check(Volume.askWithPanel(next, asked), "the next press does not ask");

        if (failures > 0) {
            System.out.println(failures + " failures");
            System.exit(1);
        }
        System.out.println("PASS volume");
    }
}
