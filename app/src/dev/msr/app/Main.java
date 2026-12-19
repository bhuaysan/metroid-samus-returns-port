// The app: one activity on display 0 and a Presentation on the presentation display (display 2
// on the RG DS) each hold a SurfaceView; TOP_ON_PRESENTATION says which of them shows the 3DS top
// screen. Once both surfaces exist the native library (app/jni/app.cpp) takes them, starts the
// guest and renders its frames.
// Defaults from the APK: assets/settings.properties, when present, gives the defaults of the
// extras native, lever, audio, gyro, gyrosens, gyroinvert, counter and lang below (Settings.java:
// extra > override > file > the constant named here; a bad value is refused by name, the run does
// not start).
// The shell's settings: without assets/settings.properties the defaults come from
// files/settings.properties, which SettingsScreen.java writes. With it, the screen writes the
// player's changes to files/settings-override.properties, over the packaged values.
// The shaders: for a developer run asked with --ei shaders 1 with an image and a RomFS in files/,
// the program list made from its RomFS is linked into files/shader-cache on four threads behind a
// screen (app/jni/shaders.cpp; Shaders.java); a stamp there (versionCode, GL_RENDERER, GL_VERSION)
// makes later starts skip it without a screen.
// Intent extras (am start ... --ei <name> <value>):
//   frames   the guest's --frames (default 600; 0 or less: no limit)
//   interval the EGL swap interval, 1 vsync, 0 uncapped (default 1)
//   warmup   seconds before the measurement starts (default 0)
//   measure  seconds measured, then the guest is asked to stop; 0 measures nothing (default 0)
//   wait     the boundary's wait timeout in ms (default 1000, WAIT_MS)
//   depthcheck 1: before the guest starts, check the renderer's depth/stencil read-back on all
//            2^24 depths on this GPU and log the result (default 0)
//   profile  1: log the measured frames' time per stage (app/jni/app.cpp), and the
//            intervals over one refresh by cause and the sound over the window; 2: the same with
//            glFinish before each read-back and before the swaps (default 0)
//   audio    1: play the guest's audio through an AAudio stream, which then paces the guest
//            (app/jni/audio.cpp); 0: no sound, the guest unpaced (default 1)
//   audiohw  the audio ring's high-water mark in audio frames of 4.9 ms, 1-32 (default 8)
//   quiet    ms the app waits for the guest's next frame before it ends the run and the guest
//            (0 never; default 5000)
//   counter  1: R3's counter of new pictures a second (app/jni/counter.h) is shown from the start,
//            also in a measured run (--ei measure, --ei profile, --es input), where R3 otherwise
//            cannot show it; any other value: hidden at the start (default 0)
//   skip     which replayed frames are not presented (app/jni/app.cpp skip_present):
//            0 newest (not while a newer one is ready), 4 only a frame whose screens changed since
//            the last present (and not while two newer ones are ready); 1-3 are refused (default 4)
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
//            value, 0 included: 1x (default 2: 2x with the top on the whole panel)
//   gyro     1 aims by motion, the gyroscope's turn given to the game
//            (app/jni/motion.cpp); 0 off, the angles stay 0 (default 1)
//   gyrosens the turn given per turn of the device in percent, 1-1000; out of range: off for the
//            run, by name (default 100, as the device turns)
//   gyroinvert bit 0 turns yaw, bit 1 pitch the other way (default 0)
//   stop_frame the guest's --stop-at-frame: at that frame the guest stops as at a request the
//            port has not implemented ("guest: STOP forced at frame N (test)"), to try the end
//            screen and the end log in <files>/logs; 0 or less passes nothing (default 0)
//   pica_stop_frame the renderer's test hook: the first draw at or after that frame stops as one
//            the renderer cannot draw - in a player's build it is left out, told once and the
//            game plays on; in the developer build the run ends with "pica: STOP DRAWELEMENTS
//            (0x22F) forced by the test hook ..."; 0 or less: none
//   shaders  1: link the program list before a developer run of an image and a RomFS in files/
//            (default 0)
// and (am start ... --es <name> <value>), each a plain file or directory name in the app's
// private files directory, never a path (app/push-game.sh puts the files there):
//   image    the program the guest runs, e.g. code.elf (default: the synthetic program
//            f_boundary_draw from the native-library directory)
//   romfs    the guest's --romfs, <name>:<offset>:<size> (default: none)
//   vertex   the vertex program's path in the RomFS for --ei shaders 1 (default: none)
//   save     the guest's --save-dir (default save); a new name gives a run without save files.
//   input    the guest's --input-script, e.g. walk.input (default: none, the buttons are the
//            player's). With a script the guest takes no input from the app.
//   fault    a start-up failure to force on the device: session (no replay
//            session) or spawn (posix_spawn fails); the run ends by name (default: none)
//   language the guest's --language, the language the game is asked for when it has it
//            (runtime/guest/title.h), e.g. de (default: settings' lang, one the packaged
//            defaults chose, 0 the system's, Locale.getDefault().getLanguage()). The in-game
//            menu's choice (app/jni/menu.h, files/settings.txt) wins over both (app.cpp)
//   state    the run starts from the savestate states/<state> (L3+R3 saves into states/quick),
//            with the save as it is in `save` (default: none, the run starts from the beginning)
package dev.msr.app;

