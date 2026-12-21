// What the import screen says and decides, without Android classes, so
// tests/app/GameImportTest.java runs it on the host. Main.java shows it; app/jni/import.cpp runs
// romcore::import_romfs.
package dev.msr.app;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;

final class GameImport {
    private GameImport() {
    }

    // The folder the player puts the ROM in, under the shared storage's root; the saves, states
    // and logs live there too.
    static final String FOLDER = SharedFolder.NAME;

    // Measured on this port's image (build/import): romfs.bin is 703584926 bytes and code.elf is
    // 7207984 bytes; with a 25 MB margin for the .part files and rounding that is 736 MB.
    // ASSUMPTION: an import writes no more than 25 MB beyond those two files; flips if an import
    // fails for space while 736 MB is free.
    static final long NEED_BYTES = 736L * 1000 * 1000;

    // The ROM files among the folder's names: .cci or .3ds in any case, sorted by name.
    static List<String> roms(String[] names) {
        final List<String> out = new ArrayList<>();
        if (names == null) return out;
        for (String n : names) {
            final String l = n.toLowerCase(Locale.ROOT);
            if ((l.endsWith(".cci") || l.endsWith(".3ds")) && !n.startsWith(".")) out.add(n);
        }
        Collections.sort(out);
        return out;
    }

    // The stamp in files/game/ that makes the import count: written last, after romfs.bin and
    // code.elf are whole (import_romfs syncs and renames them). It holds romfs.bin's size and
    // code.elf's size and CRC-32, so a file cut short or replaced does not count.
    static String stampFor(long romfsSize, long elfSize, long elfCrc) {
        return "import 1 romfs " + romfsSize + " elf " + elfSize + " " + elfCrc;
    }

    // romfs.bin's size when the stamp describes the files as they are, else -1 (no import).
    static long romfsIfCurrent(String stamp, long romfsSize, long elfSize, long elfCrc) {
        if (stamp == null || romfsSize <= 0) return -1;
        return stamp.trim().equals(stampFor(romfsSize, elfSize, elfCrc)) ? romfsSize : -1;
    }

    // import.cpp's result, "<kind>\n<romfs size>\n<detail>": {kind, size, detail}.
    static String[] parse(String result) {
        if (result == null || result.isEmpty()) return new String[] {"write", "0", ""};
        final String[] p = result.split("\n", 3);
        return new String[] {p.length > 0 ? p[0] : "write", p.length > 1 ? p[1] : "0",
                             p.length > 2 ? p[2] : ""};
    }

    static boolean german(Locale l) {
        return l != null && "de".equals(l.getLanguage());
    }

    // The two lines for a refusal of `kind` (romcore::kind_name); detail is romtool's words, shown
    // only for an unreadable file and an unknown failure.
    static String[] refusal(String kind, String detail, boolean de) {
        switch (kind) {
            case "not_card":
                return de ? new String[] {"Das ist kein 3DS-Kartenabbild.",
                        "Wähle eine entschlüsselte .cci oder .3ds. Eine .cia oder .cxi geht nicht."}
                          : new String[] {"This is not a 3DS card image.",
                        "Choose a decrypted .cci or .3ds. A .cia or .cxi is not accepted."};
            case "cut_short":
                return de ? new String[] {"Die Datei ist unvollständig.",
                        "Sie endet zu früh. Kopiere sie neu oder lies deine Karte neu aus."}
                          : new String[] {"The file is incomplete.",
                        "It ends too early. Copy it again, or dump your card again."};
            case "no_game":
                return de ? new String[] {"Das Kartenabbild enthält kein Spiel.",
                        "Lies deine Karte neu aus."}
                          : new String[] {"The card image holds no game.", "Dump your card again."};
            case "encrypted":
                return de ? new String[] {"Es ist verschlüsselt.",
                        "Lies deine Karte entschlüsselt neu aus und lege die neue Datei in den "
                        + "Ordner."}
                          : new String[] {"It is encrypted.",
                        "Dump your card again as a decrypted image, then put the new file in "
                        + "the folder."};
            case "verif":
                return de ? new String[] {"Es ist beschädigt oder verändert.",
                        "Die Prüfsummen stimmen nicht. Lies deine Karte neu aus."}
                          : new String[] {"It is damaged or modified.",
                        "Its checksums do not match. Dump your card again."};
            case "unreadable":
                return de ? new String[] {"Die Datei lässt sich nicht lesen.", detail}
                          : new String[] {"The file cannot be read.", detail};
            case "write":
                return de ? new String[] {"Das Spiel ließ sich nicht speichern.",
                        "Das Gerät braucht etwa " + NEED_BYTES / 1000000 + " MB frei. Schaffe "
                        + "Platz und versuche es erneut."}
                          : new String[] {"The game could not be stored.",
                        "The device needs about " + NEED_BYTES / 1000000 + " MB free. Free some "
                        + "space, then try again."};
            case "stopped":
                return de ? new String[] {"Der Import wurde abgebrochen.", ""}
                          : new String[] {"The import was cancelled.", ""};
            default:
                return de ? new String[] {"Der Import ist fehlgeschlagen.", kind + ": " + detail}
                          : new String[] {"The import failed.", kind + ": " + detail};
        }
    }

