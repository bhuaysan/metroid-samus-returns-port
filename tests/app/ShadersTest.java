// Host test of app/src/dev/msr/app/Shaders.java: which phases
// show the screen (a matching stamp shows none), shaders.cpp's result parsed, the bar's per mille
// and every word in English and German. Last line "PASS shaders".
package dev.msr.app;

public final class ShadersTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (ok) return;
        System.out.println("FAIL " + what);
        ++failures;
    }

    public static void main(String[] args) {
        // The phases are shader_prep.h's Phase.
        check(Shaders.IDLE == 0 && Shaders.CHECK == 1 && Shaders.LIST == 2 && Shaders.LINK == 3
              && Shaders.DONE == 4, "the phases are not shader_prep.h's");
        check(!Shaders.screen(Shaders.IDLE) && !Shaders.screen(Shaders.CHECK)
              && !Shaders.screen(Shaders.DONE), "a screen while checking the stamp or after");
        check(Shaders.screen(Shaders.LIST) && Shaders.screen(Shaders.LINK),
              "no screen while the list is made or linked");
        String[] r = Shaders.parse("complete\n");
        check(r[0].equals("complete") && r[1].isEmpty(), "complete");
        r = Shaders.parse("incomplete\n36 of 36 ran, 0 failed, 449 materials undecoded");
        check(r[0].equals("incomplete") && r[1].startsWith("36 of 36"), "incomplete");
        r = Shaders.parse(null);
        check(r[0].equals("failed"), "no result is a failure");
        r = Shaders.parse("");
        check(r[0].equals("failed"), "an empty result is a failure");
        check(Shaders.permille(0, 0) == 0 && Shaders.permille(5, 0) == 0, "no total: 0");
        check(Shaders.permille(518, 1036) == 500 && Shaders.permille(1036, 1036) == 1000
              && Shaders.permille(2000, 1036) == 1000, "per mille");
        check(Shaders.progress(412, 1036, false).equals("412 of 1036 shaders"), "progress en");
        check(Shaders.progress(412, 1036, true).equals("412 von 1036 Shadern"), "progress de");
        for (boolean de : new boolean[] {false, true}) {
            for (String k : new String[] {"title", "body", "packed", "list"}) {
                final String t = Shaders.text(k, de);
                check(t != null && !t.isEmpty(), k + " empty");
            }
            check(!Shaders.text("title", de).equals(Shaders.text("title", !de)), "same words");
        }
        boolean threw = false;
        try {
            Shaders.text("nope", false);
        } catch (IllegalArgumentException x) {
            threw = true;
        }
        check(threw, "an unknown key was answered");
        if (failures > 0) System.exit(1);
        System.out.println("PASS shaders");
    }
}
