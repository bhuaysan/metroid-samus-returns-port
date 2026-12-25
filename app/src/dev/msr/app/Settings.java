// The app's settings: the defaults from assets/settings.properties in a packaged APK, or in the
// shell from files/settings.properties, which the settings screen writes. The keys are the intent
// extras' names (Main.java), and a value comes from, in this order, the intent extra, the
// override file (packaged APK), the properties file, today's constant. No Android classes here, so
// tests/app/SettingsTest.java runs it on the host.
// A value in a file that is not a whole number, is out of its range or has a name no extra has is
// refused by name (Refused); it is never replaced by the default. An extra stays as lenient as it
// always was (native: any other value is 1x), only its type is checked.
// In a packaged APK the game's files/settings-override.properties holds only the settings the
// player changed, each as `key=value` beside `key.builder=<the default it overrode>`. Between the
// extra and the packaged defaults file, an override counts only while its recorded default still
// is the default now (the packaged file, else the constant): a new build that sets that key anew
// wins (the newer choice), one that leaves it keeps the player's value. The shell (no
// assets/settings.properties) has no overrides.
package dev.msr.app;

import java.io.IOException;
import java.io.InputStream;
import java.util.Map;
import java.util.Properties;

final class Settings {
    static final class Refused extends Exception {
        private static final long serialVersionUID = 1L;

        Refused(String why) {
            super(why);
        }
    }

    // name, default (today's constant; -1: the native side decides, resolve_lever), the file's
    // smallest and largest value. native is 1, the panels' size: in play on the RG DS on Vulkan
    // 57.6 to 57.7 guest frames a second against 54.0 to 54.1 at 2x (15 s windows, 2026-12-23).
    // msr-linux passes -1 and keeps 2x (app.cpp resolve_native).
    // lang (not "language", which is the start's string extra for the guest's --language, Main.java):
    // 0 the device's (Locale.getLanguage()), then the game's language byte (runtime/guest/title.cpp):
    // 1 English, 2 French, 3 German, 4 Italian, 5 Spanish, 8 Dutch; title.cpp offers 6 and 7 for
    // no language. The in-game menu's choice (app/jni/menu.h, files/settings.txt) wins over it.
    private static final String[] KEYS = {"native", "lever", "audio", "gyro", "gyrosens",
                                          "gyroinvert", "counter", "lang", "interpolate"};
    private static final int[] DEFAULT = {1, -1, 1, 1, 100, 0, 0, 0, 0};
    private static final int[] MIN = {0, 0, 0, 0, 1, 0, 0, 0, 0};
    private static final int[] MAX = {2, 255, 1, 1, 1000, 3, 1, 8, 1};
    // native's built-in default before it was 1. An override file written then records it as the
    // default it overrode: such a choice still counts while no defaults file sets the key.
    private static final int NATIVE_WAS = -1;
    // The language setting's values the screen offers: 0 the device's, then the title's languages.
    static final int[] LANGUAGES = {0, 1, 2, 3, 4, 5, 8};

    // Whether v is a language byte this title offers (0 Auto, 1-5, 8; 6 and 7 are not accepted).
    static boolean languageOffered(int v) {
        return (v >= 0 && v <= 5) || v == 8;
    }

    static int languageIndex(int v) {
        for (int i = 0; i < LANGUAGES.length; ++i) if (LANGUAGES[i] == v) return i;
        return 0;
    }

    // The guest's --language for a language setting of the title's values; for 0 (or anything
    // else) `device`.
    static String languageCode(int language, String device) {
        switch (language) {
            case 1: return "en";
            case 2: return "fr";
            case 3: return "de";
            case 4: return "it";
            case 5: return "es";
            case 8: return "nl";
            default: return device;
        }
    }

    static final String EXTRA = "extra", FILE = "file", FALLBACK = "default", OVERRIDE = "override";
    // The override file in the game's files/ and the suffix of a key's recorded default.
    static final String OVERRIDE_FILE = "settings-override.properties";
    static final String BASE = ".builder";

    private final int[] value = new int[KEYS.length];
    private final String[] source = new String[KEYS.length];
    // Keys whose override was left out because the packaged default changed since (describe()).
    private final boolean[] stale = new boolean[KEYS.length];

