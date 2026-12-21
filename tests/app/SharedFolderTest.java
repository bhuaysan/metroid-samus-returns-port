// Host test of app/src/dev/msr/app/SharedFolder.java: the shared folder Samus-Returns/ is made
// when missing and must be a real directory; a file or a symlink there is refused, named in both
// languages, and nothing is touched. Run under a fresh root per case (the argument). Last line
// "PASS shared-folder".
package dev.msr.app;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

public final class SharedFolderTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (ok) return;
        System.out.println("FAIL " + what);
        ++failures;
    }

    private static void write(File f, String text) throws IOException {
        f.getParentFile().mkdirs();
        Files.write(f.toPath(), text.getBytes(StandardCharsets.UTF_8));
    }

    private static String read(File f) throws IOException {
        return f.isFile() ? new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8) : null;
    }

    private static File root(File base, String name) {
        final File r = new File(base, name);
        check(r.mkdirs(), "the case's root " + r + " cannot be made");
        return r;
    }

    public static void main(String[] args) throws IOException {
        final File base = new File(args[0]);
        check(SharedFolder.NAME.equals("Samus-Returns"), "the folder name");
        check(SharedFolder.SAVES.equals("Samus-Returns/saves")
                  && SharedFolder.STATES.equals("Samus-Returns/states")
                  && SharedFolder.LOGS.equals("Samus-Returns/logs"),
              "the saves, states and logs paths are under Samus-Returns");
        check(GameImport.FOLDER.equals(SharedFolder.NAME), "the import's folder is the shared one");

        // Neither folder: made; a second start leaves it as it is.
        File r = root(base, "missing");
        check(SharedFolder.settle(r) == SharedFolder.Outcome.MADE, "missing: MADE");
        final File folder = new File(r, "Samus-Returns");
        check(folder.isDirectory(), "missing: the folder is not a directory");
        check(SharedFolder.settle(r) == SharedFolder.Outcome.CURRENT, "existing: CURRENT");
        check(SharedFolder.refusal(SharedFolder.Outcome.CURRENT, r, false) == null
                  && SharedFolder.refusal(SharedFolder.Outcome.MADE, r, true) == null
                  && SharedFolder.refusal(SharedFolder.Outcome.CURRENT, r, true) == null,
              "no refusal for CURRENT or MADE");

        // The folder already holds files: untouched.
        r = root(base, "with-files");
        write(new File(r, "Samus-Returns/game.cci"), "rom");
        check(SharedFolder.settle(r) == SharedFolder.Outcome.CURRENT
                  && "rom".equals(read(new File(r, "Samus-Returns/game.cci"))),
              "existing files are kept");

        // A file under the folder's name is refused, kept, and named in both languages.
        r = root(base, "file");
        write(new File(r, "Samus-Returns"), "a file");
        check(SharedFolder.settle(r) == SharedFolder.Outcome.REFUSED, "a file: REFUSED");
        check("a file".equals(read(new File(r, "Samus-Returns"))), "a file: kept");
        for (boolean de : new boolean[] {false, true}) {
            final String why = SharedFolder.refusal(SharedFolder.Outcome.REFUSED, r, de);
            check(why != null && why.contains(new File(r, "Samus-Returns").getPath()),
                  "a file: the refusal names the path (" + (de ? "de" : "en") + "): " + why);
        }
        check(!SharedFolder.refusal(SharedFolder.Outcome.REFUSED, r, true)
                    .equals(SharedFolder.refusal(SharedFolder.Outcome.REFUSED, r, false)),
              "the German refusal is German");

        // A symlink under the folder's name (to a directory or dangling) is refused, the target
        // untouched; nothing is deleted or replaced.
        r = root(base, "symlink");
        final File target = new File(r, "target");
        check(target.mkdirs(), "the symlink target cannot be made");
        write(new File(target, "game.cci"), "rom");
        Files.createSymbolicLink(new File(r, "Samus-Returns").toPath(), target.toPath());
        check(SharedFolder.settle(r) == SharedFolder.Outcome.REFUSED, "a symlink: REFUSED");
        check(Files.isSymbolicLink(new File(r, "Samus-Returns").toPath())
                  && "rom".equals(read(new File(target, "game.cci"))),
              "a symlink: the link and its target are kept");

        r = root(base, "dangling");
        Files.createSymbolicLink(new File(r, "Samus-Returns").toPath(), new File(r, "missing").toPath());
        check(SharedFolder.settle(r) == SharedFolder.Outcome.REFUSED, "a dangling symlink: REFUSED");
        check(Files.isSymbolicLink(new File(r, "Samus-Returns").toPath()),
              "a dangling symlink: the link is kept");

        // A missing parent is made with the folder, not refused.
        r = root(base, "nested");
        final File nested = new File(new File(r, "a/b"), ".");
        check(SharedFolder.settle(nested) == SharedFolder.Outcome.MADE,
              "a nested root is not accepted");
        check(new File(nested, "Samus-Returns").isDirectory(),
              "the folder is not under a nested root");

        System.out.println(failures == 0 ? "PASS shared-folder" : "FAIL shared-folder: " + failures);
        if (failures != 0) System.exit(1);
    }
}
