// The look of the app's own screens on the RG DS (the settings screen): a plain light ground
// under see-through white panels, dark text, fir green as the accent, the gamepad's focus a
// ring. Colours and sizes only, without Android classes, so tests/app/LookTest.java checks the
// contrasts on the host; Ui.java builds the views from them. Sizes are dp, the RG DS lower
// panel's pixels (640x480 at 160 dpi, 1 dp = 1 px).
package dev.msr.app;

final class Look {
    private Look() {
    }

    // The plain ground under the panels.
    static final int GROUND = 0xFFC8CBD0;

    // Text.
    static final int TEXT = 0xFF1F242B;      // titles, labels
    static final int BODY = 0xFF38404A;      // sentences
    static final int DIM = 0xFF4A5460;       // help lines, sizes, counts
    static final int FAINT = 0xFF868E97;     // read-only (disabled) labels and help
    // The accent (fir green): a primary button's fill, a chosen segment, a switch that is on, the
    // bar; ACCENT_DARK for the focus ring and accent text (values) on the panels.
    static final int ACCENT = 0xFF3F7A4A;
    static final int ACCENT_DARK = 0xFF224E2B;
    static final int ON_ACCENT = 0xFFFFFFFF;
    // A refusal: its first line, the box's border and fill.
    static final int RED = 0xFF943A24;
    static final int RED_BORDER = 0x73E5866B;
    static final int RED_FILL = 0x14E5866B;
    // The panels over the ground (white, see-through) and the lines on them.
    static final int HEADER = 0x9EFFFFFF;    // .62
    static final int CARD = 0xADFFFFFF;      // .68
    static final int ROWS = 0x94FFFFFF;      // .58
    static final int FOOTER = 0xB8FFFFFF;    // .72
    static final int CONTROL = 0x99FFFFFF;   // .60: a secondary button, a switch's track when off
    static final int HEADER_LINE = 0x383F7A4A;   // under the header, over the footer (.22)
    static final int ROW_LINE = 0x121F242B;  // between the settings' rows
    static final int OUTLINE = 0x471F242B;   // a secondary button's border
    static final int ACCENT_EDGE = 0x523F7A4A;   // the card's border (.32)
    static final int ACCENT_TINT = 0x293F7A4A;   // a focused secondary button or row (.16)
    static final int ACCENT_CHIP = 0x0F3F7A4A;   // a folder's dashed box
    static final int TRACK = 0x1A1F242B;     // the bar's empty part (.10)
    static final int SWITCH_OFF_KNOB = 0xFF8D949C;
    static final int SWITCH_OFF_EDGE = 0xFF9AA2AB;
    // The icon in the header: the launcher placeholder's colours.
    static final int ICON_GROUND = 0xFF104850;
    static final int ICON_RING = 0xFFE6F0EB;

    // Sizes (dp; text sp).
    static final int HEADER_H = 44;
    static final int FOOTER_H = 64;
    static final int BUTTON_H = 48;   // a touch target of at least 44
    static final int RING = 3;        // the focus ring's width
    static final int RING_GAP = 2;    // the white gap between a button and its ring
    static final float TITLE_SP = 26, BODY_SP = 16, BUTTON_SP = 17, LABEL_SP = 16, SUB_SP = 15,
            HELP_SP = 13, HEADER_SP = 15, HEADER_TITLE_SP = 18, STATUS_SP = 13, PERCENT_SP = 40;

    // c with its alpha replaced by a (0..1).
    static int alpha(int c, double a) {
        return ((int) Math.round(a * 255) << 24) | (c & 0xFFFFFF);
    }

    // top over an opaque bottom (straight alpha).
    static int over(int top, int bottom) {
        final double a = (top >>> 24) / 255.0;
        int out = 0xFF000000;
        for (int s = 0; s <= 16; s += 8) {
            final double v = ((top >> s) & 255) * a + ((bottom >> s) & 255) * (1 - a);
            out |= ((int) Math.round(v) & 255) << s;
        }
        return out;
    }

    // WCAG 2 relative luminance and contrast ratio of two opaque colours.
    static double luminance(int c) {
        double l = 0;
        final double[] w = {0.0722, 0.7152, 0.2126};  // blue, green, red by shift 0, 8, 16
        for (int i = 0; i < 3; ++i) {
            final double v = ((c >> (8 * i)) & 255) / 255.0;
            l += w[i] * (v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4));
        }
        return l;
    }

    static double contrast(int a, int b) {
        final double la = luminance(a), lb = luminance(b);
        return (Math.max(la, lb) + 0.05) / (Math.min(la, lb) + 0.05);
    }
}