    // The override file, checked: per key whether it is set, the player's value and the default
    // it overrode.
    static final class Overrides {
        final boolean[] set = new boolean[KEYS.length];
        final int[] value = new int[KEYS.length], base = new int[KEYS.length];
    }

    private Settings() {
    }

    private static int index(String key) {
        for (int i = 0; i < KEYS.length; ++i) if (KEYS[i].equals(key)) return i;
        throw new IllegalArgumentException(key);
    }

    // extras: the intent's extras by name (null: none); file: the properties file (null: none).
    static Settings resolve(Map<String, Object> extras, Properties file) throws Refused {
        return resolve(extras, file, null);
    }

    // The override file's text read and checked: a name that is no setting (with or without
    // BASE), a value without its default or a default without its value, a value outside its
    // range, a default outside its range and the constant, and a file Properties cannot read are
    // refused by name.
    static Overrides readOverrides(InputStream in) throws Refused {
        final Properties p = new Properties();
        try {
            p.load(in);
        } catch (IOException | IllegalArgumentException x) {
            throw new Refused(OVERRIDE_FILE + ": cannot be read: " + x.getMessage());
        }
        return overrides(p);
    }

    static Overrides overrides(Properties p) throws Refused {
        for (String name : p.stringPropertyNames()) {
            final String k = name.endsWith(BASE) ? name.substring(0, name.length() - BASE.length()) : name;
            boolean known = false;
            for (String key : KEYS) known |= key.equals(k);
            if (!known) throw new Refused(OVERRIDE_FILE + ": \"" + name + "\" is not a setting");
        }
        final Overrides o = new Overrides();
        for (int i = 0; i < KEYS.length; ++i) {
            final String v = p.getProperty(KEYS[i]), b = p.getProperty(KEYS[i] + BASE);
            if (v == null && b == null) continue;
            if (v == null || b == null) {
                throw new Refused(OVERRIDE_FILE + ": " + (v == null ? KEYS[i] + BASE + " without " + KEYS[i]
                                                                    : KEYS[i] + " without " + KEYS[i] + BASE));
            }
            o.value[i] = parse(OVERRIDE_FILE, KEYS[i], v, MIN[i], MAX[i]);
            final int low = KEYS[i].equals("native") ? NATIVE_WAS : Math.min(MIN[i], DEFAULT[i]);
            o.base[i] = parse(OVERRIDE_FILE, KEYS[i] + BASE, b, low, MAX[i]);
            o.set[i] = true;
        }
        return o;
    }

    // The settings a start uses (Main.settings). built: the APK carries assets/settings.properties,
    // which is `file` then; else `file` is the shell's own (or null) and no override is read.
    // override: the override file's stream (null: none).
    // A refused override file leaves the start going on the packaged defaults, its reason appended
    // to `refused`, the file untouched: settings never touch the saves, so neither way could lose
    // one, but a stopped start would leave the player a game that cannot start until its private
    // files are cleared (adb, or clearing the app's data), while this keeps it playable with the
    // default values. The settings screen shows the same reason, and only a change the player makes
    // there replaces the file. A refused defaults file or extra still stops the start (Refused).
    static Settings forStart(Map<String, Object> extras, boolean built, Properties file,
                             InputStream override, StringBuilder refused) throws Refused {
        if (!built) return resolve(extras, file);
        Overrides over = null;
        if (override != null) {
            try {
                over = readOverrides(override);
            } catch (Refused r) {
                refused.append(r.getMessage());
            }
        }
        return resolve(extras, file, over);
    }

