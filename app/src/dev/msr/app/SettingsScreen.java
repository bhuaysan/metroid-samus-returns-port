// The settings screen on the device: the shell's own settings, written to
// files/settings.properties, which Main.java reads where the APK carries no
// assets/settings.properties. Changes take effect at the game's next start. In a packaged APK
// (assets/settings.properties, the packaged defaults) the defaults are its values and the screen
// writes only what the player changes from them, each with the default it overrode, to
// files/settings-override.properties (Settings.overrideText); Main.java reads it over the defaults
// file.
// The look (Look.java, Ui.java): the plain ground, a header, one row per setting (its name and
// help line left, its control right: the resolution's segments, switches, the sensitivity's bar,
// the invert's < value >), a footer with the status and Done. Touch: a tap on a row steps it, on a
// segment, an arrow or the bar sets it. Gamepad: the d-pad moves the focus from row to row (a
// ring), left/right change the focused row's value, A steps it (Settings.step), B or Back leaves.
package dev.msr.app;

import android.app.Activity;
import android.os.Bundle;
import android.util.Log;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.Properties;

public final class SettingsScreen extends Activity {
    private static final String TAG = "MSR";
    // The shell's settings file in files/ (Main.settingsFile reads it).
    static final String FILE = "settings.properties";
    // The same rows on a file a build carries: the status line says so instead of "the next time
    // the game starts".
    static final String EXTRA_FOR_BUILD = "forBuild";

    private final boolean de = "de".equals(Locale.getDefault().getLanguage());
    private boolean built;  // the APK carries assets/settings.properties
    private Settings defaults;  // built: the packaged defaults (Settings.overrideText)
    private int resolution, sensitivity, invert, language;
    private boolean aspect, gyro, counter, interpolate;
    private TextView status;
    private final List<Row> rows = new ArrayList<>();
    private Row sensRow, invertRow;
    private View first;  // what A presses while nothing has the focus

    // One setting's row: the gamepad's unit. step(dir) is left/right (-1, +1), press() is A or a tap.
    private abstract class Row {
        final LinearLayout view;
        final View below;  // the line under it
        final TextView label, help;

        Row(LinearLayout to, String name, String helpLine, boolean sub) {
            view = new LinearLayout(SettingsScreen.this);
            view.setOrientation(LinearLayout.HORIZONTAL);
            view.setGravity(Gravity.CENTER_VERTICAL);
            final int v = Ui.dp(SettingsScreen.this, sub ? 6 : 7);
            view.setPadding(Ui.dp(SettingsScreen.this, sub ? 36 : 12), v, Ui.dp(SettingsScreen.this, 12), v);
            view.setBackground(Ui.rowBackground(SettingsScreen.this));
            view.setDefaultFocusHighlightEnabled(false);  // the row's own ring is the focus
            view.setFocusable(true);
            view.setTag(this);
            view.setOnClickListener(x -> {
                press();
                changed();
            });
            final LinearLayout words = new LinearLayout(SettingsScreen.this);
            words.setOrientation(LinearLayout.VERTICAL);
            label = Ui.text(SettingsScreen.this, name, sub ? Look.SUB_SP : Look.LABEL_SP,
                            sub ? Look.BODY : Look.TEXT, Ui.SANS);
            words.addView(label);
            help = helpLine == null ? null
                 : Ui.text(SettingsScreen.this, helpLine, Look.HELP_SP, Look.DIM, Ui.SANS);
            if (help != null) {
                help.setLineSpacing(0, 1.15f);
                words.addView(help, Ui.lp(Ui.MATCH, Ui.WRAP, Ui.dp(SettingsScreen.this, 2)));
            }
            view.addView(words, new LinearLayout.LayoutParams(0, Ui.WRAP, 1f));
            to.addView(view, new LinearLayout.LayoutParams(Ui.MATCH, Ui.WRAP));
            below = Ui.line(SettingsScreen.this, Look.ROW_LINE);
            to.addView(below, new LinearLayout.LayoutParams(Ui.MATCH, Ui.dp(SettingsScreen.this, 1)));
            rows.add(this);
            if (first == null) first = view;
        }

        // The control at the row's right.
        void control(View c) {
            final LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(Ui.WRAP, Ui.WRAP);
            p.leftMargin = Ui.dp(SettingsScreen.this, 16);
            view.addView(c, p);
        }

