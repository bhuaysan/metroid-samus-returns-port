// The app: one activity on display 0 and a Presentation on the presentation display (display 2
// on the RG DS) each hold a SurfaceView; TOP_ON_PRESENTATION says which of them shows the 3DS top
// screen. Once both surfaces exist the native library (app/jni/app.cpp) takes them, starts the
// guest and renders its frames.
// Defaults from the APK: assets/settings.properties, when present, gives the defaults of the
// extras native, lever, audio, gyro, gyrosens, gyroinvert, counter, interpolate and lang below (Settings.java:
// extra > override > file > the constant named here; a bad value is refused by name, the run does
// not start).
// The shell's settings: without assets/settings.properties the defaults come from
// files/settings.properties, which SettingsScreen.java writes. With it, the screen writes the
// player's changes to files/settings-override.properties, over the packaged values.
// The imported game: the shell plays from files/game/ (romfs.bin, code.elf and the stamp
// GameImport.stampFor), which the import screen on the lower panel makes from the player's ROM in
// Samus-Returns/ (app/jni/import.cpp). The order: extras (image, romfs) > files/game/ > the import
// screen. The player's saves, states and logs live in shared storage, Samus-Returns/saves beside
// states and logs, after the "all files access" grant.
// The shaders: for a developer run asked with --ei shaders 1 with an image and a RomFS in files/,
// or before an imported game's run, the program list made from its RomFS is linked into
// files/shader-cache on four threads behind a screen (app/jni/shaders.cpp; Shaders.java); a stamp
// there (versionCode, GL_RENDERER, GL_VERSION) makes later starts skip it without a screen.
// Intent extras (am start ... --ei <name> <value>):
//   frames   the guest's --frames (default 600; an imported game has no limit, 0 or less)
//   interval the EGL swap interval, 1 vsync, 0 uncapped (default 1)
//   warmup   seconds before the measurement starts (default 0)
//   measure  seconds measured, then the guest is asked to stop; 0 measures nothing (default 0)
//   wait     the boundary's wait timeout in ms (default 1000, WAIT_MS)
//   depthcheck 1: before the guest starts, check the renderer's depth/stencil read-back on all
//            2^24 depths on this GPU and log the result (default 0)
//   profile  1: log the measured frames' time per stage (app/jni/app.cpp), and the
//            intervals over one refresh by cause and the sound over the window; 2: the same with
//            glFinish before each read-back and before the swaps; 4: as 1, and each second a
//            BLOCKED line, what the replay waited for (runtime/shared/blocked.h) (default 0)
//   audio    1: play the guest's audio through an AAudio stream, which then paces the guest
//            (app/jni/audio.cpp); 0: no sound, the guest unpaced (default 1)
//   audiohw  the audio ring's high-water mark in audio frames of 4.9 ms, 1-32 (default 8)
//   stretch  1: a guest below full speed is played slower at the same pitch, without gaps
//            (app/jni/stretch.h); 0: gaps, for comparison (default 1)
//   quiet    ms the app waits for the guest's next frame before it ends the run and the guest
//            (0 never; default 5000)
//   counter  1: R3's counter of new pictures a second (app/jni/counter.h) is shown from the start,
//            also in a measured run (--ei measure, --ei profile, --es input), where R3 otherwise
//            cannot show it; any other value: hidden at the start (default 0)
//   skip     which replayed frames are not presented (app/jni/app.cpp skip_present):
//            0 newest (not while a newer one is ready, at most 3 in a row), 4 only a frame whose
//            screens changed since the last present (and not while two newer ones are ready, at
//            most one new picture in a row); 1-3 are refused (default 4)
//   place    where the render thread and the guest run for the whole run (app.cpp run_nice,
//            run_cores), bits: 0 the nice value they inherit (-10; a wake raises it for 3 s) and
//            any core; 1 nice -16, the sink's AudioTrack thread's value; 2 the render thread alone
//            on core 3, the guest on cores 0-2; 3 both (default 3)
//   lever    the guest's experimental levers, one bit each, passed on as the guest's
//            --lever <mask> (runtime/hle/ipc.h kLever*); 0 passes nothing. A mask given is the
//            whole mask and replaces the default: the default is 24 = 8 (the top on the whole
//            panel) + 16 (the top's 2D draws back to 1:1, only with bit 8); --ei lever 8 is the
//            stretched HUD, --ei lever 0 the letterboxed top (default 24)
//   native   1: the screens rendered at the panels' own size, 640x384 and 640x480, and presented
//            1:1 (runtime/pica/replay/targets.h); 2: each at twice its 3DS size, 800x480 and
//            640x480, the top box-filtered to its 640x384 place (app/jni/blit.h); any other
//            value, 0 included: 1x (default 1: the panels' size, Settings.java)
//   gyro     1 aims by motion, the gyroscope's turn given to the game
//            (app/jni/motion.cpp); 0 off, the angles stay 0 (default 1)
//   gyrosens the turn given per turn of the device in percent, 1-1000; out of range: off for the
//            run, by name (default 100, as the device turns)
//   gyroinvert bit 0 turns yaw, bit 1 pitch the other way (default 0)
//   interpolate 1: estimate a midpoint between consecutive half-rate top images (default 0).
//   stop_frame the guest's --stop-at-frame: at that frame the guest stops as at a request the
//            port has not implemented ("guest: STOP forced at frame N (test)"), to try the end
//            screen and the end log in <files>/logs; 0 or less passes nothing (default 0)
//   pica_stop_frame the renderer's test hook: the first draw at or after that frame stops as one
//            the renderer cannot draw - in a player's build it is left out, told once and the
//            game plays on; in the developer build the run ends with "pica: STOP DRAWELEMENTS
//            (0x22F) forced by the test hook ..."; 0 or less: none
//   pipetest  1: the run does not read the pipeline cache, 2: nor the pipeline list (3 both)
//   shaders  1: link the program list before a developer run of an image and a RomFS in files/
//            (default 0)
// and (am start ... --ez <name> true):
//   synthetic true: run the synthetic program f_boundary_draw from the native-library directory,
//            with an empty image and RomFS, whether a game is imported or not; it needs no
//            storage access and no shared folder, and is refused together with image or romfs
//            (default false)
// and (am start ... --es <name> <value>), each a plain file or directory name in the app's
// private files directory, never a path (app/push-game.sh puts the files there):
//   image    the program the guest runs, e.g. code.elf (default: none). The synthetic program
//            f_boundary_draw in the native-library directory is reached with --ez synthetic
//            true, not with an empty image.
//   romfs    the guest's --romfs, <name>:<offset>:<size> (default: none)
//   vertex   the vertex program's path in the RomFS for --ei shaders 1 (default: none)
//   save     the guest's --save-dir (default save); a new name gives a run without save files.
//            An imported game without this extra keeps its saves in shared storage instead,
//            Samus-Returns/saves.
//   input    the guest's --input-script, e.g. walk.input (default: none, the buttons are the
//            player's). With a script the guest takes no input from the app.
//   fault    a start-up failure to force on the device: session (no replay
//            session) or spawn (posix_spawn fails); the run ends by name (default: none)
//   language the guest's --language, the language the game is asked for when it has it
//            (runtime/guest/title.h), e.g. de (default: settings' lang, one the packaged
//            defaults chose, 0 the system's, Locale.getDefault().getLanguage()). The in-game
//            menu's choice (app/jni/menu.h, files/settings.txt) wins over both (app.cpp)
//   state    the run starts from the savestate states/<state> (L3+R3 saves into states/quick),
//            with the save as it is in `save` (default: none, the run starts from the beginning).
//            An imported game keeps its states and logs beside its saves in shared storage.
package dev.msr.app;

