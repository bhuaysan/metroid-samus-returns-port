// Which run a start asks for, without Android classes, so tests/app/StartTest.java runs it on the
// host JVM. Main.java applies it in startRun; app/jni/app.cpp runs the synthetic program when
// the image is empty.
package dev.msr.app;

final class Start {
    private Start() {
    }

    // The run a start takes: the synthetic program, an imported game, the import screen, or a
    // developer's image (image or romfs extra).
    static final int SYNTHETIC = 0, IMPORTED = 1, IMPORT_SCREEN = 2, DEVELOPER = 3;
    private static final int REFUSED = -1;

    // The decision's kind, or the refusal by name when synthetic is combined with image or romfs.
    static final class Decision {
        final int kind;
        final String refused;

        private Decision(int kind, String refused) {
            this.kind = kind;
            this.refused = refused;
        }

        boolean refused() {
            return refused != null;
        }
    }

    // The run for the extras synthetic (--ez synthetic true), image and romfs and whether
    // files/game/ holds a current import. A synthetic run needs no storage access or shared
    // folder and is refused with image or romfs; image or romfs alone is a developer run.
    static Decision decide(boolean synthetic, String image, String romfs, boolean imported) {
        final boolean hasImage = image != null && !image.isEmpty();
        final boolean hasRomfs = romfs != null && !romfs.isEmpty();
        if (synthetic) {
            if (hasImage || hasRomfs) {
                return new Decision(REFUSED, "synthetic cannot be combined with "
                        + (hasImage && hasRomfs ? "image or romfs" : hasImage ? "image" : "romfs"));
            }
            return new Decision(SYNTHETIC, null);
        }
        if (hasImage || hasRomfs) return new Decision(DEVELOPER, null);
        return new Decision(imported ? IMPORTED : IMPORT_SCREEN, null);
    }
}
