// The settings screen's words, English and German, without Android classes so
// tests/app/SettingsTextTest.java checks them on the host.
package dev.msr.app;

final class SettingsText {
    private SettingsText() {
    }

    static String get(String key, boolean de) {
        switch (key) {
            case "resolution": return de ? "Auflösung" : "Resolution";
            case "resolution_help":
                return de ? "2x am schärfsten, Panel passend zum Bildschirm, 3DS am schnellsten."
                          : "2x is the sharpest, Panel fits the screens, 3DS is the fastest.";
            case "aspect": return de ? "Seitenverhältnis 4:3" : "4:3 aspect ratio";
            case "aspect_help":
                return de ? "Füllt den oberen Bildschirm, ohne schwarze Balken."
                          : "Fills the top screen, no black bars.";
            case "gyro": return de ? "Zielen per Bewegung" : "Aim by motion";
            case "gyro_help": return de ? "Zum Zielen das Gerät neigen." : "Tilt the device to aim.";
            case "sens": return de ? "Empfindlichkeit" : "Sensitivity";
            case "invert": return de ? "Umkehren" : "Invert";
            case "inv_none": return de ? "Nein" : "None";
            case "inv_yaw": return de ? "Links / rechts" : "Left / right";
            case "inv_pitch": return de ? "Oben / unten" : "Up / down";
            case "inv_both": return de ? "Beides" : "Both";
            case "interpolate": return de ? "Zwischenbilder" : "Frame interpolation";
            case "interpolate_help":
                return de ? "Experimentell. 3DS-Auflösung empfohlen. Kann das Spiel verlangsamen."
                          : "Experimental. 3DS resolution recommended. May slow down the game.";
            case "counter": return de ? "Bildzähler" : "Frame counter";
            case "counter_help":
                return de ? "Den Bildzähler von Anfang an zeigen. R3 schaltet ihn um."
                          : "Show the frame counter from the start. R3 toggles it.";
            case "language": return de ? "Sprache des Spiels" : "Game language";
            case "language_help":
                return de ? "Die Sprache des Spiels. Das Menü im Spiel kann sie ebenfalls ändern."
                          : "The game's language. The in-game menu can change it too.";
            case "lang_device": return de ? "Gerät" : "Device";
            case "lang_en": return de ? "Englisch" : "English";
            case "lang_fr": return de ? "Französisch" : "French";
            case "lang_de": return de ? "Deutsch" : "German";
            case "lang_it": return de ? "Italienisch" : "Italian";
            case "lang_es": return de ? "Spanisch" : "Spanish";
            case "lang_nl": return de ? "Niederländisch" : "Dutch";
            // The screen's own words.
            case "title": return de ? "Einstellungen" : "Settings";
            case "on": return de ? "An" : "On";
            case "off": return de ? "Aus" : "Off";
            case "done": return de ? "Fertig" : "Done";
            case "next_start":
                return de ? "Änderungen gelten ab dem nächsten Start des Spiels."
                          : "Changes take effect the next time the game starts.";
            case "next_build":
                return de ? "Änderungen gelten ab dem nächsten Bau des Spiels."
                          : "Changes take effect the next time the game is built.";
            // A packaged game: the packaged defaults are its starting values.
            case "builder_defaults":
                return de ? "Änderungen gelten ab dem nächsten Start des Spiels. Sie bleiben bei "
                            + "einem neuen Bau, außer dieselbe Einstellung wird dort geändert."
                          : "Changes take effect the next time the game starts. They stay when the "
                            + "game is built again, unless the same setting is changed there.";
            case "not_saved":
                return de ? "Die Einstellungen ließen sich nicht speichern: "
                          : "The settings could not be saved: ";
            default: throw new IllegalArgumentException(key);
        }
    }

    // The resolution's three choices by app value (native 2, 1, 0): the labels, the same in both
    // languages.
    static String resolutionLabel(int resolution) {
        return resolution == 2 ? "2x" : resolution == 1 ? "Panel" : "3DS";
    }

    // gyroinvert 0-3: none, left/right (bit 0, yaw), up/down (bit 1, pitch), both.
    // language 0, 1-5 or 8 (Settings.languageOffered): the device's, English, French, German,
    // Italian, Spanish, Dutch.
    static String languageLabel(int language, boolean de) {
        switch (language) {
            case 1: return get("lang_en", de);
            case 2: return get("lang_fr", de);
            case 3: return get("lang_de", de);
            case 4: return get("lang_it", de);
            case 5: return get("lang_es", de);
            case 8: return get("lang_nl", de);
            default: return get("lang_device", de);
        }
    }

    static String invertLabel(int invert, boolean de) {
        final String[] k = {"inv_none", "inv_yaw", "inv_pitch", "inv_both"};
        return get(k[invert & 3], de);
    }
}