import android.app.Activity;
import android.app.Presentation;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.hardware.display.DisplayManager;
import android.media.AudioManager;
import android.net.Uri;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.PowerManager;
import android.text.SpannableStringBuilder;
import android.text.style.ForegroundColorSpan;
import android.text.style.RelativeSizeSpan;
import android.text.style.TypefaceSpan;
import android.util.Log;
import android.view.Display;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.window.OnBackInvokedCallback;
import android.window.OnBackInvokedDispatcher;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Properties;
import java.util.concurrent.atomic.AtomicLong;
import java.util.zip.CRC32;

public final class Main extends Activity {
    private static final String TAG = "MSR";

    // Which display shows which 3DS screen. On the RG DS display 0 is the LOWER panel and
    // display 2 the UPPER one: the 3DS top screen goes to the presentation display (2) and the
    // bottom screen, the one with touch on a 3DS, to the activity's display (0).
    private static final boolean TOP_ON_PRESENTATION = true;

    // The boundary's wait timeout by default, ms (the "wait" extra).
    private static final int WAIT_MS = 1000;

    // The skip rule by default (the "skip" extra; app/jni/app.cpp skip_present): 4, only a frame
    // whose screens changed is presented.
    private static final int SKIP = 4;
    // The threads' placement unless --ei place says otherwise (app.cpp Place): both levers.
    private static final int PLACE = 3;

    static {
        System.loadLibrary("msr");
    }

    // start() returns the run's number (0: none), and the calls below take it, so an activity
    // that a newer one has replaced acts on nothing (app/jni/app.cpp).
    private static native long start(Surface top, Surface bottom, int topDisplay,
                                     int bottomDisplay, String files, String libs,
                                     int frames, int interval, int warmup, int measure, int wait,
                                     int depthcheck, int profile, int audio, int audioHw,
                                     int stretch,
                                     String image, String romfs, String save, String input,
                                     String fault, int quiet, int skip, int counter,
                                     int place, int lever, int nativeRes, String state,
                                     int gyro, int gyroSens, int gyroInvert,
                                     String apkRomfs, String sourceDir, String sharedSave,
                                     String gameRomfs, String language, int interpolate, int stopFrame,
                                     int picaStopFrame);
    // The import into files/game/, blocking (run on a thread of its own);
    // "<kind>\n<romfs size>\n<detail>" (GameImport.parse). importStop(id) stops import `id` and
    // any earlier one; the progress is the running import's bytes hashed.
    private static native String importGame(String rom, String outDir, long id);
    private static native long importDone();
    private static native long importTotal();
    private static native void importStop(long id);
    private static final AtomicLong IMPORT_IDS = new AtomicLong();
    // The program list linked into the shader cache before a run, blocking (run on a thread of
    // its own); "<result>\n<why>" (Shaders.parse). The progress is the running prepare's phase
    // (Shaders.IDLE..DONE) and its programs done of all; shaderStop(id) stops prepare `id` and
    // any earlier one before its next link.
    private static native String shaderPrepare(String files, String romfs, String vertex,
                                               long versionCode, long id);
    private static native int shaderPhase();
    private static native int shaderDone();
    private static native int shaderTotal();
    private static native void shaderStop(long id);
    private static final AtomicLong SHADER_IDS = new AtomicLong();
    // --ei pipetest (app/jni/pipeline_files.h).
    private static native void pipelineTest(int bits);
    // Whether the run is still going on; and the activity's end, which ends a run that still goes
    // on and releases what the run left (app/jni/app.cpp). pause() when the activity leaves the
    // screen (it returns once the render thread no longer touches either surface), resume() when
    // it is back with both.
    private static native boolean running(long run);
    private static native void pause(long run);
    private static native void resume(long run, Surface top, Surface bottom);
    private static native void stop(long run);
    // How the run ended, a line for the player; null while it goes on.
    private static native String ended(long run);
    // The newest line about a savestate ("saved: ...", "load refused: ..."), once; null when
    // there is no new one. Shown over the lower panel for NOTE_MS.
    private static native String note(long run);
    // The in-game menu (app_android.cpp): the battery in percent for its status line.
    private static native void menuStatus(int battery);
    private static final int NOTE_MS = 3000;
    // A system event for the game, written into the boundary's app_event word
    // (runtime/shared/boundary.h, "System events"; app/jni/input.cpp): HOME (1) or SLEEP (2),
    // boundary::kEventHome and kEventSleep.
    private static native void system(int event);
    private static final int EVENT_HOME = 1, EVENT_SLEEP = 2;

    private final boolean de = GameImport.german(Locale.getDefault());

    private static String text(Intent i, String name, String otherwise) {
        final String v = i.getStringExtra(name);
        return v != null ? v : otherwise;
    }

    private boolean hasAsset(String dir, String name) throws IOException {
        for (String f : getAssets().list(dir)) if (f.equals(name)) return true;
        return false;
    }

    // assets/settings.properties (a packaged APK), else files/settings.properties (the shell:
    // the settings screen's), else null.
    private Properties settingsFile(boolean built) throws IOException {
        final Properties p = new Properties();
        if (built) {
            try (InputStream in = getAssets().open(SettingsScreen.FILE)) {
                p.load(in);
            }
            return p;
        }
        final File own = new File(getFilesDir(), SettingsScreen.FILE);
        if (!own.isFile()) return null;
        try (InputStream in = new FileInputStream(own)) {
            p.load(in);
        }
        return p;
    }

    // The settings of this start (Settings.forStart): the extras, and in a packaged APK the
    // player's overrides over the packaged defaults. A refused override file does not stop the
    // start (Settings.forStart says why not); one line here names it.
    private Settings settings(Intent i) throws IOException, Settings.Refused {
        final boolean built = hasAsset("", SettingsScreen.FILE);
        final Properties file = settingsFile(built);
        final File own = new File(getFilesDir(), Settings.OVERRIDE_FILE);
        final StringBuilder refused = new StringBuilder();
        InputStream in = null;
        if (built && own.isFile()) {
            try {
                in = new FileInputStream(own);
            } catch (IOException x) {
                refused.append(Settings.OVERRIDE_FILE + ": cannot be opened: " + x.getMessage());
            }
        }
        try {
            final Settings s = Settings.forStart(extrasOf(i), built, file, in, refused);
            if (refused.length() > 0) {
                Log.e(TAG, "settings: override refused: " + refused + "; the defaults are used, "
                           + Settings.OVERRIDE_FILE + " is kept");
            }
            return s;
        } finally {
            if (in != null) in.close();
        }
    }

    private static Map<String, Object> extrasOf(Intent i) {
        final Map<String, Object> m = new HashMap<>();
        final Bundle b = i.getExtras();
        if (b != null) for (String k : b.keySet()) m.put(k, b.get(k));
        return m;
    }

    private static long[] sizeAndCrc(File f) throws IOException {
        final CRC32 crc = new CRC32();
        long size = 0;
        final byte[] buf = new byte[1 << 16];
        try (InputStream in = new FileInputStream(f)) {
            for (int n; (n = in.read(buf)) > 0; size += n) crc.update(buf, 0, n);
        }
        return new long[] {size, crc.getValue()};
    }

    private static String readStamp(File f) {
        try (InputStream in = new FileInputStream(f)) {
            final byte[] buf = new byte[256];
            final int n = in.read(buf);
            return n > 0 ? new String(buf, 0, n, StandardCharsets.UTF_8) : null;
        } catch (IOException x) {
            return null;
        }
    }

    private static final String GAME_DIR = "game", GAME_STAMP = "stamp";

    private File gameDir() {
        return new File(getFilesDir(), GAME_DIR);
    }