        void shown(boolean shown) {
            view.setVisibility(shown ? View.VISIBLE : View.GONE);
            below.setVisibility(shown ? View.VISIBLE : View.GONE);
        }

        abstract void step(int dir);

        abstract void press();

        abstract void update();
    }

    // An on/off setting: left off, right on, A toggles.
    private final class SwitchRow extends Row {
        private final FrameLayout sw;
        private final java.util.function.Supplier<Boolean> get;
        private final java.util.function.Consumer<Boolean> set;
        private final String key;

        SwitchRow(LinearLayout to, String key, java.util.function.Supplier<Boolean> get,
                  java.util.function.Consumer<Boolean> set) {
            super(to, SettingsText.get(key, de), SettingsText.get(key + "_help", de), false);
            this.get = get;
            this.set = set;
            sw = Ui.switchView(SettingsScreen.this);
            this.key = key;
            final LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(Ui.dp(SettingsScreen.this, 44),
                                                                              Ui.dp(SettingsScreen.this, 24));
            p.leftMargin = Ui.dp(SettingsScreen.this, 16);
            view.addView(sw, p);
        }

        @Override void step(int dir) {
            set.accept(dir > 0);
        }

        @Override void press() {
            set.accept(!get.get());
        }

        @Override void update() {
            Ui.setSwitch(SettingsScreen.this, sw, get.get(), false);
            sw.setContentDescription(SettingsText.get(key, de) + ": "
                                     + SettingsText.get(get.get() ? "on" : "off", de));
        }
    }

    // A setting of `count` values shown as < value >: left/right move it one place and stop at
    // its ends, A moves it one place right and wraps.
    private final class ChoiceRow extends Row {
        private final TextView value = Ui.text(SettingsScreen.this, "", 14, Look.ACCENT_DARK, Ui.MONO);
        private final TextView left = Ui.text(SettingsScreen.this, "‹", 22, Look.ACCENT_DARK, Ui.SANS);
        private final TextView right = Ui.text(SettingsScreen.this, "›", 22, Look.ACCENT_DARK, Ui.SANS);
        private final int count;
        private final java.util.function.IntSupplier get;
        private final java.util.function.IntConsumer set;
        private final java.util.function.IntFunction<String> label;

        ChoiceRow(LinearLayout to, String key, String help, boolean sub, int count,
                  java.util.function.IntSupplier get, java.util.function.IntConsumer set,
                  java.util.function.IntFunction<String> label) {
            super(to, SettingsText.get(key, de), help, sub);
            this.count = count;
            this.get = get;
            this.set = set;
            this.label = label;
            final LinearLayout box = new LinearLayout(SettingsScreen.this);
            box.setOrientation(LinearLayout.HORIZONTAL);
            box.setGravity(Gravity.CENTER_VERTICAL);
            for (TextView arrow : new TextView[] {left, right}) {
                arrow.setGravity(Gravity.CENTER);
                arrow.setPadding(Ui.dp(SettingsScreen.this, 6), 0, Ui.dp(SettingsScreen.this, 6), 0);
            }
            left.setOnClickListener(x -> {
                step(-1);
                changed();
            });
            right.setOnClickListener(x -> {
                step(1);
                changed();
            });
            left.setFocusable(false);  // touch only; the d-pad's unit is the row
            right.setFocusable(false);
            value.setGravity(Gravity.CENTER);
            box.addView(left);
            box.addView(value, new LinearLayout.LayoutParams(Ui.dp(SettingsScreen.this, 128), Ui.WRAP));
            box.addView(right);
            control(box);
        }

        @Override void step(int dir) {
            set.accept(Settings.step(get.getAsInt(), count, dir, false));
        }

        @Override void press() {
            set.accept(Settings.step(get.getAsInt(), count, 1, true));
        }

        @Override void update() {
            value.setText(label.apply(get.getAsInt()));
        }
    }

    private boolean defaultsFile() throws IOException {
        for (String f : getAssets().list("")) if (f.equals(FILE)) return true;
        return false;
    }