    // The kinds that are the ROM's fault: their screen's title is the refusal's. A failed write, a
    // cancel or an unknown failure is not the ROM's fault and keeps the import's title.
    static final List<String> ROM_KINDS = Collections.unmodifiableList(java.util.Arrays.asList(
            "not_card", "cut_short", "no_game", "encrypted", "verif", "unreadable"));

    static String refusalTitle(String kind, boolean de) {
        return text(ROM_KINDS.contains(kind) ? "rejected" : "title", de);
    }

    // The screen's other words, by key.
    static String text(String key, boolean de) {
        switch (key) {
            case "title": return de ? "Spiel importieren" : "Import the game";
            case "rejected": return de ? "Dieses ROM ist nicht nutzbar" : "This ROM can’t be used";
            case "none":
                return de ? "Lege dein entschlüsseltes ROM von Metroid: Samus Returns "
                            + "(europäische Version) als .cci oder .3ds in den Ordner " + FOLDER
                            + " auf diesem Gerät und tippe dann auf Erneut suchen. Eine .cia oder "
                            + ".cxi wird nicht genommen."
                          : "Put your decrypted ROM of Metroid: Samus Returns (European version) "
                            + "as a .cci or .3ds into the folder " + FOLDER
                            + " on this device, then tap Search again. A .cia or .cxi is not "
                            + "taken.";
            case "choose":
                return de ? "In " + FOLDER + " liegen mehrere ROMs. Welches soll importiert werden?"
                          : FOLDER + " holds several ROMs. Which one should be imported?";
            case "headers": return de ? "Prüfe die Kopfdaten …" : "Checking the headers …";
            case "storage":
                return de ? "Erlaube \"Zugriff auf alle Dateien\" für diese App, damit sie dein ROM "
                            + "in " + FOLDER + " lesen kann und deine Spielstände dort ablegt. "
                            + "Tippe hier, um die Einstellung zu öffnen."
                          : "Allow \"All files access\" for this app, so that it can read your ROM "
                            + "in " + FOLDER + " and keep your saves there. Tap here to open the "
                            + "setting.";
            case "search": return de ? "Erneut suchen" : "Search again";
            case "cancel": return de ? "Abbrechen" : "Cancel";
            case "play": return de ? "Spielen" : "Play";
            default: throw new IllegalArgumentException(key);
        }
    }

    static String importing(String name, boolean de) {
        return de ? name + " wird geprüft und kopiert." : "Checking and copying " + name + ".";
    }

    // Progress by bytes, in MB.
    static String progress(long done, long total, boolean de) {
        final long d = done / 1000000, t = total / 1000000;
        return de ? d + " von " + t + " MB" : d + " of " + t + " MB";
    }

    static String done(String name, boolean de) {
        return de ? "Das Spiel ist importiert. Du darfst " + name + " jetzt aus " + FOLDER
                    + " löschen: das Spiel braucht die Datei nicht mehr."
                  : "The game is imported. You may delete " + name + " from " + FOLDER
                    + " now: the game no longer needs it.";
    }
}
