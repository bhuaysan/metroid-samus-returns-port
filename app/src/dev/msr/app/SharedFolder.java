// The player's folder in shared storage: the ROM, saves/, states/ and logs/ live in
// <storage root>/Samus-Returns. Without android.*, so tests/app/SharedFolderTest.java runs the
// rule on the host; Main.java calls it before it touches the folder, and the native side checks
// the save, states and logs directories are real directories without following a symlink
// (app/jni/shared_save.h).
//
// The rule: <root>/Samus-Returns is made when missing and must be a real directory, never a file
// or a symlink; a refusal names its path, touches nothing and stops the start.
package dev.msr.app;

import java.io.File;
import java.nio.file.Files;
import java.nio.file.Path;

public final class SharedFolder {
    private SharedFolder() {
    }

    /** The folder's name under the shared storage's root. */
    public static final String NAME = "Samus-Returns";
    /** The saves, states and logs paths relative to the shared storage's root. */
    public static final String SAVES = NAME + "/saves";
    public static final String STATES = NAME + "/states";
    public static final String LOGS = NAME + "/logs";

    /** What settle(File) found or did. */
    public enum Outcome {
        CURRENT,  // the folder is already a real directory
        MADE,     // the folder was made now
        REFUSED   // a file or a symlink is in its place, or it could not be made
    }

    /** Makes or checks <root>/Samus-Returns; a symlink or a file there is refused, untouched. */
    public static Outcome settle(File root) {
        if (root == null) return Outcome.REFUSED;
        final File folder = new File(root, NAME);
        final Path path = folder.toPath();
        if (Files.isSymbolicLink(path)) return Outcome.REFUSED;
        if (folder.isDirectory()) return Outcome.CURRENT;
        if (folder.exists()) return Outcome.REFUSED;
        return folder.mkdirs() || folder.isDirectory() ? Outcome.MADE : Outcome.REFUSED;
    }

    /** The refusal for REFUSED, naming the folder's path; null for the other outcomes. */
    public static String refusal(Outcome o, File root, boolean de) {
        if (o != Outcome.REFUSED || root == null) return null;
        final String path = new File(root, NAME).getPath();
        return de ? "Der Ordner " + path + " kann nicht verwendet werden: An seiner Stelle steht "
                    + "eine Datei oder ein symbolischer Verweis. Entferne oder benenne ihn um und "
                    + "starte erneut."
                  : "The folder " + path + " cannot be used: a file or a symlink is in its place. "
                    + "Remove or rename it, then start again.";
    }
}
