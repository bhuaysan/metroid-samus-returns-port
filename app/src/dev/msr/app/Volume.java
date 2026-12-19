// The volume keys, taken by the app. Passed to Android, each step of the music volume makes
// SystemUI's volume panel animate its slider over the game. So the app sets STREAM_MUSIC itself,
// with no FLAG_SHOW_UI (Main.dispatchKeyEvent), and paces a held key's repeats: each step still
// costs the system a volume broadcast and AudioService's and audioserver's work.
// Pure Java, no Android types, so tests/app/VolumeTest.java runs it on the host JVM.
package dev.msr.app;

final class Volume {
    // android.view.KeyEvent.KEYCODE_VOLUME_UP and KEYCODE_VOLUME_DOWN (API level 1). The RG DS's
    // gpio-keys send only these two; KEYCODE_VOLUME_MUTE is left to Android.
    static final int KEY_UP = 24;
    static final int KEY_DOWN = 25;

    // android.view.KeyEvent.ACTION_DOWN (API level 1).
    static final int ACTION_DOWN = 0;

    // A held key steps at most once per this many ms. Android repeats a held key every 50 ms after
    // 400 ms (ViewConfiguration), 20 steps a second.
    // ASSUMPTION: 250 ms (4 steps a second) keeps a held key's cost near a single step's; flips
    // if a measurement with held keys says otherwise.
    static final long REPEAT_MS = 250;

    // Far enough back that the first event, at any uptime, is more than REPEAT_MS after it.
    private long lastStep = Long.MIN_VALUE / 2;

    static boolean isVolumeKey(int keyCode) {
        return keyCode == KEY_UP || keyCode == KEY_DOWN;
    }

    // The step a key event asks for: +1 up, -1 down, 0 none (not a volume key, not ACTION_DOWN -
    // a release or ACTION_MULTIPLE - or a repeat sooner than REPEAT_MS after the last step). A
    // first press (repeat count 0) always steps; the time is the event's own
    // (KeyEvent.getEventTime, ms, monotonic).
    int step(int keyCode, int action, int repeatCount, long eventTimeMs) {
        if (!isVolumeKey(keyCode) || action != ACTION_DOWN) return 0;
        if (repeatCount > 0 && eventTimeMs - lastStep < REPEAT_MS) return 0;
        lastStep = eventTimeMs;
        return keyCode == KEY_UP ? 1 : -1;
    }

    // True when a step up left the volume where it was below its maximum: AudioService refused
    // it, e.g. at the safe headphone level, which waits for the player's confirmation in SystemUI's
    // dialog - shown only for a call with FLAG_SHOW_UI. Then Main asks once more with the panel,
    // so the dialog can appear.
    static boolean refused(int step, int before, int after, int max) {
        return step > 0 && after == before && after < max;
    }

    // Whether a refused step asks again with the panel: once per press, held or not. A key's
    // repeats share its press's down time (KeyEvent.getDownTime), so a hold that reaches the safe
    // level on a repeat still asks once, and its later repeats do not draw the panel again; the
    // next press asks again.
    static boolean askWithPanel(long downTime, long lastAskedDownTime) {
        return downTime != lastAskedDownTime;
    }
}