    // The values the screen starts from: in a packaged APK the defaults file with the player's
    // overrides over it (Settings.forStart, as the game's start reads them), else the shell's own
    // file, else Settings' defaults. A file Settings refuses shows the defaults and says why; a
    // refused override file shows the defaults and why, and is replaced only by the player's next
    // change here (the one way a player can mend it).
    private String load() {
        Properties p = null;
        String why = null;
        InputStream over = null;
        final StringBuilder refused = new StringBuilder();
        try {
            built = defaultsFile();
            if (built) {
                p = new Properties();
                try (InputStream in = getAssets().open(FILE)) {
                    p.load(in);
                }
                final File o = new File(getFilesDir(), Settings.OVERRIDE_FILE);
                if (o.isFile()) {
                    try {
                        over = new FileInputStream(o);
                    } catch (IOException x) {
                        refused.append(Settings.OVERRIDE_FILE + ": cannot be opened: " + x.getMessage());
                    }
                }
            } else {
                final File f = new File(getFilesDir(), FILE);
                if (f.isFile()) {
                    p = new Properties();
                    try (InputStream in = new FileInputStream(f)) {
                        p.load(in);
                    }
                }
            }
        } catch (IOException x) {
            why = x.getMessage();
            p = null;
        }
        Settings s;
        try {
            defaults = Settings.resolve(null, p);
            s = Settings.forStart(null, built, p, over, refused);
            if (refused.length() > 0) why = refused.toString();
        } catch (Settings.Refused r) {
            why = r.getMessage();
            try {
                s = defaults = Settings.resolve(null, null);
            } catch (Settings.Refused never) {
                throw new IllegalStateException(never);
            }
        } finally {
            try {
                if (over != null) over.close();
            } catch (IOException ignored) {
                // read already, or refused by name above
            }
        }
        resolution = s.resolution();
        aspect = s.aspect();
        gyro = s.get("gyro") != 0;
        // On the screen's scale (the file allows 1-1000; overrideText compares on it).
        sensitivity = s.sensitivity();
        invert = s.get("gyroinvert") & 3;
        counter = s.get("counter") != 0;
        interpolate = s.get("interpolate") != 0;
        language = s.get("lang");
        written = null;
        Log.i(TAG, "settings screen: " + (built ? "the defaults file with the player's overrides" : "the shell's file")
                   + "; " + s.describe());
        return why;
    }

    // The whole file (built: the override file) through its .tmp, synced, renamed (never half written); not
    // again while the values are those it last wrote (left on a switch already off, the end of
    // the segments). null after each load: the first change writes, also over a file whose values
    // the screen clamped or snapped.
    private String written;

    private void save() {
        final String text = built
                ? Settings.overrideText(defaults, resolution, aspect, gyro, sensitivity,
                                        invert, counter, language, interpolate)
                : Settings.fileText(resolution, aspect, gyro, sensitivity,
                                        invert, counter, language, interpolate);
        if (text.equals(written)) return;
        final String name = built ? Settings.OVERRIDE_FILE : FILE;
        final File tmp = new File(getFilesDir(), name + ".tmp");
        try {
            try (FileOutputStream out = new FileOutputStream(tmp)) {
                out.write(text.getBytes(StandardCharsets.UTF_8));
                out.getFD().sync();
            }
            if (!tmp.renameTo(new File(getFilesDir(), name))) {
                throw new IOException("cannot rename " + tmp.getName());
            }
            written = text;
            Log.i(TAG, "settings screen: saved " + name + ": " + text.replace('\n', ' ').trim());
            status.setText(SettingsText.get(savedLine(), de));
        } catch (IOException x) {
            Log.e(TAG, "settings screen: not saved: " + x.getMessage());
            status.setText(SettingsText.get("not_saved", de) + x.getMessage());
        }
    }

    private String savedLine() {
        if (built) return "builder_defaults";
        return getIntent().getBooleanExtra(EXTRA_FOR_BUILD, false) ? "next_build" : "next_start";
    }

    private void changed() {
        show();
        save();
    }

    private void show() {
        for (Row r : rows) r.update();
        sensRow.shown(gyro);
        invertRow.shown(gyro);
    }

    // Back on the screen (another screen may have saved meanwhile): the file is read again, so a
    // press here never reverts newer settings.
    @Override
    protected void onResume() {
        super.onResume();
        if (status == null) return;
        final String why = load();
        show();
        if (why != null) status.setText(why);
    }

    @Override
    @SuppressWarnings("deprecation")
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
        final String why = load();

