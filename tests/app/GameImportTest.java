// Host test of app/src/dev/msr/app/GameImport.java: which files are ROMs, the stamp that makes an
// import count, import.cpp's result, the language and this port's words. With the argument "dump"
// it prints every refusal as "<lang>\t<kind>\t<line 1>\t<line 2>" for tests/app/run.sh, which
// compares them with tests/app/check-import-words.py's expected table. Last line "PASS game-import".
package dev.msr.app;

import java.util.Arrays;
import java.util.List;
import java.util.Locale;

public final class GameImportTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (ok) return;
        System.out.println("FAIL " + what);
        ++failures;
    }

    static final String[] KINDS = {"not_card", "cut_short", "no_game", "encrypted", "verif",
                                   "unreadable", "write", "stopped"};

    // Names and sizes of the other project's title that must not be carried over.
    private static final String[] FORBIDDEN = {"Ocarina", "OoT", "Rev 1", "USA", "Japan",
                                               "469812208", "475508672", "510 MB"};

    private static boolean forbidden(String s) {
        for (String f : FORBIDDEN) if (s.contains(f)) return true;
        return false;
    }

    public static void main(String[] args) {
        if (args.length == 1 && args[0].equals("dump")) {
            for (boolean de : new boolean[] {false, true})
                for (String k : KINDS) {
                    final String[] r = GameImport.refusal(k, "DETAIL", de);
                    System.out.println((de ? "de" : "en") + "\t" + k + "\t" + r[0] + "\t" + r[1]);
                }
            // The refusal screen's title, one per language.
            for (boolean de : new boolean[] {false, true})
                System.out.println((de ? "de" : "en") + "\trejected_title\t"
                                   + GameImport.refusalTitle("verif", de) + "\t");
            // The kinds titled as the ROM's refusal.
            System.out.println("-\trom_kinds\t" + String.join(" ", GameImport.ROM_KINDS) + "\t");
            return;
        }
        final List<String> roms = GameImport.roms(new String[] {"saves", "b.3DS", "a.cci",
                "notes.txt", "x.cia", ".hidden.cci", "c.cci.part", "states", "Z.CCI"});
        check(roms.equals(Arrays.asList("Z.CCI", "a.cci", "b.3DS")),
              "roms are .cci and .3ds in any case, no hidden or .part file, sorted: " + roms);
        check(GameImport.roms(null).isEmpty(), "an unreadable folder holds no ROM");

        final String stamp = GameImport.stampFor(703584926L, 7207984L, 123456789L);
        check(GameImport.romfsIfCurrent(stamp, 703584926L, 7207984L, 123456789L) == 703584926L,
              "the stamp of the files as they are counts");
        check(GameImport.romfsIfCurrent(stamp + "\n", 703584926L, 7207984L, 123456789L) > 0,
              "a trailing newline does not matter");
        check(GameImport.romfsIfCurrent(stamp, 703584925L, 7207984L, 123456789L) == -1,
              "a romfs.bin cut short does not count");
        check(GameImport.romfsIfCurrent(stamp, 703584926L, 7207984L, 1L) == -1,
              "a changed code.elf does not count");
        check(GameImport.romfsIfCurrent(null, 703584926L, 7207984L, 123456789L) == -1,
              "no stamp: no import");
        check(GameImport.romfsIfCurrent(GameImport.stampFor(0, 1, 1), 0, 1, 1) == -1,
              "an empty romfs.bin does not count");

        String[] p = GameImport.parse("ok\n703584926\n");
        check(p[0].equals("ok") && p[1].equals("703584926") && p[2].isEmpty(), "ok parsed");
        p = GameImport.parse("verif\n0\nRomFS merkle chain: 1 block(s)\nmismatch");
        check(p[0].equals("verif") && p[2].equals("RomFS merkle chain: 1 block(s)\nmismatch"),
              "the detail keeps its newlines");
        check(GameImport.parse(null)[0].equals("write") &&
                  GameImport.parse("")[0].equals("write"),
              "no result is a failure, not ok");

        // A ROM's refusal is titled as one; a write failure, a cancel or an unknown kind is not.
        for (String k : GameImport.ROM_KINDS)
            check(GameImport.refusalTitle(k, false).equals("This ROM can\u2019t be used")
                      && GameImport.refusalTitle(k, true).equals("Dieses ROM ist nicht nutzbar"),
                  "the title of a refusal of kind " + k);
        for (String k : new String[] {"write", "stopped", "ok", ""})
            check(GameImport.refusalTitle(k, false).equals(GameImport.text("title", false))
                      && GameImport.refusalTitle(k, true).equals(GameImport.text("title", true)),
                  "kind " + k + " keeps the import's title");
        check(GameImport.ROM_KINDS.equals(Arrays.asList("not_card", "cut_short", "no_game",
                                                        "encrypted", "verif", "unreadable")),
              "the ROM kinds are this port's romcore kinds");
        check(GameImport.german(Locale.GERMANY) && GameImport.german(new Locale("de", "AT"))
                  && !GameImport.german(Locale.US) && !GameImport.german(null),
              "German for any de locale only");
        check(GameImport.refusal("unreadable", "Permission denied", false)[1]
                  .equals("Permission denied"), "unreadable shows why");
        check(GameImport.refusal("something", "x", true)[0].startsWith("Der Import"),
              "an unknown kind is a failure in the player's language");
        check(GameImport.text("none", false).contains(GameImport.FOLDER)
                  && GameImport.text("none", true).contains(GameImport.FOLDER)
                  && GameImport.text("none", false).contains("Samus Returns")
                  && GameImport.text("none", false).contains("European")
                  && GameImport.text("none", true).contains("europäische"),
              "the empty folder names the folder and the European release");
        check(GameImport.text("choose", false).contains(GameImport.FOLDER)
                  && GameImport.text("choose", true).contains(GameImport.FOLDER),
              "the choice names the folder");
        check(GameImport.progress(123456789L, 703584926L, false).equals("123 of 703 MB")
                  && GameImport.progress(0, 703584926L, true).equals("0 von 703 MB"),
              "progress in MB");
        check(GameImport.done("game.cci", true).contains("game.cci")
                  && GameImport.done("game.cci", false).contains("delete"),
              "the end says the ROM may be deleted, by name");
        check(GameImport.FOLDER.equals("Samus-Returns"), "the import folder is Samus-Returns");
        check(GameImport.NEED_BYTES >= 703584926L + 7207984L,
              "the space check does not fit this image's romfs and code.elf");

        // No words or sizes of the other title may remain.
        boolean clean = !forbidden(GameImport.FOLDER) && !forbidden(GameImport.text("none", false))
                && !forbidden(GameImport.text("none", true));
        for (boolean de : new boolean[] {false, true}) {
            clean &= !forbidden(GameImport.refusalTitle("verif", de));
            for (String k : KINDS) {
                final String[] r = GameImport.refusal(k, "DETAIL", de);
                clean &= !forbidden(r[0]) && !forbidden(r[1]);
            }
            for (String key : new String[] {"title", "rejected", "none", "choose", "headers",
                                            "storage", "search", "cancel", "play"})
                clean &= !forbidden(GameImport.text(key, de));
            clean &= !forbidden(GameImport.importing("game.cci", de))
                    && !forbidden(GameImport.progress(0, 703584926L, de))
                    && !forbidden(GameImport.done("game.cci", de));
        }
        check(clean, "the words carry no name or size of the other title");

        System.out.println(failures == 0 ? "PASS game-import" : "FAIL game-import");
        if (failures != 0) System.exit(1);
    }
}