    // overrides: the game's checked override file (null: none, or refused); only a packaged APK
    // passes one.
    static Settings resolve(Map<String, Object> extras, Properties file, Overrides overrides)
            throws Refused {
        if (file != null) {
            for (String name : file.stringPropertyNames()) {
                boolean known = false;
                for (String k : KEYS) known |= k.equals(name);
                if (!known) {
                    throw new Refused("settings.properties: \"" + name + "\" is not a setting");
                }
            }
        }
        final Settings s = new Settings();
        for (int i = 0; i < KEYS.length; ++i) {
            final String k = KEYS[i];
            final Object e = extras == null ? null : extras.get(k);
            if (e != null) {
                if (!(e instanceof Integer)) {
                    throw new Refused("extra " + k + " is not a whole number: " + e);
                }
                s.value[i] = (Integer) e;
                s.source[i] = EXTRA;
            }
            // The file's value is checked even when an extra overrides it: a bad file is bad
            // whichever extra is given.
            final String f = file == null ? null : file.getProperty(k);
            final int base = f != null ? parse("settings.properties", k, f, MIN[i], MAX[i]) : DEFAULT[i];
            final boolean over = overrides != null && overrides.set[i];
            s.stale[i] = over && overrides.base[i] != base
                    && !(f == null && k.equals("native") && overrides.base[i] == NATIVE_WAS);
            if (e != null) continue;
            if (over && !s.stale[i]) {
                s.value[i] = overrides.value[i];
                s.source[i] = OVERRIDE;
            } else {
                s.value[i] = base;
                s.source[i] = f != null ? FILE : FALLBACK;
            }
        }
        return s;
    }

    private static int parse(String where, String key, String text, int min, int max) throws Refused {
        final int v;
        try {
            v = Integer.parseInt(text.trim());
        } catch (NumberFormatException x) {
            throw new Refused(where + ": " + key + " = \"" + text + "\" is not a whole number");
        }
        if (key.equals("lang") || key.equals("lang" + BASE)) {
            if (!languageOffered(v)) {
                throw new Refused(where + ": " + key + " = " + v + " is not a title language");
            }
        } else if (v < min || v > max) {
            throw new Refused(where + ": " + key + " = " + v + " is not in " + min + " to " + max);
        }
        return v;
    }

    int get(String key) {
        return value[index(key)];
    }

    String from(String key) {
        return source[index(key)];
    }

    // One line for logcat: every setting with where it came from.
    String describe() {
        final StringBuilder b = new StringBuilder("settings:");
        for (int i = 0; i < KEYS.length; ++i) {
            b.append(' ').append(KEYS[i]).append(' ').append(value[i]).append(" (")
                    .append(source[i]).append(')');
        }
        String sep = "; the new default replaced the player's value of";
        for (int i = 0; i < KEYS.length; ++i) {
            if (!stale[i]) continue;
            b.append(sep).append(' ').append(KEYS[i]);
            sep = ",";
        }
        return b.toString();
    }

    // --- The settings screen (SettingsScreen.java) ---------------------------------------------
    // The screen offers the packaged defaults' settings: resolution, 4:3, aim by motion with its
    // sensitivity (10-300 % in steps of 5) and inversion, the frame counter, the game's language;
    // sound is always on (audio 1). What it writes is a whole file: all eight keys, so no key
    // falls back to a constant behind the player's back.
    static final int SENS_MIN = 10, SENS_MAX = 300, SENS_STEP = 5;
    // The lever with 4:3 on (the top on the whole panel, its 2D draws at 1:1) and off.
    static final int LEVER_ASPECT = 24, LEVER_LETTERBOX = 0;

    // The resolution the screen shows: native 2 (2x) or 1 (Panel); -1 (only an extra gives it: the
    // native side's own default) is 2x; anything else is 1x (0, as app.cpp resolve_native reads it).
    int resolution() {
        final int n = get("native");
        return n < 0 ? 2 : (n == 1 || n == 2) ? n : 0;
    }

    // 4:3 is on when the lever has bit 3 (the top on the whole panel), or is the default (-1: 24).
    boolean aspect() {
        final int l = get("lever");
        return l < 0 || (l & 8) != 0;
    }

    // The sensitivity on the screen's scale: clamped to 10-300, snapped to steps of 5.
    int sensitivity() {
        final int v = Math.max(SENS_MIN, Math.min(SENS_MAX, get("gyrosens")));
        return Math.round(v / (float) SENS_STEP) * SENS_STEP;
    }

    // The screen's choices left to right: the resolution's segments 2x, Panel, 3DS (native 2, 1, 0).
    static final int[] RESOLUTIONS = {2, 1, 0};

    // The gamepad on a setting's row: left/right move a choice one place (dir -1, +1) and stop at
    // its ends; A moves it one place right and wraps.
    static int step(int index, int count, int dir, boolean wrap) {
        final int i = index + dir;
        if (wrap) return ((i % count) + count) % count;
        return Math.max(0, Math.min(count - 1, i));
    }

