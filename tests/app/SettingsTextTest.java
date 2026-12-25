// Host test of app/src/dev/msr/app/SettingsText.java: every word exists in both languages, the
// labels by value, and the title's language values including Dutch 8.
package dev.msr.app;

public final class SettingsTextTest {
    public static void main(String[] args) {
        int failures = 0;
        final String[] keys = {
            "resolution", "resolution_help", "aspect", "aspect_help", "gyro", "gyro_help",
            "sens", "invert", "inv_none", "inv_yaw", "inv_pitch", "inv_both", "counter",
            "counter_help", "interpolate", "interpolate_help", "language", "language_help", "lang_device", "lang_en", "lang_fr",
            "lang_de", "lang_it", "lang_es", "lang_nl", "title", "on", "off", "done",
            "next_start", "next_build", "builder_defaults", "not_saved"
        };
        for (String k : keys) {
            final String en = SettingsText.get(k, false), de = SettingsText.get(k, true);
            if (en.isEmpty() || de.isEmpty()) {
                System.out.println("FAIL empty word " + k);
                ++failures;
            }
        }
        // A packaged game's status line: its first sentence is the shell's.
        for (boolean de : new boolean[] {false, true}) {
            final String b = SettingsText.get("builder_defaults", de);
            if (!b.startsWith(SettingsText.get("next_start", de)) || b.contains("APK")) {
                System.out.println("FAIL builder_defaults (" + (de ? "de" : "en") + "): " + b);
                ++failures;
            }
        }
        if (!SettingsText.resolutionLabel(2).equals("2x") || !SettingsText.resolutionLabel(1).equals("Panel")
                || !SettingsText.resolutionLabel(0).equals("3DS")) {
            System.out.println("FAIL resolution labels are not 2x, Panel, 3DS");
            ++failures;
        }
        if (!SettingsText.invertLabel(1, false).equals("Left / right")
                || !SettingsText.invertLabel(2, true).equals("Oben / unten")) {
            System.out.println("FAIL invert labels by bit (1 yaw, 2 pitch)");
            ++failures;
        }
        final String[] enLabels = {"Device", "English", "French", "German", "Italian", "Spanish", "Dutch"};
        final String[] deLabels = {"Gerät", "Englisch", "Französisch", "Deutsch", "Italienisch",
                                   "Spanisch", "Niederländisch"};
        final int[] values = Settings.LANGUAGES;
        for (int i = 0; i < values.length; ++i) {
            if (!SettingsText.languageLabel(values[i], false).equals(enLabels[i])
                    || !SettingsText.languageLabel(values[i], true).equals(deLabels[i])) {
                System.out.println("FAIL language label " + values[i] + ": "
                                   + SettingsText.languageLabel(values[i], false) + " / "
                                   + SettingsText.languageLabel(values[i], true));
                ++failures;
            }
        }
        if (!SettingsText.languageLabel(6, false).equals("Device")
                || !SettingsText.languageLabel(8, false).equals("Dutch")
                || !SettingsText.languageLabel(8, true).equals("Niederländisch")) {
            System.out.println("FAIL the title's language values (including Dutch 8)");
            ++failures;
        }
        System.out.println(failures == 0 ? "PASS settings-text" : "FAIL settings-text");
        if (failures != 0) System.exit(1);
    }
}