    // "<files>/game/romfs.bin:0:<size>" when files/game/ holds a whole import (its stamp matches
    // the files as they are), else null (app.cpp game_romfs_ok checks the same shape).
    private String importedRomfs() throws IOException {
        final File dir = gameDir(), romfs = new File(dir, "romfs.bin"), elf = new File(dir, "code.elf");
        if (!romfs.isFile() || !elf.isFile()) return null;
        final long[] e = sizeAndCrc(elf);
        final long size = GameImport.romfsIfCurrent(readStamp(new File(dir, GAME_STAMP)),
                                                    romfs.length(), e[0], e[1]);
        if (size <= 0) {
            Log.i(TAG, "import: files/game/ does not match its stamp; the import screen shows");
            return null;
        }
        Log.i(TAG, "import: files/game/ is current (romfs.bin " + size + " bytes)");
        return romfs.getPath() + ":0:" + size;
    }

    // The stamp after import_romfs has synced and renamed both files: through stamp.tmp, synced,
    // renamed; only then does the import count.
    private void writeStamp() throws IOException {
        final File dir = gameDir(), elf = new File(dir, "code.elf");
        final long[] e = sizeAndCrc(elf);
        final String text = GameImport.stampFor(new File(dir, "romfs.bin").length(), e[0], e[1]);
        final File tmp = new File(dir, GAME_STAMP + ".tmp");
        try (FileOutputStream out = new FileOutputStream(tmp)) {
            out.write(text.getBytes(StandardCharsets.UTF_8));
            out.getFD().sync();
        }
        if (!tmp.renameTo(new File(dir, GAME_STAMP))) throw new IOException("cannot rename " + tmp);
    }

    // Shared storage: Samus-Returns/saves, with states and logs beside it (shared_save.h).
    static final String SHARED_SAVES = SharedFolder.SAVES;
    static final String SHARED_STATES = SharedFolder.STATES;
    static final String SHARED_LOGS = SharedFolder.LOGS;
    private static final int ASK_STORAGE = 1;
    private boolean askedStorage;  // the settings screen was opened once by this activity

    private boolean hasStorage() {
        if (Build.VERSION.SDK_INT >= 30) return Environment.isExternalStorageManager();
        return checkSelfPermission(android.Manifest.permission.WRITE_EXTERNAL_STORAGE)
               == PackageManager.PERMISSION_GRANTED;
    }