    static int resolutionIndex(int resolution) {
        for (int i = 0; i < RESOLUTIONS.length; ++i) {
            if (RESOLUTIONS[i] == resolution) return i;
        }
        return RESOLUTIONS.length - 1;  // resolution() is 0, 1 or 2; 1x is the last
    }

    // The sensitivity's bar: one step of SENS_STEP per press, held within SENS_MIN..SENS_MAX.
    static int sensStep(int sensitivity, int dir) {
        return Math.max(SENS_MIN, Math.min(SENS_MAX, sensitivity + dir * SENS_STEP));
    }

    // files/settings.properties as the screen writes it; resolve() reads it back to these values.
    static String fileText(int resolution, boolean aspect, boolean gyro, int sensitivity,
                           int invert, boolean counter, int language, boolean interpolate) {
        if (resolution < 0 || resolution > 2 || invert < 0 || invert > 3
                || !languageOffered(language)
                || sensitivity < SENS_MIN || sensitivity > SENS_MAX) {
            throw new IllegalArgumentException("a setting out of the screen's range");
        }
        return "# MSR's settings, written by the settings screen on the device\n"
               + "native=" + resolution + "\n"
               + "lever=" + (aspect ? LEVER_ASPECT : LEVER_LETTERBOX) + "\n"
               + "audio=1\n"
               + "gyro=" + (gyro ? 1 : 0) + "\n"
               + "gyrosens=" + sensitivity + "\n"
               + "gyroinvert=" + invert + "\n"
               + "counter=" + (counter ? 1 : 0) + "\n"
               + "lang=" + language + "\n"
               + "interpolate=" + (interpolate ? 1 : 0) + "\n";
    }

    // files/settings-override.properties as the screen writes it in a packaged APK: only the keys
    // whose value on the screen differs from the one the packaged defaults show (defaults: the
    // defaults file resolved without extras and overrides), each with that default as
    // key.builder. A key back at the default has no line (reset), and a stale override (the
    // default changed) is not carried on, since the screen then shows the default. Sound is not on
    // the screen and never overridden.
    static String overrideText(Settings defaults, int resolution, boolean aspect, boolean gyro,
                               int sensitivity, int invert, boolean counter, int language, boolean interpolate) {
        // Checks the ranges as fileText does.
        fileText(resolution, aspect, gyro, sensitivity, invert, counter, language, interpolate);
        final StringBuilder b = new StringBuilder(
                "# MSR's settings changed in the game; key" + BASE + " is the default it overrode\n");
        line(b, defaults, "native", resolution != defaults.resolution(), resolution);
        line(b, defaults, "lever", aspect != defaults.aspect(), aspect ? LEVER_ASPECT : LEVER_LETTERBOX);
        line(b, defaults, "gyro", gyro != (defaults.get("gyro") != 0), gyro ? 1 : 0);
        line(b, defaults, "gyrosens", sensitivity != defaults.sensitivity(), sensitivity);
        line(b, defaults, "gyroinvert", invert != (defaults.get("gyroinvert") & 3), invert);
        line(b, defaults, "counter", counter != (defaults.get("counter") != 0), counter ? 1 : 0);
        line(b, defaults, "lang", language != defaults.get("lang"), language);
        line(b, defaults, "interpolate", interpolate != (defaults.get("interpolate") != 0),
             interpolate ? 1 : 0);
        return b.toString();
    }

    private static void line(StringBuilder b, Settings defaults, String key, boolean changed, int v) {
        if (!changed) return;
        b.append(key).append('=').append(v).append('\n');
        b.append(key).append(BASE).append('=').append(defaults.get(key)).append('\n');
    }

    // Whether the code.elf unpacked into files/ is the one this APK carries: `stamp` is what the
    // last unpacking wrote (stampFor), the rest what is true now (the package's update time, the
    // unpacked file's size and CRC-32). A new APK version has a new update time, so it unpacks
    // again; a file cut short or changed does not match its stamp.
    static boolean unpackedCurrent(String stamp, long updateTime, long size, long crc) {
        return stamp != null && stamp.trim().equals(stampFor(updateTime, size, crc));
    }

    static String stampFor(long updateTime, long size, long crc) {
        return updateTime + " " + size + " " + crc;
    }
}
