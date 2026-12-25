// Host test of app/src/dev/msr/app/Settings.java: the value order extra > settings.properties >
// constant, the refusal of a bad value by name, and the stamp that decides whether the unpacked
// code.elf is current. Run by tests/app/run.sh; last line "PASS settings" or the first failure
// and exit 1.
package dev.msr.app;

import java.util.HashMap;
import java.util.Map;
import java.util.Properties;

public final class SettingsTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (ok) return;
        System.out.println("FAIL " + what);
        ++failures;
    }

    private static Properties props(String... kv) {
        final Properties p = new Properties();
        for (int i = 0; i < kv.length; i += 2) p.setProperty(kv[i], kv[i + 1]);
        return p;
    }

    private static String refusal(Map<String, Object> extras, Properties file) {
        try {
            Settings.resolve(extras, file);
            return null;
        } catch (Settings.Refused r) {
            return r.getMessage();
        }
    }

    public static void main(String[] args) throws Exception {
        // No extras, no file: today's constants (-1: the native side decides; native 1, the panel's size).
        Settings d = Settings.resolve(null, null);
        check(d.get("native") == 1 && d.get("lever") == -1 && d.get("audio") == 1
                  && d.get("gyro") == 1 && d.get("gyrosens") == 100 && d.get("gyroinvert") == 0
                  && d.get("counter") == 0 && d.get("interpolate") == 0, "the defaults are not today's constants");
        check(d.from("native").equals("default") && d.from("counter").equals("default"),
              "the defaults do not say default");

        // The file replaces the constant ...
        final Properties file = props("native", "1", "lever", "8", "audio", "0", "gyrosens", " 250 ");
        Settings f = Settings.resolve(new HashMap<>(), file);
        check(f.get("native") == 1 && f.from("native").equals("file"), "native 1 from the file");
        check(f.get("lever") == 8 && f.get("audio") == 0 && f.get("gyrosens") == 250,
              "lever, audio, gyrosens from the file (a value is trimmed)");
        check(f.get("gyro") == 1 && f.from("gyro").equals("default"), "gyro stays the constant");

        // ... and an extra replaces the file, for that key only.
        final Map<String, Object> extras = new HashMap<>();
        extras.put("native", 2);
        extras.put("audio", 1);
        extras.put("place", 3);  // an extra that is no setting is not Settings' business
        Settings e = Settings.resolve(extras, file);
        check(e.get("native") == 2 && e.from("native").equals("extra"), "the extra wins over the file");
        check(e.get("audio") == 1 && e.from("audio").equals("extra"), "audio: the extra wins");
        check(e.get("lever") == 8 && e.from("lever").equals("file"), "lever stays the file's");
        // The extras keep their old leniency: native 7 is passed on (the app reads it as 1x).
        extras.put("native", 7);
        check(Settings.resolve(extras, null).get("native") == 7, "an extra is not range-checked");
        // An extra of another type is refused by name.
        extras.put("lever", "8");
        final String badType = refusal(extras, null);
        check(badType != null && badType.contains("lever"), "a string extra for lever is refused by name");

        // A bad value in the file is refused by name, never defaulted - also under an extra.
        final String[][] bad = {{"native", "3"}, {"native", "two"}, {"native", ""}, {"lever", "-1"},
                                {"lever", "256"}, {"audio", "2"}, {"gyro", "yes"},
                                {"gyrosens", "0"}, {"gyrosens", "1001"}, {"gyrosens", "1.5"},
                                {"gyroinvert", "4"}, {"interpolate", "2"}, {"counter", "-1"}, {"counter", "0x1"},
                                {"lang", "-1"}, {"lang", "6"}, {"lang", "7"}, {"lang", "9"}};
        for (String[] b : bad) {
            final String why = refusal(null, props(b[0], b[1]));
            check(why != null && why.contains(b[0]), b[0] + " = \"" + b[1] + "\" is not refused by name");
            final Map<String, Object> over = new HashMap<>();
            over.put(b[0], 1);
            check(refusal(over, props(b[0], b[1])) != null,
                  b[0] + " = \"" + b[1] + "\" is accepted because an extra overrides it");
        }
        final String unknown = refusal(null, props("nativ", "1"));
        check(unknown != null && unknown.contains("nativ"), "an unknown key is not refused by name");
        // The edges that are good.
        check(refusal(null, props("native", "0", "lever", "0", "lever", "255", "gyrosens", "1",
                                  "gyroinvert", "3", "counter", "1", "lang", "8")) == null,
              "good edges refused");
        check(Settings.resolve(null, props("gyrosens", "1000")).get("gyrosens") == 1000, "1000 refused");

        // The unpacked code.elf is current only for the same update time, size and CRC.
        final String stamp = Settings.stampFor(1700000000000L, 123456L, 99L);
        check(Settings.unpackedCurrent(stamp, 1700000000000L, 123456L, 99L), "the stamp does not match itself");
        check(Settings.unpackedCurrent(stamp + "\n", 1700000000000L, 123456L, 99L), "a newline breaks the stamp");
        check(!Settings.unpackedCurrent(stamp, 1700000000001L, 123456L, 99L), "a new APK does not unpack again");
        check(!Settings.unpackedCurrent(stamp, 1700000000000L, 123455L, 99L), "a cut file is current");
        check(!Settings.unpackedCurrent(stamp, 1700000000000L, 123456L, 98L), "a changed file is current");
        check(!Settings.unpackedCurrent(null, 1700000000000L, 123456L, 99L), "no stamp is current");

        // The logcat line names every setting and where it came from.
        final String line = e.describe();
        check(line.contains("native 2 (extra)") && line.contains("lever 8 (file)") && line.contains("gyro 1 (default)"),
              "the settings line: " + line);

        // The settings screen: what a file means on the screen ...
        Settings dflt = Settings.resolve(null, null);
        check(dflt.resolution() == 1 && dflt.aspect() && dflt.sensitivity() == 100,
              "the defaults on the screen are Panel, 4:3 on, 100 %");
        check(Settings.resolve(null, props("native", "0", "lever", "0")).resolution() == 0
                  && !Settings.resolve(null, props("lever", "0")).aspect(),
              "native 0 is 3DS (1x), lever 0 is 4:3 off");
        check(Settings.resolve(null, props("native", "1", "lever", "8")).resolution() == 1
                  && Settings.resolve(null, props("lever", "8")).aspect()
                  && !Settings.resolve(null, props("lever", "16")).aspect(),
              "native 1 is Panel; a lever with bit 3 is 4:3, without it not");
        check(Settings.resolve(null, props("gyrosens", "1")).sensitivity() == 10
                  && Settings.resolve(null, props("gyrosens", "1000")).sensitivity() == 300
                  && Settings.resolve(null, props("gyrosens", "103")).sensitivity() == 105,
              "the CLI's 1-1000 is clamped to 10-300 and snapped to steps of 5");
        // ... and what it writes: all nine keys, read back to the same values, sound on.
        for (int res = 0; res <= 2; ++res)
            for (int inv = 0; inv <= 3; ++inv)
                for (boolean flag : new boolean[] {false, true}) {
                    final Properties w = new Properties();
                    w.load(new java.io.StringReader(
                            Settings.fileText(res, flag, !flag, 10 + 5 * inv, inv, flag, res + inv, !flag)));
                    check(w.stringPropertyNames().size() == 9, "the screen writes all nine keys");
                    final Settings back = Settings.resolve(null, w);
                    check(back.resolution() == res && back.aspect() == flag
                              && (back.get("gyro") != 0) == !flag
                              && back.sensitivity() == 10 + 5 * inv && back.get("gyroinvert") == inv
                              && (back.get("interpolate") != 0) == !flag
                              && (back.get("counter") != 0) == flag && back.get("audio") == 1
                              && back.get("lang") == res + inv && back.from("native").equals("file"),
                          "the screen's file reads back to its values (" + res + ", " + inv + ")");
                }
        {
            final Properties w = new Properties();
            w.load(new java.io.StringReader(
                    Settings.fileText(2, true, true, 100, 0, false, 8, false)));
            final Settings back = Settings.resolve(null, w);
            check(back.get("lang") == 8 && back.from("lang").equals("file"),
                  "the Dutch language value 8 is not written and read back");
            check(Settings.languageOffered(8) && !Settings.languageOffered(6)
                      && !Settings.languageOffered(7) && Settings.languageOffered(0)
                      && Settings.languageIndex(8) == 6 && Settings.LANGUAGES.length == 7,
                  "the title's language values are not 0-5 and 8");
        }
        boolean refused = false;
        try {
            Settings.fileText(0, true, true, 301, 0, false, 0, false);
        } catch (IllegalArgumentException x) {
            refused = true;
        }
        check(refused, "a sensitivity out of the screen's range is not written");
        for (int badLang : new int[] {6, 7, -1, 9}) {
            refused = false;
            try {
                Settings.fileText(0, true, true, 100, 0, false, badLang, false);
            } catch (IllegalArgumentException x) {
                refused = true;
            }
            check(refused, "language " + badLang + " out of the title's values is written");
        }
        // The language: the title's 1-5 and 8 are the guest's codes, 0 (or anything else) the
        // device's.
        check(Settings.languageCode(0, "de").equals("de") && Settings.languageCode(1, "de").equals("en")
                  && Settings.languageCode(2, "de").equals("fr")
                  && Settings.languageCode(3, "fr").equals("de")
                  && Settings.languageCode(4, "de").equals("it")
                  && Settings.languageCode(5, "").equals("es")
                  && Settings.languageCode(8, "de").equals("nl")
                  && Settings.languageCode(6, "it").equals("it")
                  && Settings.languageCode(7, "it").equals("it")
                  && Settings.languageCode(9, "it").equals("it"),
              "the language setting is not the guest's code");
        check(Settings.resolve(null, null).get("lang") == 0, "the language's default is not the device's");

        // The gamepad on the screen's rows: left/right stop at the ends, A wraps.
        check(Settings.step(0, 3, -1, false) == 0 && Settings.step(2, 3, 1, false) == 2
                  && Settings.step(1, 3, 1, false) == 2 && Settings.step(1, 3, -1, false) == 0,
              "left/right move one place and stop at the ends");
        check(Settings.step(2, 3, 1, true) == 0 && Settings.step(3, 4, 1, true) == 0
                  && Settings.step(0, 4, 1, true) == 1 && Settings.step(0, 2, -1, true) == 1,
              "A moves one place right and wraps");
        check(Settings.RESOLUTIONS[Settings.resolutionIndex(2)] == 2
                  && Settings.RESOLUTIONS[Settings.resolutionIndex(1)] == 1
                  && Settings.RESOLUTIONS[Settings.resolutionIndex(0)] == 0
                  && Settings.resolutionIndex(2) == 0 && Settings.resolutionIndex(0) == 2,
              "the resolution's segments are 2x, Panel, 3DS left to right");
        check(Settings.RESOLUTIONS[Settings.step(Settings.resolutionIndex(2), 3, 1, true)] == 1
                  && Settings.RESOLUTIONS[Settings.step(Settings.resolutionIndex(1), 3, 1, true)] == 0
                  && Settings.RESOLUTIONS[Settings.step(Settings.resolutionIndex(0), 3, 1, true)] == 2,
              "A steps the resolution 2x, Panel, 3DS, 2x as the old button did");
        check(Settings.sensStep(100, 1) == 105 && Settings.sensStep(100, -1) == 95
                  && Settings.sensStep(Settings.SENS_MAX, 1) == Settings.SENS_MAX
                  && Settings.sensStep(Settings.SENS_MIN, -1) == Settings.SENS_MIN,
              "the bar moves 5 % a press within 10-300");

        overrides();
        overrideEdges();
        if (failures != 0) System.exit(1);
        System.out.println("PASS settings");
    }

    private static java.io.InputStream text(String s) {
        return new java.io.ByteArrayInputStream(s.getBytes(java.nio.charset.StandardCharsets.UTF_8));
    }

    // A start of a packaged APK: the defaults file, the override file's text (null: none).
    private static Settings start(Map<String, Object> extras, Properties asset, String override,
                                  StringBuilder refused) throws Settings.Refused {
        return Settings.forStart(extras, true, asset, override == null ? null : text(override), refused);
    }

    // The settings screen's write in a packaged APK, from what it shows: the packaged defaults' defaults and
    // the current values, then one change.
    private static String screenWrite(Properties asset, String override, String change) throws Exception {
        final Settings defaults = Settings.resolve(null, asset);
        final Settings now = start(null, asset, override, new StringBuilder());
        int res = now.resolution(), sens = now.sensitivity(), inv = now.get("gyroinvert") & 3;
        boolean aspect = now.aspect(), gyro = now.get("gyro") != 0, counter = now.get("counter") != 0;
        int lang = now.get("lang");
        if (change.equals("lang")) lang = 3;
        if (change.equals("counter")) counter = !counter;
        if (change.equals("native1")) res = 1;
        if (change.equals("native2")) res = 2;
        if (change.equals("aspect")) aspect = !aspect;
        if (change.equals("sens+")) sens = Settings.sensStep(sens, 1);
        if (change.equals("sens-")) sens = Settings.sensStep(sens, -1);
        return Settings.overrideText(defaults, res, aspect, gyro, sens, inv, counter, lang,
                                     now.get("interpolate") != 0);
    }

    private static Properties keys(String text) throws Exception {
        final Properties p = new Properties();
        p.load(new java.io.StringReader(text));
        return p;
    }

    // The game's own overrides over the packaged defaults file.
    private static void overrides() throws Exception {
        final Properties asset = props("native", "2", "lever", "24", "counter", "0", "gyrosens", "100");
        StringBuilder refused = new StringBuilder();

        // The order: extra > override > defaults file > constant.
        final String ov = "counter=1\ncounter.builder=0\nnative=1\nnative.builder=2\n";
        Settings s = start(null, asset, ov, refused);
        check(s.get("counter") == 1 && s.from("counter").equals("override"), "the override wins over the file");
        check(s.get("native") == 1 && s.from("native").equals("override"), "native 1 from the override");
        check(s.get("lever") == 24 && s.from("lever").equals("file"), "lever stays the packaged defaults'");
        check(s.get("gyro") == 1 && s.from("gyro").equals("default"), "gyro stays the constant");
        final Map<String, Object> extras = new HashMap<>();
        extras.put("counter", 0);
        s = start(extras, asset, ov, refused);
        check(s.get("counter") == 0 && s.from("counter").equals("extra"), "the extra wins over the override");
        check(refused.length() == 0, "a good override is refused: " + refused);
        check(s.describe().contains("counter 0 (extra)") && s.describe().contains("native 1 (override)"),
              "the settings line names the override: " + s.describe());
        // An override over a key the defaults file leaves out: its default is the constant.
        s = start(null, props("native", "2"), "lever=0\nlever.builder=-1\n", refused);
        check(s.get("lever") == 0 && s.from("lever").equals("override"), "an override over the constant -1");

        // (a) A rebuild that changes another key keeps the player's value of this one.
        final Properties rebuiltOther = props("native", "0", "lever", "24", "counter", "0", "gyrosens", "100");
        s = start(null, rebuiltOther, "counter=1\ncounter.builder=0\n", refused);
        check(s.get("counter") == 1 && s.from("counter").equals("override"),
              "(a) the player's counter is lost when the defaults change only the resolution");
        check(s.get("native") == 0 && s.from("native").equals("file"), "(a) the packaged defaults' new resolution");
        // (b) A rebuild that sets the overridden key anew wins, and the line says so.
        s = start(null, rebuiltOther, ov, refused);
        check(s.get("native") == 0 && s.from("native").equals("file"),
              "(b) the packaged defaults' newer resolution does not win over the player's older one");
        check(s.get("counter") == 1 && s.from("counter").equals("override"), "(b) counter, untouched, stays");
        check(s.describe().contains("replaced the player's value of native")
                  && !s.describe().contains("of native,"), "(b) the line names the dropped key: " + s.describe());
        // ... also when the defaults file now names a key it left to the constant before.
        s = start(null, props("lever", "8"), "lever=0\nlever.builder=-1\n", refused);
        check(s.get("lever") == 8 && s.from("lever").equals("file"), "(b) a key the new defaults now set wins");
        // ... and the screen's next write leaves the dropped key out.
        final Properties after = keys(screenWrite(rebuiltOther, ov, "aspect"));
        check(after.getProperty("native") == null && after.getProperty("native.builder") == null,
              "(b) the screen carries a dropped override on: " + after);
        check("1".equals(after.getProperty("counter")) && "0".equals(after.getProperty("counter.builder"))
                  && "0".equals(after.getProperty("lever")) && "24".equals(after.getProperty("lever.builder")),
              "the screen's write keeps counter and adds lever: " + after);

        // The screen writes only what differs from the packaged defaults' values, and reads back to them.
        check(keys(screenWrite(asset, null, "none")).isEmpty(), "nothing changed, nothing written");
        final String one = screenWrite(asset, null, "counter");
        check(keys(one).size() == 2 && "1".equals(keys(one).getProperty("counter"))
                  && "0".equals(keys(one).getProperty("counter.builder")), "one change, one key: " + one);
        s = start(null, asset, one, refused);
        check(s.get("counter") == 1 && s.from("counter").equals("override") && s.from("native").equals("file"),
              "the screen's override reads back");
        final String lang = screenWrite(asset, null, "lang");
        check(keys(lang).size() == 2 && "3".equals(keys(lang).getProperty("lang"))
                  && "0".equals(keys(lang).getProperty("lang.builder")), "the language's override: " + lang);
        // Reset: back to the packaged defaults' value removes the key.
        check(keys(screenWrite(asset, one, "counter")).isEmpty(), "a reset to the packaged defaults' value stays written");
        check(keys(screenWrite(asset, "native=1\nnative.builder=2\n", "native2")).isEmpty(),
              "the resolution back to the packaged defaults' 2x stays written");
        // The sensitivity on the screen's scale: back to the snapped default value is a reset.
        final Properties odd = props("gyrosens", "7");
        final String up = screenWrite(odd, null, "sens+");
        check("15".equals(keys(up).getProperty("gyrosens")) && "7".equals(keys(up).getProperty("gyrosens.builder")),
              "the sensitivity's override records the packaged defaults' 7: " + up);
        check(keys(screenWrite(odd, up, "sens-")).isEmpty(), "the sensitivity back to 10 % stays written");
        // Every row changed from the constants: eight keys, each reads back to the screen's value.
        final String all = Settings.overrideText(Settings.resolve(null, null), 0, false, false, 300, 3, true, 4, true);
        check(keys(all).size() == 16, "every changed row is not written: " + all);
        s = Settings.forStart(null, true, null, text(all), refused);
        check(s.resolution() == 0 && !s.aspect() && s.get("gyro") == 0 && s.sensitivity() == 300
                  && s.get("gyroinvert") == 3 && s.get("counter") == 1 && s.get("audio") == 1
                  && s.get("lang") == 4 && s.get("interpolate") == 1
                  && s.from("audio").equals("default") && s.from("gyroinvert").equals("override"),
              "the screen's full override does not read back: " + s.describe());

        // A malformed override is refused by name; the start goes on with the packaged defaults' values.
        final String[][] bad = {{"nativ=1\nnativ.builder=2\n", "nativ"}, {"counter=1\n", "counter.builder"},
                                {"counter.builder=0\n", "counter"}, {"counter=2\ncounter.builder=0\n", "counter"},
                                {"counter=one\ncounter.builder=0\n", "counter"},
                                {"counter=1\ncounter.builder=-2\n", "counter.builder"},
                                {"native=1\nnative.builder=3\n", "native.builder"},
                                {"lever=1\nlever.builder=-2\n", "lever.builder"},
                                {"counter=\\u00g1\n", "cannot be read"}};
        for (String[] b : bad) {
            refused = new StringBuilder();
            s = start(null, asset, b[0], refused);
            check(refused.toString().contains(Settings.OVERRIDE_FILE) && refused.toString().contains(b[1]),
                  "\"" + b[0].replace('\n', ' ') + "\" is not refused by name: " + refused);
            check(s.get("counter") == 0 && s.from("counter").equals("file") && s.get("native") == 2
                      && s.from("native").equals("file"),
                  "a refused override does not leave the packaged defaults' values: " + s.describe());
        }
        // A bad defaults file still stops the start, whatever the override says.
        boolean stopped = false;
        try {
            start(null, props("counter", "5"), "counter=1\ncounter.builder=0\n", new StringBuilder());
        } catch (Settings.Refused r) {
            stopped = r.getMessage().contains("settings.properties: counter");
        }
        check(stopped, "a bad defaults file is not refused under an override");

        // The shell (no assets/settings.properties) is unchanged: its own file, no override read,
        // even when one is there and even when it is malformed.
        refused = new StringBuilder();
        final Properties shell = props("counter", "0", "native", "1");
        s = Settings.forStart(null, false, shell, text("counter=1\ncounter.builder=0\n"), refused);
        check(s.get("counter") == 0 && s.from("counter").equals("file") && s.get("native") == 1,
              "the shell reads an override");
        s = Settings.forStart(null, false, null, text("x=1\n"), refused);
        check(refused.length() == 0 && s.from("counter").equals("default"), "the shell refuses an override");
    }

    // Edges of the per-key rule and of the override's ranges.
    private static void overrideEdges() throws Exception {
        StringBuilder refused = new StringBuilder();
        // A rebuild that removes a key the defaults had set (150) falls back to the constant (100):
        // that changes the default the override recorded, so the packaged defaults' newer choice wins.
        Settings s = start(null, props("native", "2"), "gyrosens=200\ngyrosens.builder=150\n", refused);
        check(s.get("gyrosens") == 100 && s.from("gyrosens").equals("default"),
              "a key removed from the defaults file keeps the override: " + s.describe());
        check(s.describe().contains("replaced the player's value of gyrosens"),
              "the line does not name the key the removal dropped: " + s.describe());
        // ... while a removed key whose value was the constant keeps the player's value.
        s = start(null, props("native", "2"), "counter=1\ncounter.builder=0\n", refused);
        check(s.get("counter") == 1 && s.from("counter").equals("override"),
              "a removal that leaves the default as it was drops the override: " + s.describe());
        check(refused.length() == 0, "a good override is refused: " + refused);

        // An override value outside the file's range is refused by name, also the constant -1
        // (the native side's choice) that only a default may carry; unknown names, also a doubled
        // suffix, refuse the whole file. The defaults values stay in every case.
        final Properties asset = props("native", "2", "gyrosens", "100");
        final String[][] bad = {{"native=-1\nnative.builder=2\n", "native"},
                                {"lever=-1\nlever.builder=-1\n", "lever"},
                                {"lang=6\nlang.builder=0\n", "lang"},
                                {"lang=8\nlang.builder=9\n", "lang.builder"},
                                {"gyrosens=0\ngyrosens.builder=100\n", "gyrosens"},
                                {"gyrosens=1001\ngyrosens.builder=100\n", "gyrosens"},
                                {"counter=1\ncounter.builder=0\nlevr=0\n", "levr"},
                                {"counter=1\ncounter.builder=0\ncounter.builder.builder=0\n",
                                 "counter.builder.builder"}};
        for (String[] b : bad) {
            refused = new StringBuilder();
            s = start(null, asset, b[0], refused);
            check(refused.toString().contains(Settings.OVERRIDE_FILE) && refused.toString().contains(b[1]),
                  "\"" + b[0].replace('\n', ' ') + "\" is not refused by name: " + refused);
            check(s.get("native") == 2 && s.from("native").equals("file") && s.get("gyrosens") == 100
                      && s.get("counter") == 0 && s.from("counter").equals("default")
                      && s.get("lever") == -1 && s.from("lever").equals("default"),
                  "a refused override changes a setting: " + s.describe());
        }

        // A file written while native's built-in default was -1 (2x): a resolution chosen then
        // stays, one never chosen is the new default, the panels' size.
        for (int chosen : new int[] {0, 1}) {
            refused = new StringBuilder();
            s = start(null, props("lever", "24"), "native=" + chosen + "\nnative.builder=-1\n", refused);
            check(refused.length() == 0 && s.get("native") == chosen && s.from("native").equals("override"),
                  "a resolution chosen under the old default is lost: " + refused + s.describe());
        }
        s = start(null, props("lever", "24"), "counter=1\ncounter.builder=0\n", new StringBuilder());
        check(s.get("native") == 1 && s.from("native").equals("default"),
              "no resolution chosen is not the panels' size: " + s.describe());
        // ... a defaults file that sets the key is newer than that choice.
        s = start(null, asset, "native=0\nnative.builder=-1\n", new StringBuilder());
        check(s.get("native") == 2 && s.from("native").equals("file"),
              "the defaults file's resolution does not win: " + s.describe());
        // 2x chosen now is written and read back.
        final String twice = screenWrite(props("lever", "24"), null, "native2");
        check("2".equals(keys(twice).getProperty("native"))
                  && "1".equals(keys(twice).getProperty("native.builder")), "2x chosen: " + twice);
        // The shell's own file, written before, keeps its 2x.
        check(Settings.resolve(null, props("native", "2")).get("native") == 2, "the shell's 2x is lost");
    }
}