import android.app.Activity;
import android.app.Presentation;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.hardware.display.DisplayManager;
import android.media.AudioManager;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.PowerManager;
import android.util.Log;
import android.view.Display;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.window.OnBackInvokedCallback;
import android.window.OnBackInvokedDispatcher;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;
import java.util.Properties;
import java.util.concurrent.atomic.AtomicLong;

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
                                     String image, String romfs, String save, String input,
                                     String fault, int quiet, int skip, int counter,
                                     int place, int lever, int nativeRes, String state,
                                     int gyro, int gyroSens, int gyroInvert,
                                     String apkRomfs, String sourceDir, String sharedSave,
                                     String gameRomfs, String language, int stopFrame,
                                     int picaStopFrame);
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

    private final boolean de = "de".equals(Locale.getDefault().getLanguage());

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
            if (!want || refused || shaderId != 0) return;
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
        final String image = text(i, "image", ""), romfs = text(i, "romfs", "");
        try {
            cfg = settings(i);
        } catch (Settings.Refused | IOException x) {
            refuse(x.getMessage());
            return;
        }
        // A developer's run of an image and a RomFS in files/ links the list when asked with
        // --ei shaders 1: the first start without a package.
        final boolean devList = i.getIntExtra("shaders", 0) == 1 && !image.isEmpty()
                && !romfs.isEmpty();
        if (!shadersChecked && devList) {
            final String gameSpec = new File(getFilesDir(), romfs).getPath();
            final String vertex = text(i, "vertex", "");
            final long code;
            try {
                code = versionCode();
            } catch (PackageManager.NameNotFoundException x) {
                refuse(x.getMessage());
                return;
            }
            prepareShaders(gameSpec, vertex, code, () -> launch(i, cfg, image, romfs));
            return;
        }
        launch(i, cfg, image, romfs);
    }

    private void launch(Intent i, Settings cfg, String image, String romfs) {
        final int frames = i.hasExtra("frames") ? i.getIntExtra("frames", 600) : 600;
        Log.i(TAG, cfg.describe() + "; romfs " + (!romfs.isEmpty() ? "files" : "none")
                + "; image " + (image.isEmpty() ? "synthetic" : "files") + "; frames "
                + (frames > 0 ? frames : "no limit"));
        started = true;
        shown = true;
        run = start(surface[0], surface[1], displayId[0], displayId[1], getFilesDir().getPath(),
              getApplicationInfo().nativeLibraryDir, frames,
              i.getIntExtra("interval", 1), i.getIntExtra("warmup", 0),
              i.getIntExtra("measure", 0), i.getIntExtra("wait", WAIT_MS),
              i.getIntExtra("depthcheck", 0), i.getIntExtra("profile", 0),
              cfg.get("audio"), i.getIntExtra("audiohw", 8),
              image, romfs, text(i, "save", "save"), text(i, "input", ""),
              text(i, "fault", ""), i.getIntExtra("quiet", 5000), i.getIntExtra("skip", SKIP),
              cfg.get("counter"), i.getIntExtra("place", PLACE),
              cfg.get("lever"), cfg.get("native"), text(i, "state", ""),
              cfg.get("gyro"), cfg.get("gyrosens"), cfg.get("gyroinvert"), "", "",
              "", "", text(i, "language", Settings.languageCode(cfg.get("lang"),
                                                                Locale.getDefault().getLanguage())),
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
        return Input.key(e) || super.dispatchKeyEvent(e);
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
        poll.removeCallbacks(shaderPoll);
        if (shaderId != 0) shaderStop(shaderId);  // no stamp, the next start goes on
        if (started) stop(run);
        if (presentation != null) presentation.dismiss();
        if (volumeThread != null) volumeThread.quitSafely();
        super.onDestroy();
    }
}
