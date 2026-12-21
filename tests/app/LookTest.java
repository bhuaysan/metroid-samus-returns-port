// Host test of app/src/dev/msr/app/Look.java (the device screens' look): every text colour stays
// readable (WCAG 2 contrast 4.5:1, the focus ring 3:1 as a non-text mark) on each plain-colour
// panel over the ground, white on the accent too. Read-only text (FAINT) is disabled text, which
// WCAG does not hold to a ratio; it is not checked.
// Usage: java dev.msr.app.LookTest. Last line "PASS look".
package dev.msr.app;

public final class LookTest {
    private static int failures;

    private static void atLeast(double ratio, double want, String what) {
        if (ratio >= want) return;
        System.out.printf("FAIL %s: %.2f:1, want %.1f:1%n", what, ratio, want);
        ++failures;
    }

    public static void main(String[] args) {
        final int ground = Look.GROUND;
        // The plain ground is light: dark text on it reads at all.
        atLeast(Look.contrast(ground, 0xFF000000), 7, "the ground against black");

        final int[] panels = {Look.HEADER, Look.CARD, Look.ROWS, Look.FOOTER};
        final String[] names = {"header", "card", "rows", "footer"};
        for (int i = 0; i < panels.length; ++i) {
            final int bg = Look.over(panels[i], ground);
            final String on = names[i] + " over the ground";
            atLeast(Look.contrast(Look.TEXT, bg), 4.5, "TEXT on the " + on);
            atLeast(Look.contrast(Look.BODY, bg), 4.5, "BODY on the " + on);
            atLeast(Look.contrast(Look.DIM, bg), 4.5, "DIM on the " + on);
            atLeast(Look.contrast(Look.ACCENT_DARK, bg), 4.5, "ACCENT_DARK on the " + on);
            // A focused row or secondary button: its tint under the same text.
            final int focused = Look.over(Look.ACCENT_TINT, bg);
            atLeast(Look.contrast(Look.TEXT, focused), 4.5, "TEXT on a focused row, " + on);
            atLeast(Look.contrast(Look.DIM, focused), 4.5, "DIM on a focused row, " + on);
            // The chosen segment (its tint) and the invert's arrows (ACCENT_DARK), also on a
            // focused row.
            for (int under : new int[] {bg, focused}) {
                final String where = (under == bg ? "" : "a focused row, ") + on;
                atLeast(Look.contrast(Look.ACCENT_DARK, Look.over(Look.alpha(Look.ACCENT, 0.10), under)), 4.5,
                        "a chosen segment's text, " + where);
            }
            // The refusal's box on the card.
            final int alert = Look.over(Look.RED_FILL, bg);
            atLeast(Look.contrast(Look.RED, alert), 4.5, "RED in the refusal's box, " + on);
            atLeast(Look.contrast(Look.BODY, alert), 4.5, "BODY in the refusal's box, " + on);
            // The ring against what is around it (the panel outside, the white gap inside).
            atLeast(Look.contrast(Look.ACCENT_DARK, bg), 3, "the focus ring against the " + on);
        }
        atLeast(Look.contrast(Look.ON_ACCENT, Look.ACCENT), 4.5, "a primary button's text on ACCENT");
        atLeast(Look.contrast(Look.ACCENT_DARK, 0xFFFFFFFF), 3, "the focus ring against its white gap");
        atLeast(Look.contrast(Look.ACCENT, Look.over(Look.TRACK, Look.over(Look.ROWS, ground))), 3,
                "the bar's filled part against its empty part");

        // The helpers themselves.
        if (Look.over(0x80FFFFFF, 0xFF000000) != 0xFF808080 || Look.over(0xFF123456, 0xFFABCDEF) != 0xFF123456
                || Look.alpha(0xFF3F7A4A, 0.16) != 0x293F7A4A) {
            System.out.println("FAIL over/alpha");
            ++failures;
        }
        if (Math.abs(Look.contrast(0xFF000000, 0xFFFFFFFF) - 21) > 1e-9) {
            System.out.println("FAIL black on white is not 21:1");
            ++failures;
        }
        System.out.println(failures == 0 ? "PASS look" : "FAIL look");
        if (failures != 0) System.exit(1);
    }
}
