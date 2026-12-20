// Host test of app/src/dev/msr/app/Start.java: which run the shell starts from the synthetic,
// image and romfs extras and whether files/game/ holds an import. Run by tests/app/run.sh; last
// line "PASS start" or the failures and exit 1.
package dev.msr.app;

public final class StartTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (ok) return;
        System.out.println("FAIL " + what);
        ++failures;
    }

    private static boolean is(Start.Decision d, int kind) {
        return !d.refused() && d.kind == kind;
    }

    private static boolean refuses(Start.Decision d, String... names) {
        if (!d.refused()) return false;
        for (String n : names) if (!d.refused.contains(n)) return false;
        return true;
    }

    public static void main(String[] args) {
        check(is(Start.decide(false, "", "", false), Start.IMPORT_SCREEN),
              "no extras with nothing imported is not the import screen");
        check(is(Start.decide(false, "", "", true), Start.IMPORTED),
              "no extras with a game imported is not the imported game");

        check(is(Start.decide(true, "", "", false), Start.SYNTHETIC),
              "synthetic with nothing imported is not the synthetic run");
        check(is(Start.decide(true, "", "", true), Start.SYNTHETIC),
              "synthetic with a game imported is not the synthetic run");
        check(refuses(Start.decide(true, "code.elf", "", true), "synthetic", "image"),
              "synthetic with image is not refused by name");
        check(refuses(Start.decide(true, "", "romfs.bin:0:1", true), "synthetic", "romfs"),
              "synthetic with romfs is not refused by name");
        check(refuses(Start.decide(true, "code.elf", "romfs.bin:0:1", true), "synthetic",
                      "image", "romfs"),
              "synthetic with image and romfs is not refused by name");
        check(is(Start.decide(false, "code.elf", "romfs.bin:0:1", true), Start.DEVELOPER),
              "image and romfs are not the developer run");
        check(is(Start.decide(false, "code.elf", "", true), Start.DEVELOPER),
              "image alone is not the developer run");
        check(is(Start.decide(false, "", "romfs.bin:0:1", true), Start.DEVELOPER),
              "romfs alone is not the developer run");

        if (failures != 0) {
            System.out.println("FAIL start: " + failures);
            System.exit(1);
        }
        System.out.println("PASS start");
    }
}