        final LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackground(Ui.stone(this));
        root.addView(Ui.header(this, SettingsText.get("title", de), Look.HEADER_TITLE_SP),
                     new LinearLayout.LayoutParams(Ui.MATCH, Ui.dp(this, Look.HEADER_H)));
        root.addView(Ui.line(this, Look.HEADER_LINE), new LinearLayout.LayoutParams(Ui.MATCH, Ui.dp(this, 1)));

        final LinearLayout list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL);
        list.setPadding(Ui.dp(this, 12), Ui.dp(this, 8), Ui.dp(this, 12), Ui.dp(this, 8));
        final ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(Look.ROWS);
        scroll.setFocusable(false);
        scroll.addView(list);
        root.addView(scroll, new LinearLayout.LayoutParams(Ui.MATCH, 0, 1f));

        // Resolution: three segments, 2x, Panel, 3DS.
        new Row(list, SettingsText.get("resolution", de), SettingsText.get("resolution_help", de), false) {
            private final TextView[] seg = new TextView[Settings.RESOLUTIONS.length];

            {
                final LinearLayout segs = new LinearLayout(SettingsScreen.this);
                segs.setOrientation(LinearLayout.HORIZONTAL);
                for (int i = 0; i < seg.length; ++i) {
                    final int value = Settings.RESOLUTIONS[i];
                    seg[i] = Ui.segmentView(SettingsScreen.this, SettingsText.resolutionLabel(value));
                    seg[i].setOnClickListener(x -> {
                        resolution = value;
                        changed();
                    });
                    seg[i].setFocusable(false);  // a click listener made it focusable: the row is
                    final LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(Ui.WRAP, Ui.WRAP);
                    if (i > 0) p.leftMargin = Ui.dp(SettingsScreen.this, 4);
                    segs.addView(seg[i], p);
                }
                control(segs);
            }

            @Override void step(int dir) {
                resolution = Settings.RESOLUTIONS[Settings.step(Settings.resolutionIndex(resolution),
                                                                seg.length, dir, false)];
            }

            @Override void press() {
                resolution = Settings.RESOLUTIONS[Settings.step(Settings.resolutionIndex(resolution),
                                                                seg.length, 1, true)];
            }

            @Override void update() {
                for (int i = 0; i < seg.length; ++i) {
                    Ui.segment(SettingsScreen.this, seg[i], Settings.RESOLUTIONS[i] == resolution, false);
                }
            }
        };
        new SwitchRow(list, "aspect", () -> aspect, v -> aspect = v);
        new SwitchRow(list, "gyro", () -> gyro, v -> gyro = v);

        // Sensitivity: the bar and its value; a sub-row of aim by motion.
        sensRow = new Row(list, SettingsText.get("sens", de), null, true) {
            private final SeekBar bar = Ui.bar(SettingsScreen.this);
            private final TextView value = Ui.text(SettingsScreen.this, "", 14, Look.ACCENT_DARK, Ui.MONO);

            {
                bar.setMax((Settings.SENS_MAX - Settings.SENS_MIN) / Settings.SENS_STEP);
                bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
                    @Override public void onProgressChanged(SeekBar b, int v, boolean user) {
                        if (!user) return;
                        sensitivity = Settings.SENS_MIN + v * Settings.SENS_STEP;
                        show();
                    }
                    @Override public void onStartTrackingTouch(SeekBar b) { }
                    @Override public void onStopTrackingTouch(SeekBar b) { save(); }
                });
                final LinearLayout box = new LinearLayout(SettingsScreen.this);
                box.setOrientation(LinearLayout.HORIZONTAL);
                box.setGravity(Gravity.CENTER_VERTICAL);
                box.addView(bar, new LinearLayout.LayoutParams(Ui.dp(SettingsScreen.this, 168),
                                                               Ui.dp(SettingsScreen.this, 28)));
                value.setGravity(Gravity.END);
                box.addView(value, new LinearLayout.LayoutParams(Ui.dp(SettingsScreen.this, 56), Ui.WRAP));
                control(box);
            }

            @Override void step(int dir) {
                sensitivity = Settings.sensStep(sensitivity, dir);
            }

            @Override void press() {
                // A on the bar does nothing (left/right move it).
            }

            @Override void update() {
                final int v = Math.max(Settings.SENS_MIN, Math.min(Settings.SENS_MAX, sensitivity));
                bar.setProgress((v - Settings.SENS_MIN) / Settings.SENS_STEP);
                value.setText(sensitivity + " %");
            }
        };

        // Invert: < value >, four values (four segments do not fit beside the name).
        invertRow = new ChoiceRow(list, "invert", null, true, 4, () -> invert, v -> invert = v,
                                  v -> SettingsText.invertLabel(v, de));
        new SwitchRow(list, "interpolate", () -> interpolate, v -> interpolate = v);
        new SwitchRow(list, "counter", () -> counter, v -> counter = v);
        // The game's language: the device's, or one of the title's six (Settings.LANGUAGES).
        new ChoiceRow(list, "language", SettingsText.get("language_help", de), false,
                      Settings.LANGUAGES.length,
                      () -> Settings.languageIndex(language),
                      v -> language = Settings.LANGUAGES[v],
                      v -> SettingsText.languageLabel(Settings.LANGUAGES[v], de));

        // The footer: the status and Done.
        root.addView(Ui.line(this, Look.HEADER_LINE), new LinearLayout.LayoutParams(Ui.MATCH, Ui.dp(this, 1)));
        final LinearLayout footer = new LinearLayout(this);
        footer.setOrientation(LinearLayout.HORIZONTAL);
        footer.setGravity(Gravity.CENTER_VERTICAL);
        footer.setBackgroundColor(Look.FOOTER);
        footer.setPadding(Ui.dp(this, 16), 0, Ui.dp(this, 16) - Ui.ringInset(this), 0);
        status = Ui.text(this, SettingsText.get(savedLine(), de), Look.STATUS_SP,
                         Look.BODY, Ui.SANS);
        status.setLineSpacing(0, 1.15f);
        if (why != null) status.setText(why + "\n" + status.getText());
        footer.addView(status, new LinearLayout.LayoutParams(0, Ui.WRAP, 1f));
        final Button done = Ui.button(this, SettingsText.get("done", de), true);
        done.setOnClickListener(v -> finish());
        final LinearLayout.LayoutParams dp = new LinearLayout.LayoutParams(Ui.WRAP, Ui.WRAP);
        dp.leftMargin = Ui.dp(this, 14) - Ui.ringInset(this);
        footer.addView(done, dp);
        root.addView(footer, new LinearLayout.LayoutParams(Ui.MATCH, Ui.dp(this, Look.FOOTER_H)));
        if (first == null) first = done;

        show();
        setContentView(root);
    }

    // The first row takes the focus once the window has it: in onCreate the views are not attached
    // yet, the row's requestFocus fails, and Android's own pick was Done (RG DS). In
    // touch mode nothing shows a focus; A then presses `first` (dispatchKeyEvent).
    private boolean focusPlaced;

    @Override
    public void onWindowFocusChanged(boolean has) {
        super.onWindowFocusChanged(has);
        if (!has || focusPlaced) return;
        focusPlaced = true;
        first.requestFocus();
    }

    // The gamepad. A presses the focused row or button, or the first one while nothing has the
    // focus: a launch by touch leaves touch mode on, which the gamepad's buttons do not end, and
    // the focus then sits nowhere (RG DS: A did nothing). Left/right change the
    // focused row (the bar saves when the key is let go, so a held key writes once). B leaves.
    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        final int code = e.getKeyCode();
        final View f = getCurrentFocus();
        final Row row = f != null && f.getTag() instanceof Row ? (Row) f.getTag() : null;
        if (code == KeyEvent.KEYCODE_BUTTON_A) {
            if (e.getAction() == KeyEvent.ACTION_UP) {
                if (row != null || f instanceof Button) f.performClick();
                else first.performClick();
            }
            return true;
        }
        if (code == KeyEvent.KEYCODE_BUTTON_B) {
            if (e.getAction() == KeyEvent.ACTION_UP) finish();
            return true;
        }
        if (row != null && (code == KeyEvent.KEYCODE_DPAD_LEFT || code == KeyEvent.KEYCODE_DPAD_RIGHT)) {
            final boolean bar = row == sensRow;
            if (e.getAction() == KeyEvent.ACTION_DOWN && (bar || e.getRepeatCount() == 0)) {
                row.step(code == KeyEvent.KEYCODE_DPAD_RIGHT ? 1 : -1);
                show();
                if (!bar) save();
            } else if (e.getAction() == KeyEvent.ACTION_UP && bar) {
                save();
            }
            return true;
        }
        return super.dispatchKeyEvent(e);
    }
}