    @SuppressWarnings("deprecation")
    private void askStorage() {
        askedStorage = true;
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                startActivity(new Intent(
                        android.provider.Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                        Uri.parse("package:" + getPackageName())));
            } catch (android.content.ActivityNotFoundException x) {
                startActivity(new Intent(
                        android.provider.Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
            }
        } else {
            requestPermissions(new String[] {android.Manifest.permission.WRITE_EXTERNAL_STORAGE},
                               ASK_STORAGE);
        }
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] names, int[] results) {
        if (code == ASK_STORAGE) update();  // before API 30: granted or not, update() decides
    }

    // Makes or checks Samus-Returns/ before anything touches the ROM or save folder
    // (SharedFolder's rule; a refusal stops the start and names the path).
    @SuppressWarnings("deprecation")
    private boolean settleFolder() {
        final File root = Environment.getExternalStorageDirectory();
        final SharedFolder.Outcome o = SharedFolder.settle(root);
        Log.i(TAG, "folder: " + o + " (" + new File(root, SharedFolder.NAME) + ")");
        final String why = SharedFolder.refusal(o, root, de);
        if (why == null) return true;
        answeredStorage();  // the storage line's tap goes; the refusal takes its place
        refuse(why);
        return false;
    }

    @SuppressWarnings("deprecation")
    private static File sharedSaves() {
        return new File(Environment.getExternalStorageDirectory(), SHARED_SAVES);
    }

    // Makes Samus-Returns/saves (the native side checks it is a real directory with no symlink).
    private String sharedSaveDir() throws IOException {
        final File shared = sharedSaves();
        if (!shared.mkdirs() && !shared.isDirectory()) {
            throw new IOException("the save folder " + shared + " cannot be made");
        }
        return shared.getPath();
    }

    // The line while the run waits for the storage access, and the settings screen opened once by
    // itself; a tap on the line opens it again.
    private void waitForStorage(boolean rom) {
        Log.i(TAG, "saves: waiting for all files access (" + SHARED_SAVES + ")");
        endText.setText(rom ? GameImport.text("storage", de)
                : "Your saves go to the folder " + SHARED_SAVES + ", which stays when the "
                  + "app is removed. Allow \"All files access\" for this app, then come "
                  + "back. Tap here to open the setting.");
        endText.setVisibility(View.VISIBLE);
        endText.setOnClickListener(v -> askStorage());
        if (!askedStorage) askStorage();
    }

    private void answeredStorage() {
        if (endText.getVisibility() == View.VISIBLE && shownEnd == null) {
            endText.setVisibility(View.GONE);  // the storage line, now answered
            endText.setOnClickListener(null);
            endText.setClickable(false);
        }
    }

    private final Surface[] surface = new Surface[2];  // [0] the 3DS top screen, [1] the bottom
    private final int[] displayId = new int[2];
    private Presentation presentation;
    private boolean started;
    private boolean refused;   // a start-up refusal was shown; the run never starts
    private long run;          // the native run this activity started (0: none)
    private boolean resumed;   // between onResume and onPause
    private boolean shown;     // the run has the two surfaces (not paused)
    // How the run ended, shown over the lower panel once running() is false and in the log. The
    // screens keep their last frame below it.
    private TextView endText;
    private TextView noteText;  // a savestate's line, for NOTE_MS
    private final Runnable hideNote = () -> noteText.setVisibility(View.GONE);
    private final Handler poll = new Handler(Looper.getMainLooper());
    private int statusTick;

    private int batteryPercent() {
        final BatteryManager bm = getSystemService(BatteryManager.class);
        final int p = bm == null ? -1 : bm.getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY);
        return p >= 0 && p <= 100 ? p : -1;
    }

    private final Runnable check = new Runnable() {
        @Override public void run() {
            if (!started) return;
            final String why = running(run) ? null : ended(run);
            if (statusTick++ % 40 == 0) menuStatus(batteryPercent());
            final String n = note(run);
            if (n != null) {
                noteText.setText(n);
                noteText.setVisibility(View.VISIBLE);
                poll.removeCallbacks(hideNote);
                poll.postDelayed(hideNote, NOTE_MS);
            }
            // After its end the run may start again from a state (SELECT+L3+R3, app.cpp
            // wait_for_load()): the end line goes, and the polling never stops.
            if (why == null) {
                if (shownEnd != null) {
                    Log.i(TAG, "shown: the end line is gone, a run from the state goes on");
                    endText.setVisibility(View.GONE);
                    shownEnd = null;
                }
            } else if (!why.equals(shownEnd)) {
                Log.i(TAG, "shown: " + why);
                endText.setText(why);
                endText.setVisibility(View.VISIBLE);
                shownEnd = why;
            }
            poll.postDelayed(this, 250);
        }
    };
    private String shownEnd;  // the end line shown (null: none)

    private final class Holder implements SurfaceHolder.Callback {
        private final int screen;

        Holder(int screen) {
            this.screen = screen;
        }

        @Override public void surfaceCreated(SurfaceHolder h) { }

        @Override public void surfaceChanged(SurfaceHolder h, int format, int w, int hh) {
            Log.i(TAG, "surface " + screen + " " + w + "x" + hh);
            surface[screen] = h.getSurface();
            update();
        }

        // A rendering thread that directly accesses the surface must no longer touch it before
        // this returns: update() pauses the run, and the native pause() returns only then.
        @Override public void surfaceDestroyed(SurfaceHolder h) {
            Log.i(TAG, "surface " + screen + " destroyed");
            surface[screen] = null;
            update();
        }
    }

    // The run is shown while the activity is resumed and both surfaces exist; the first time
    // that holds it starts, after that it is paused and resumed (app/jni/app.cpp). Leaving the
    // app pauses the game rather than ending it: HOME or the screen going off pauses it, coming
    // back resumes it. On the RG DS HOME destroys only the activity's surface (display 0); the
    // presentation's stays.
    private void update() {
        final boolean want = resumed && surface[0] != null && surface[1] != null;
        if (!started) {
            if (!want || refused || importing || shaderId != 0) return;
            if (pendingLaunch != null) {
                final Runnable r = pendingLaunch;
                pendingLaunch = null;
                r.run();
            } else {
                startRun();
            }
            return;
        }
        if (want == shown) return;
        shown = want;
        if (want) resume(run, surface[0], surface[1]);
        else pause(run);
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        update();
    }

    // Leaving the app is also told to the game, as the 3DS tells an application: the screen going
    // off (the power key, the shell closed) as SLEEP, everything else (HOME, the recents list,
    // another app on top) as HOME; the guest queues it with APT at its next frame
    // (runtime/hle/ipc_hid.cpp) and the game pauses and resumes itself as it does on a 3DS.
    // ASSUMPTION: when the power key turns the screen off, isInteractive() is already false in
    // onPause; flips if logcat shows "event HOME" for a screen-off (the log line below names
    // which was sent). An activity that is finishing (BACK) ends the run instead, and sends
    // nothing; so does a configuration change: isChangingConfigurations() is true for an activity
    // being torn down to be recreated, and the run ends with it. ASSUMPTION: it is already true
    // in onPause of a recreate(); flips if logcat shows "pause: event HOME" at a recreate.
    @Override
    protected void onPause() {
        if (started && !isFinishing() && !isChangingConfigurations()) {
            final PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
            final boolean asleep = pm != null && !pm.isInteractive();
            Log.i(TAG, "pause: event " + (asleep ? "SLEEP" : "HOME") + " for the game");
            system(asleep ? EVENT_SLEEP : EVENT_HOME);
        }
        resumed = false;
        update();
        super.onPause();
    }

    // A start-up refusal named on the lower panel and in logcat; nothing is started.
    private void refuse(String why) {
        Log.e(TAG, "FAIL start-up: " + why);
        refused = true;
        endText.setText(why);
        endText.setVisibility(View.VISIBLE);
    }

    // --- The import screen on the lower panel (touch and gamepad) -------------------------------
    private LinearLayout importView;   // over the lower panel while no game is there
    private TextView importTitle, importBody, importCount, importPercent;
    private ImageView importDoneMark;  // the check beside the title once the game is imported
    private LinearLayout alertBox;     // a refusal's two lines
    private TextView alertOne, alertTwo, alertRom;
    private LinearLayout folderChip;   // where the ROM goes (no ROM found)
    private LinearLayout romList;      // the ROMs to pick from (several found)
    private LinearLayout progressBox;  // percent, MB and the bar while importing
    private ProgressBar importBar;
    private ScrollView importScroll;
    private LinearLayout importButtons;
    private boolean importing;         // the screen is up: update() starts no run
    private long importId;             // the running import's id (0: none)
    // The button A presses while nothing has the focus: a launch by touch leaves the window in
    // touch mode, and the gamepad's buttons do not leave it (only the d-pad does). None while an
    // import runs, so A never cancels it by accident.
    private Button importDefault;
    private final Runnable importPoll = new Runnable() {
        @Override public void run() {
            if (importId == 0) return;
            final long total = importTotal(), done = importDone();
            if (total > 0) {
                final int permille = (int) (done * 1000 / total);
                importBar.setMax(1000);
                importBar.setProgress(permille);
                importPercent.setText(permille / 10 + " %");
                importCount.setText(GameImport.progress(done, total, de));
            }
            poll.postDelayed(this, 200);
        }
    };

    @SuppressWarnings("deprecation")
    private static File romFolder() {
        return new File(Environment.getExternalStorageDirectory(), GameImport.FOLDER);
    }

    private Button importButton(CharSequence label, boolean primary, LinearLayout to,
                                View.OnClickListener click) {
        final Button b = Ui.button(this, label, primary);
        b.setOnClickListener(click);
        to.addView(b, new LinearLayout.LayoutParams(Ui.MATCH, Ui.WRAP));
        return b;
    }

    private Button importButton(CharSequence label, boolean primary, View.OnClickListener click) {
        return importButton(label, primary, importButtons, click);
    }

    // A fresh state of the screen: its title and sentence, everything else hidden.
    private void importScreen(String title, String body) {
        importing = true;
        if (importView.getBackground() == null) importView.setBackground(Ui.stone(this));
        importView.setVisibility(View.VISIBLE);
        importTitle.setText(title);
        importBody.setText(body);
        importBody.setVisibility(body.isEmpty() ? View.GONE : View.VISIBLE);
        importDoneMark.setVisibility(View.GONE);
        alertBox.setVisibility(View.GONE);
        alertRom.setVisibility(View.GONE);
        folderChip.setVisibility(View.GONE);
        romList.removeAllViews();
        romList.setVisibility(View.GONE);
        progressBox.setVisibility(View.GONE);
        importButtons.removeAllViews();
        importScroll.scrollTo(0, 0);
        importDefault = null;
    }

    // Looks for ROMs in Samus-Returns/: none, one (imported at once) or several (the player picks).
    private void showImport() {
        final File folder = romFolder();
        if (!folder.isDirectory() && !folder.mkdirs()) {
            Log.i(TAG, "import: " + folder + " cannot be made");
        }
        final List<String> roms = GameImport.roms(folder.list());
        Log.i(TAG, "import: " + roms.size() + " ROM(s) in " + folder);
        if (roms.size() == 1) {
            startImport(new File(folder, roms.get(0)));
            return;
        }
        importScreen(GameImport.text("title", de),
                     GameImport.text(roms.isEmpty() ? "none" : "choose", de));
        Button first = null;
        if (roms.isEmpty()) folderChip.setVisibility(View.VISIBLE);
        else romList.setVisibility(View.VISIBLE);
        for (String n : roms) {
            final File f = new File(folder, n);
            // The name in mono, its size dimmer beside it.
            final SpannableStringBuilder s = new SpannableStringBuilder(n);
            s.setSpan(new TypefaceSpan("monospace"), 0, n.length(), 0);
            final int at = s.length();
            s.append("   ").append(String.valueOf(f.length() / 1000000)).append(" MB");
            s.setSpan(new ForegroundColorSpan(Look.DIM), at, s.length(), 0);
            s.setSpan(new RelativeSizeSpan(0.85f), at, s.length(), 0);
            final Button b = importButton(s, false, romList, v -> startImport(f));
            b.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
            if (first == null) first = b;
        }
        final Button again = importButton(GameImport.text("search", de), roms.isEmpty(),
                                          v -> showImport());
        importDefault = first != null ? first : again;
        importDefault.requestFocus();
    }

    private void startImport(File rom) {
        importScreen(GameImport.text("title", de), GameImport.importing(rom.getName(), de));
        final File dir = gameDir();
        new File(dir, GAME_STAMP).delete();  // the files below do not count until it is back
        if (!dir.isDirectory() && !dir.mkdirs()) {
            importFinished(rom, "write\n0\ncannot make " + dir);
            return;
        }
        // Without its stamp nothing here counts; a killed import's leftovers must not count
        // against the free space either (import_romfs would delete them anyway).
        for (String n : new String[] {"romfs.bin", "romfs.bin.part", "code.elf", "code.elf.part"}) {
            new File(dir, n).delete();
        }
        if (dir.getUsableSpace() < GameImport.NEED_BYTES) {
            importFinished(rom, "write\n0\n" + dir.getUsableSpace() + " bytes free");
            return;
        }
        progressBox.setVisibility(View.VISIBLE);
        importBar.setMax(1000);
        importBar.setProgress(0);
        importPercent.setText("0 %");  // until the total is known (the headers), not an empty line
        importCount.setText(GameImport.text("headers", de));
        importButton(GameImport.text("cancel", de), false, v -> importStop(importId)).requestFocus();
        final long id = IMPORT_IDS.incrementAndGet();
        importId = id;
        poll.postDelayed(importPoll, 200);
        final String out = dir.getPath();
        new Thread(() -> {
            final String result = importGame(rom.getPath(), out, id);
            runOnUiThread(() -> {
                if (!isDestroyed() && importId == id) importFinished(rom, result);
            });
        }, "import").start();
    }

    private void importFinished(File rom, String result) {
        importId = 0;
        poll.removeCallbacks(importPoll);
        final String[] r = GameImport.parse(result);
        if (r[0].equals("ok")) {
            try {
                writeStamp();
            } catch (IOException x) {
                Log.e(TAG, "import: the stamp cannot be written: " + x.getMessage());
                r[0] = "write";
                r[2] = x.getMessage();
            }
        }
        if (!r[0].equals("ok")) {
            Log.i(TAG, "import: refused " + rom.getName() + ": " + r[0] + " " + r[2]);
            final String[] words = GameImport.refusal(r[0], r[2], de);
            importScreen(GameImport.refusalTitle(r[0], de), "");
            alertBox.setVisibility(View.VISIBLE);
            alertOne.setText(words[0]);
            alertTwo.setText(words[1]);
            alertTwo.setVisibility(words[1].isEmpty() ? View.GONE : View.VISIBLE);
            alertRom.setText(rom.getName());
            alertRom.setVisibility(View.VISIBLE);
            importDefault = importButton(GameImport.text("search", de), true, v -> showImport());
            importDefault.requestFocus();
            return;
        }
        Log.i(TAG, "import: done, " + rom.getName() + " may be deleted");
        importScreen(GameImport.text("title", de), GameImport.done(rom.getName(), de));
        importDoneMark.setVisibility(View.VISIBLE);
        importDefault = importButton(GameImport.text("play", de), true, v -> {
            importing = false;
            importView.setVisibility(View.GONE);
            update();
        });
        importButton(SettingsText.get("title", de), false,
                     v -> startActivity(new Intent(this, SettingsScreen.class)));
        importDefault.requestFocus();
    }

    // The screen's views, once (onCreate). Sizes are the approved mockup's (dp; Look.java).
    private View makeImportView() {
        importView = new LinearLayout(this);
        importView.setOrientation(LinearLayout.VERTICAL);
        importView.setClickable(true);
        // Clickable makes a view focusable on API 26+ (FOCUSABLE_AUTO): the d-pad then moved the
        // focus onto the background instead of the buttons (RG DS, 2026-12-05).
        importView.setFocusable(false);
        importView.setVisibility(View.GONE);
        importView.addView(Ui.header(this, "MSR", Look.HEADER_SP),
                           new LinearLayout.LayoutParams(Ui.MATCH, Ui.dp(this, Look.HEADER_H)));
        importView.addView(Ui.line(this, Look.HEADER_LINE),
                           new LinearLayout.LayoutParams(Ui.MATCH, Ui.dp(this, 1)));

        // The card: its text 24 dp in, the buttons' bodies too (their ring's room is the rest).
        final int ring = Ui.ringInset(this), gap = Ui.dp(this, 14);
        final LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(Ui.rect(this, Look.CARD, 0, 1, Look.ACCENT_EDGE));
        card.setPadding(Ui.dp(this, 24) - ring, Ui.dp(this, 20) - ring, Ui.dp(this, 24) - ring,
                        Ui.dp(this, 20) - ring);
        final LinearLayout.LayoutParams cardLp = new LinearLayout.LayoutParams(Ui.MATCH, 0, 1f);
        cardLp.setMargins(Ui.dp(this, 16), Ui.dp(this, 16), Ui.dp(this, 16), Ui.dp(this, 16));
        importView.addView(card, cardLp);

        final LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(ring, ring, ring, 0);
        // The ROMs' buttons reach into this padding with their ring: a view group clips its
        // children to its padding by default, which cut the ring's sides (RG DS, 2026-12-05).
        content.setClipToPadding(false);
        importScroll = new ScrollView(this);
        importScroll.setFocusable(false);
        importScroll.addView(content);
        card.addView(importScroll, new LinearLayout.LayoutParams(Ui.MATCH, 0, 1f));

        final LinearLayout titleRow = new LinearLayout(this);
        titleRow.setOrientation(LinearLayout.HORIZONTAL);
        titleRow.setGravity(Gravity.CENTER_VERTICAL);
        importDoneMark = new ImageView(this);
        importDoneMark.setImageDrawable(new Ui.Glyph(this, Ui.Glyph.CHECK));
        final LinearLayout.LayoutParams markLp = new LinearLayout.LayoutParams(Ui.WRAP, Ui.WRAP);
        markLp.rightMargin = Ui.dp(this, 12);
        titleRow.addView(importDoneMark, markLp);
        importTitle = Ui.text(this, "", Look.TITLE_SP, Look.TEXT, Ui.SANS_BOLD);
        titleRow.addView(importTitle, new LinearLayout.LayoutParams(0, Ui.WRAP, 1f));
        content.addView(titleRow);

        alertBox = new LinearLayout(this);
        alertBox.setOrientation(LinearLayout.VERTICAL);
        alertBox.setBackground(Ui.rect(this, Look.RED_FILL, 0, 1, Look.RED_BORDER));
        alertBox.setPadding(Ui.dp(this, 16), Ui.dp(this, 12), Ui.dp(this, 16), Ui.dp(this, 12));
        alertOne = Ui.text(this, "", 17, Look.RED, Ui.SANS_BOLD);
        alertTwo = Ui.text(this, "", 15, Look.BODY, Ui.SANS);
        alertTwo.setLineSpacing(0, 1.25f);
        alertBox.addView(alertOne);
        alertBox.addView(alertTwo, Ui.lp(Ui.MATCH, Ui.WRAP, Ui.dp(this, 6)));
        content.addView(alertBox, Ui.lp(Ui.MATCH, Ui.WRAP, gap));
        alertRom = Ui.text(this, "", 14, Look.DIM, Ui.MONO);
        content.addView(alertRom, Ui.lp(Ui.MATCH, Ui.WRAP, gap));

        importBody = Ui.text(this, "", Look.BODY_SP, Look.BODY, Ui.SANS);
        importBody.setLineSpacing(0, 1.3f);
        content.addView(importBody, Ui.lp(Ui.MATCH, Ui.WRAP, gap));

        folderChip = new LinearLayout(this);
        folderChip.setOrientation(LinearLayout.HORIZONTAL);
        folderChip.setGravity(Gravity.CENTER_VERTICAL);
        final GradientDrawable dashed = Ui.rect(this, Look.ACCENT_CHIP, 0, 0, 0);
        dashed.setStroke(Ui.dp(this, 1), Look.alpha(Look.ACCENT, 0.55), Ui.dp(this, 4), Ui.dp(this, 3));
        folderChip.setBackground(dashed);
        folderChip.setPadding(Ui.dp(this, 16), Ui.dp(this, 14), Ui.dp(this, 16), Ui.dp(this, 14));
        final ImageView folderIcon = new ImageView(this);
        folderIcon.setImageDrawable(new Ui.Glyph(this, Ui.Glyph.FOLDER));
        folderChip.addView(folderIcon);
        final TextView folderName = Ui.text(this, GameImport.FOLDER + "/", 17, Look.TEXT, Ui.MONO);
        final LinearLayout.LayoutParams nameLp = new LinearLayout.LayoutParams(0, Ui.WRAP, 1f);
        nameLp.leftMargin = Ui.dp(this, 12);
        folderChip.addView(folderName, nameLp);
        folderChip.addView(Ui.text(this, ".cci · .3ds", 14, Look.DIM, Ui.MONO));
        content.addView(folderChip, Ui.lp(Ui.MATCH, Ui.WRAP, gap));

        // The ROMs: buttons, their ring's room outside the text's column.
        romList = new LinearLayout(this);
        romList.setOrientation(LinearLayout.VERTICAL);
        final LinearLayout.LayoutParams romLp = Ui.lp(Ui.MATCH, Ui.WRAP, gap - ring);
        romLp.leftMargin = romLp.rightMargin = -ring;
        content.addView(romList, romLp);

        progressBox = new LinearLayout(this);
        progressBox.setOrientation(LinearLayout.VERTICAL);
        final LinearLayout numbers = new LinearLayout(this);
        numbers.setOrientation(LinearLayout.HORIZONTAL);
        numbers.setBaselineAligned(true);
        importPercent = Ui.text(this, "", Look.PERCENT_SP, Look.ACCENT_DARK, Ui.MONO);
        numbers.addView(importPercent, new LinearLayout.LayoutParams(0, Ui.WRAP, 1f));
        importCount = Ui.text(this, "", 15, Look.DIM, Ui.MONO);
        numbers.addView(importCount);
        progressBox.addView(numbers);
        importBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        importBar.setProgressDrawable(Ui.barDrawable(this));
        importBar.setIndeterminate(false);
        if (Build.VERSION.SDK_INT >= 29) {
            importBar.setMinHeight(Ui.dp(this, 4));
            importBar.setMaxHeight(Ui.dp(this, 4));
        }
        progressBox.addView(importBar, Ui.lp(Ui.MATCH, Ui.dp(this, 4), Ui.dp(this, 10)));
        content.addView(progressBox, Ui.lp(Ui.MATCH, Ui.WRAP, Ui.dp(this, 20)));

        importButtons = new LinearLayout(this);
        importButtons.setOrientation(LinearLayout.VERTICAL);
        card.addView(importButtons, new LinearLayout.LayoutParams(Ui.MATCH, Ui.WRAP));
        return importView;
    }

    // --- The program list linked before the first run ------------------------------------------
    // In the screens' look (its card, title, sentence and bar), shown only once the stamp does not
    // match (Shaders.screen): a start whose stamp matches never sees it. No button: the links are
    // not the player's to cancel; leaving the app lets them go on, the activity's end stops them
    // (no stamp then, the next start links what is missing).
    private LinearLayout shaderView;
    private TextView shaderTitle, shaderBody, shaderCount, shaderPercent;
    private ProgressBar shaderBar;
    private boolean shaderScreenUp;   // the shader screen is visible
    private boolean shadersChecked;   // this activity has prepared (whatever the result)
    private long shaderId;            // the running prepare's id (0: none)
    private Runnable pendingLaunch;   // the run to start once the surfaces are there
    private final Runnable shaderPoll = new Runnable() {
        @Override public void run() {
            if (shaderId == 0) return;
            final int phase = shaderPhase();
            if (Shaders.screen(phase)) {
                if (!shaderScreenUp) {
                    shaderTitle.setText(Shaders.text("title", de));
                    shaderBody.setText(Shaders.text("body", de));
                    shaderView.setVisibility(View.VISIBLE);
                    shaderBar.setMax(1000);
                    shaderScreenUp = true;
                }
                final int done = shaderDone(), total = shaderTotal();
                final int permille = phase == Shaders.LINK ? Shaders.permille(done, total) : 0;
                shaderBar.setProgress(permille);
                shaderPercent.setText(permille / 10 + " %");
                shaderCount.setText(phase == Shaders.LINK && total > 0
                        ? Shaders.progress(done, total, de) : Shaders.text("list", de));
            }
            poll.postDelayed(this, 200);
        }
    };

    private View makeShaderView() {
        shaderView = new LinearLayout(this);
        shaderView.setOrientation(LinearLayout.VERTICAL);
        shaderView.setBackground(Ui.stone(this));
        shaderView.setClickable(true);
        shaderView.setFocusable(false);
        shaderView.setVisibility(View.GONE);
        shaderView.addView(Ui.header(this, "MSR", Look.HEADER_SP),
                           new LinearLayout.LayoutParams(Ui.MATCH, Ui.dp(this, Look.HEADER_H)));
        shaderView.addView(Ui.line(this, Look.HEADER_LINE),
                           new LinearLayout.LayoutParams(Ui.MATCH, Ui.dp(this, 1)));

        final int ring = Ui.ringInset(this), gap = Ui.dp(this, 14);
        final LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(Ui.rect(this, Look.CARD, 0, 1, Look.ACCENT_EDGE));
        card.setPadding(Ui.dp(this, 24) - ring, Ui.dp(this, 20) - ring, Ui.dp(this, 24) - ring,
                        Ui.dp(this, 20) - ring);
        final LinearLayout.LayoutParams cardLp = new LinearLayout.LayoutParams(Ui.MATCH, 0, 1f);
        cardLp.setMargins(Ui.dp(this, 16), Ui.dp(this, 16), Ui.dp(this, 16), Ui.dp(this, 16));
        shaderView.addView(card, cardLp);

        final LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(ring, ring, ring, 0);
        content.setClipToPadding(false);
        final ScrollView scroll = new ScrollView(this);
        scroll.setFocusable(false);
        scroll.addView(content);
        card.addView(scroll, new LinearLayout.LayoutParams(Ui.MATCH, 0, 1f));

        shaderTitle = Ui.text(this, "", Look.TITLE_SP, Look.TEXT, Ui.SANS_BOLD);
        content.addView(shaderTitle);
        shaderBody = Ui.text(this, "", Look.BODY_SP, Look.BODY, Ui.SANS);
        shaderBody.setLineSpacing(0, 1.3f);
        content.addView(shaderBody, Ui.lp(Ui.MATCH, Ui.WRAP, gap));

        final LinearLayout numbers = new LinearLayout(this);
        numbers.setOrientation(LinearLayout.HORIZONTAL);
        numbers.setBaselineAligned(true);
        shaderPercent = Ui.text(this, "", Look.PERCENT_SP, Look.ACCENT_DARK, Ui.MONO);
        numbers.addView(shaderPercent, new LinearLayout.LayoutParams(0, Ui.WRAP, 1f));
        shaderCount = Ui.text(this, "", 15, Look.DIM, Ui.MONO);
        numbers.addView(shaderCount);
        content.addView(numbers, Ui.lp(Ui.MATCH, Ui.WRAP, Ui.dp(this, 20)));
        shaderBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        shaderBar.setProgressDrawable(Ui.barDrawable(this));
        shaderBar.setIndeterminate(false);
        if (Build.VERSION.SDK_INT >= 29) {
            shaderBar.setMinHeight(Ui.dp(this, 4));
            shaderBar.setMaxHeight(Ui.dp(this, 4));
        }
        content.addView(shaderBar, Ui.lp(Ui.MATCH, Ui.dp(this, 4), Ui.dp(this, 10)));
        return shaderView;
    }

    @SuppressWarnings("deprecation")
    private long versionCode() throws PackageManager.NameNotFoundException {
        final android.content.pm.PackageInfo p =
                getPackageManager().getPackageInfo(getPackageName(), 0);
        return Build.VERSION.SDK_INT >= 28 ? p.getLongVersionCode() : p.versionCode;
    }

    private void prepareShaders(String spec, String vertex, long code, Runnable then) {
        final long id = SHADER_IDS.incrementAndGet();
        shaderId = id;
        final String files = getFilesDir().getPath();
        final long t0 = android.os.SystemClock.elapsedRealtime();
        Log.i(TAG, "shaders: prepare " + id + " for versionCode " + code);
        poll.postDelayed(shaderPoll, 100);
        new Thread(() -> {
            final String result = shaderPrepare(files, spec, vertex, code, id);
            runOnUiThread(() -> {
                if (isDestroyed() || shaderId != id) return;
                shaderId = 0;
                shadersChecked = true;
                poll.removeCallbacks(shaderPoll);
                final String[] r = Shaders.parse(result);
                final boolean wasShown = shaderScreenUp;
                Log.i(TAG, "shaders: " + r[0] + (r[1].isEmpty() ? "" : " (" + r[1] + ")")
                           + (wasShown ? ", the screen was shown" : ", no screen") + "; "
                           + (android.os.SystemClock.elapsedRealtime() - t0)
                           + " ms to the run's start");
                if (wasShown) {
                    shaderScreenUp = false;
                    shaderView.setVisibility(View.GONE);
                }
                pendingLaunch = then;
                update();
            });
        }, "shaders").start();
    }

    private void startRun() {
        final Intent i = getIntent();
        final Settings cfg;
        String image = text(i, "image", ""), romfs = text(i, "romfs", "");
        final boolean synthetic = i.getBooleanExtra("synthetic", false);
        // Refuse a bad combination before any storage access or shared folder work; with no
        // extras this is the import path.
        final Start.Decision asked = Start.decide(synthetic, image, romfs, false);
        if (asked.refused()) {
            refuse(asked.refused);
            return;
        }
        String sharedSave = "", gameRomfs = "";
        // A developer's: a start without the pipeline cache or list (app/jni/pipeline_files.h).
        pipelineTest(i.getIntExtra("pipetest", 0));
        try {
            cfg = settings(i);
            if (asked.kind == Start.IMPORT_SCREEN) {
                // The imported game's ROM is read from Samus-Returns/ and the saves go there, so
                // the storage access comes first, then the shared folder setup.
                if (!hasStorage()) {
                    waitForStorage(true);
                    return;
                }
                if (!settleFolder()) return;
                gameRomfs = importedRomfs();
                if (gameRomfs == null) {
                    answeredStorage();
                    showImport();
                    return;
                }
                if (!i.hasExtra("save")) sharedSave = sharedSaveDir();
            }
        } catch (Settings.Refused | IOException x) {
            refuse(x.getMessage());
            return;
        }
        answeredStorage();
        final Start.Decision decided = Start.decide(synthetic, image, romfs,
                                                    !gameRomfs.isEmpty());
        final boolean imported = decided.kind == Start.IMPORTED;
        // A developer's run of an image and a RomFS in files/ links the list when asked with
        // --ei shaders 1; an imported game links its list before its first run in this activity.
        final boolean devList = i.getIntExtra("shaders", 0) == 1
                && decided.kind == Start.DEVELOPER && !image.isEmpty() && !romfs.isEmpty();
        final String gameSpec = imported ? gameRomfs
                : devList ? new File(getFilesDir(), romfs).getPath() : "";
        if (!shadersChecked && !gameSpec.isEmpty()) {
            final String fImage = image, fRomfs = romfs, fShared = sharedSave, fGame = gameRomfs;
            // The imported game's code.elf is beside its RomFS; the developer run gives the
            // vertex program's path in the RomFS.
            final String vertex = imported ? new File(gameDir(), "code.elf").getPath()
                    : text(i, "vertex", "");
            final long code;
            try {
                code = versionCode();
            } catch (PackageManager.NameNotFoundException x) {
                refuse(x.getMessage());
                return;
            }
            prepareShaders(gameSpec, vertex, code,
                           () -> launch(i, cfg, fImage, fRomfs, fShared, fGame));
            return;
        }
        launch(i, cfg, image, romfs, sharedSave, gameRomfs);
    }

    private void launch(Intent i, Settings cfg, String image, String romfs, String sharedSave,
                        String gameRomfs) {
        final boolean imported = !gameRomfs.isEmpty();
        final int frames = i.hasExtra("frames") ? i.getIntExtra("frames", 600)
                                                : (imported ? 0 : 600);
        Log.i(TAG, cfg.describe() + "; romfs "
                + (!gameRomfs.isEmpty() ? "imported" : !romfs.isEmpty() ? "files" : "none")
                + "; image " + (!gameRomfs.isEmpty() ? "imported" : image.isEmpty()
                ? "synthetic" : "files") + "; frames " + (frames > 0 ? frames : "no limit"));
        started = true;
        shown = true;
        run = start(surface[0], surface[1], displayId[0], displayId[1], getFilesDir().getPath(),
              getApplicationInfo().nativeLibraryDir, frames,
              i.getIntExtra("interval", 1), i.getIntExtra("warmup", 0),
              i.getIntExtra("measure", 0), i.getIntExtra("wait", WAIT_MS),
              i.getIntExtra("depthcheck", 0), i.getIntExtra("profile", 0),
              cfg.get("audio"), i.getIntExtra("audiohw", 8), i.getIntExtra("stretch", 1),
              image, romfs, text(i, "save", "save"), text(i, "input", ""),
              text(i, "fault", ""), i.getIntExtra("quiet", 5000), i.getIntExtra("skip", SKIP),
              cfg.get("counter"), i.getIntExtra("place", PLACE),
              cfg.get("lever"), cfg.get("native"), text(i, "state", ""),
              cfg.get("gyro"), cfg.get("gyrosens"), cfg.get("gyroinvert"), "", "",
              sharedSave, gameRomfs, text(i, "language", Settings.languageCode(
                      cfg.get("lang"), Locale.getDefault().getLanguage())),
              cfg.get("interpolate"),
              i.getIntExtra("stop_frame", 0), i.getIntExtra("pica_stop_frame", 0));
        poll.postDelayed(check, 1000);
    }

    @SuppressWarnings("deprecation")
    private static void fullscreen(Window w) {
        w.addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN
                   | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        w.getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }

    @Override
    @SuppressWarnings("deprecation")
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        fullscreen(getWindow());
        final int onActivity = TOP_ON_PRESENTATION ? 1 : 0, onPresentation = 1 - onActivity;
        SurfaceView own = new SurfaceView(this);
        own.getHolder().addCallback(new Holder(onActivity));
        // The line of how the run ended, over the picture, hidden until then.
        endText = new TextView(this);
        endText.setTextColor(Color.WHITE);
        endText.setBackgroundColor(0xC0000000);
        endText.setTextSize(16);
        endText.setPadding(16, 16, 16, 16);
        endText.setVisibility(View.GONE);
        noteText = new TextView(this);
        noteText.setTextColor(Color.WHITE);
        noteText.setBackgroundColor(0xC0000000);
        noteText.setTextSize(16);
        noteText.setPadding(16, 16, 16, 16);
        noteText.setVisibility(View.GONE);
        FrameLayout layout = new FrameLayout(this);
        layout.addView(own);
        layout.addView(noteText, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.WRAP_CONTENT, android.view.Gravity.TOP));
        layout.addView(endText, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.WRAP_CONTENT, android.view.Gravity.BOTTOM));
        layout.addView(makeShaderView(), new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        // The import screen, over the whole lower panel and taking its touches.
        layout.addView(makeImportView(), new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        setContentView(layout);
        own.setOnTouchListener(Input.TOUCH);  // the bottom screen's touches
        if (Build.VERSION.SDK_INT >= 33) {
            final OnBackInvokedCallback cb = this::back;
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                    OnBackInvokedDispatcher.PRIORITY_DEFAULT, cb);
        }
        displayId[onActivity] = getWindowManager().getDefaultDisplay().getDisplayId();  // API 26
        DisplayManager dm = (DisplayManager) getSystemService(Context.DISPLAY_SERVICE);
        Display[] ds = dm.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION);
        if (ds.length == 0) {
            Log.i(TAG, "FAIL no presentation display: one screen has nowhere to go");
            return;
        }
        // The RG DS's system moves the key focus to the other display at every press of the key
        // with Anbernic's mark (system_server's "KEYCODE_F10: switchFocusedScreen" in logcat),
        // also when the app consumes the key. So the presentation takes the focus too and hands
        // its keys and joystick events to the activity: the buttons arrive whichever display has
        // the focus.
        presentation = new Presentation(this, ds[0]) {
            @Override
            public boolean dispatchKeyEvent(KeyEvent key) {
                return Main.this.dispatchKeyEvent(key);
            }

            @Override
            public boolean dispatchGenericMotionEvent(MotionEvent motion) {
                return Main.this.dispatchGenericMotionEvent(motion);
            }
        };
        SurfaceView other = new SurfaceView(presentation.getContext());
        other.getHolder().addCallback(new Holder(onPresentation));
        presentation.setContentView(other);
        presentation.show();
        displayId[onPresentation] = ds[0].getDisplayId();
        Log.i(TAG, "presentation on display " + ds[0].getDisplayId() + "; top screen on display "
                   + displayId[0] + ", bottom screen on display " + displayId[1]);
    }

    // The RG DS's one Back/Home key ended the run (Android took it as BACK and finished the
    // activity, so the game could not be resumed). BACK during a run is HOME - the task moves to
    // the back (moveTaskToBack), onPause sends HOME to the game as for any other leaving, and the
    // app comes back through the recents list or am start into the paused run. The run ends by
    // the recents list's swipe (onDestroy: stop(), END ok) or when it has ended already (BACK then
    // finishes as usual). API 33+ delivers BACK to an OnBackInvokedCallback registered on the
    // activity's dispatcher, and only when the manifest opts in
    // (android:enableOnBackInvokedCallback="true"); before 33 onBackPressed gets it.
    private void back() {
        if (started && running(run)) {
            Log.i(TAG, "back: the run goes on, the task moves to the back (as HOME)");
            moveTaskToBack(true);
        } else {
            Log.i(TAG, "back: no run, the activity finishes");
            finish();
        }
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        back();
    }

    // The RG DS's buttons and d-pad go to the guest (Input.java); others to Android. Every other
    // key is logged once (which code does the RG DS's Back/Home key send?). The volume keys are
    // the app's: STREAM_MUSIC is stepped with flags 0 (no FLAG_SHOW_UI), so SystemUI's panel does
    // not draw over the game (Volume.java). Their press and release are both consumed, so the
    // pair stays together; key chords with them (screenshot, accessibility) are taken by the
    // system before the app sees the keys.
    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        if (Input.bit(e.getKeyCode()) == 0 && e.getAction() == KeyEvent.ACTION_DOWN
                && e.getRepeatCount() == 0) {
            Log.i(TAG, "key: " + KeyEvent.keyCodeToString(e.getKeyCode()) + " down, device "
                       + e.getDeviceId());
        }
        if (Volume.isVolumeKey(e.getKeyCode())) {
            final int s = volume.step(e.getKeyCode(), e.getAction(), e.getRepeatCount(),
                                      e.getEventTime());
            if (s != 0) stepVolume(s, e.getDownTime());
            return true;
        }
        if (importing) return importKey(e) || super.dispatchKeyEvent(e);
        return Input.key(e) || super.dispatchKeyEvent(e);
    }

    // On the import screen the gamepad moves the focus (the d-pad, as Android does) and A presses
    // the focused button; the game's buttons reach no guest (none runs yet).
    private boolean importKey(KeyEvent e) {
        if (e.getKeyCode() != KeyEvent.KEYCODE_BUTTON_A) return false;
        if (e.getAction() == KeyEvent.ACTION_UP) {
            final View f = getCurrentFocus();
            // Only a button: a focused container (a ScrollView, a clickable background) ignores
            // the click, and A then did nothing (RG DS, 2026-12-05).
            if (f instanceof Button) f.performClick();
            else if (importDefault != null) importDefault.performClick();
        }
        return true;
    }

    private final Volume volume = new Volume();
    // AudioManager's calls are binder calls of 40-90 ms each on the RG DS; off the UI thread, they
    // do not hold back the game's buttons (Input.key), which arrive on the UI thread.
    private HandlerThread volumeThread;
    private Handler volumeHandler;
    // The down time of the press whose refused step last asked with the panel; read and written on
    // the volume thread only.
    private long lastAskedDown = Long.MIN_VALUE;

    private void stepVolume(int s, long downTime) {
        final AudioManager am = getSystemService(AudioManager.class);
        if (am == null) return;
        if (volumeHandler == null) {
            volumeThread = new HandlerThread("volume");
            volumeThread.start();
            volumeHandler = new Handler(volumeThread.getLooper());
        }
        volumeHandler.post(() -> {
            final int m = AudioManager.STREAM_MUSIC;
            final int before = am.getStreamVolume(m);
            am.adjustStreamVolume(m, s > 0 ? AudioManager.ADJUST_RAISE : AudioManager.ADJUST_LOWER,
                                  0);
            final int after = am.getStreamVolume(m);
            final int max = am.getStreamMaxVolume(m);
            if (Volume.refused(s, before, after, max)) {
                if (Volume.askWithPanel(downTime, lastAskedDown)) {
                    lastAskedDown = downTime;
                    Log.i(TAG, "volume: music " + after + "/" + max
                               + " up refused (safe level?), asked again with the panel");
                    am.adjustStreamVolume(m, AudioManager.ADJUST_RAISE, AudioManager.FLAG_SHOW_UI);
                    return;
                }
                Log.i(TAG, "volume: music " + after + "/" + max
                           + " up refused (safe level?), this press asked already");
                return;
            }
            Log.i(TAG, "volume: music " + after + "/" + max + " (" + (s > 0 ? "up" : "down")
                       + ", no panel)");
        });
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent e) {
        return Input.motion(e) || super.dispatchGenericMotionEvent(e);
    }

    // Once the window has lost the focus (a system panel, another activity, HOME) its key-up
    // events go elsewhere, so the game's held buttons are released here (Input.focusLost).
    @Override
    public void onWindowFocusChanged(boolean has) {
        super.onWindowFocusChanged(has);
        if (!has) Input.focusLost();
    }

    // The activity is singleTop (AndroidManifest.xml), so an am start of it while it is on top
    // arrives here - also while it is in the background, before onResume. After the run has ended,
    // the activity starts again with the new intent: recreate() ends this instance (onDestroy:
    // stop()) and makes a new one, which takes getIntent() - the new one. While a run goes on the
    // intent is ignored, its extras too, and the log says so: bringing the app back (am start,
    // the recents list) resumes the paused game rather than ending it.
    @Override
    protected void onNewIntent(Intent i) {
        super.onNewIntent(i);
        if (started && running(run)) {
            Log.i(TAG, "new intent while the run goes on: ignored (the run resumes when shown)");
            return;
        }
        Log.i(TAG, "new intent after the run: the activity starts again with it");
        setIntent(i);
        recreate();
    }

    @Override
    protected void onDestroy() {
        poll.removeCallbacks(check);
        poll.removeCallbacks(hideNote);
        poll.removeCallbacks(importPoll);
        poll.removeCallbacks(shaderPoll);
        if (importId != 0) importStop(importId);  // the import leaves nothing
        if (shaderId != 0) shaderStop(shaderId);  // no stamp, the next start goes on
        if (started) stop(run);
        if (presentation != null) presentation.dismiss();
        if (volumeThread != null) volumeThread.quitSafely();
        super.onDestroy();
    }
}
