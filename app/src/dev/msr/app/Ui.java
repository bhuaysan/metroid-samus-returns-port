// The views of the app's own screens on the RG DS in the look of Look.java: the plain ground,
// the panels, a button with the gamepad's focus ring, the settings' segments, switch, bar and
// stepper, and our own small pictures (the header's icon, a folder, a check, a lock), drawn here,
// none from a file.
package dev.msr.app;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.graphics.drawable.ClipDrawable;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.InsetDrawable;
import android.graphics.drawable.LayerDrawable;
import android.graphics.drawable.StateListDrawable;
import android.os.Build;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.TextView;


final class Ui {
    private Ui() {
    }

    static final Typeface SANS = Typeface.SANS_SERIF;
    static final Typeface SANS_BOLD = Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD);
    static final Typeface MONO = Typeface.MONOSPACE;
    static final int MATCH = LinearLayout.LayoutParams.MATCH_PARENT;
    static final int WRAP = LinearLayout.LayoutParams.WRAP_CONTENT;

    static int dp(Context c, float v) {
        return Math.round(v * c.getResources().getDisplayMetrics().density);
    }

    // The plain ground under the panels.
    static Drawable stone(Context c) {
        return new ColorDrawable(Look.GROUND);
    }

    static GradientDrawable rect(Context c, int fill, float radius, float stroke, int strokeColor) {
        final GradientDrawable g = new GradientDrawable();
        g.setColor(fill);
        g.setCornerRadius(dp(c, radius));
        if (stroke > 0) g.setStroke(Math.max(1, dp(c, stroke)), strokeColor);
        return g;
    }

    static TextView text(Context c, String s, float sp, int color, Typeface face) {
        final TextView t = new TextView(c);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(color);
        t.setTypeface(face);
        return t;
    }

    static LinearLayout.LayoutParams lp(int w, int h, float weight) {
        return new LinearLayout.LayoutParams(w, h, weight);
    }

    static LinearLayout.LayoutParams lp(int w, int h, int top) {
        final LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(w, h);
        p.topMargin = top;
        return p;
    }

    // --- buttons: a body inset by the ring and its gap, the ring only while focused ---------------
    // The inset is always there, so the focus never moves a button or its neighbours.
    static int ringInset(Context c) {
        return dp(c, Look.RING + Look.RING_GAP);
    }

    // The ring around a focused body: the ring, a white gap, the body (LayerDrawable, full size).
    static Drawable ringed(Context c, Drawable focusedBody, float radius) {
        final int ring = dp(c, Look.RING), inset = ringInset(c);
        return new LayerDrawable(new Drawable[] {
                rect(c, Look.ACCENT_DARK, radius + Look.RING + Look.RING_GAP, 0, 0),
                new InsetDrawable(rect(c, 0xFFFFFFFF, radius + Look.RING_GAP, 0, 0), ring),
                new InsetDrawable(focusedBody, inset)});
    }

    // One flat state list (pressed, focused, rest): View draws Android's own focus highlight
    // over a background that names no focused state at its top level (API 26+), which showed a
    // second, light green line outside the ring on the RG DS.
    static Drawable buttonBackground(Context c, boolean primary) {
        final Drawable body = primary ? rect(c, Look.ACCENT, 4, 0, 0) : rect(c, Look.CONTROL, 4, 1, Look.OUTLINE);
        final Drawable focused = primary ? rect(c, Look.ACCENT, 4, 0, 0)
                                         : rect(c, Look.ACCENT_TINT, 4, 1, Look.ACCENT_DARK);
        final Drawable pressed = primary ? rect(c, Look.ACCENT_DARK, 4, 0, 0)
                                         : rect(c, Look.ACCENT_TINT, 4, 1, Look.OUTLINE);
        final int inset = ringInset(c);
        final StateListDrawable s = new StateListDrawable();
        s.addState(new int[] {android.R.attr.state_pressed}, new InsetDrawable(pressed, inset));
        s.addState(new int[] {android.R.attr.state_focused}, ringed(c, focused, 4));
        s.addState(new int[] {}, new InsetDrawable(body, inset));
        return s;
    }

    // A button of the mockup: 48 dp tall inside its ring's room, the primary one filled with the
    // accent, a secondary one outlined.
    static Button button(Context c, CharSequence label, boolean primary) {
        final Button b = new Button(c);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(Look.BUTTON_SP);
        b.setTypeface(primary ? SANS_BOLD : SANS);
        b.setTextColor(primary ? Look.ON_ACCENT : Look.TEXT);
        b.setBackground(buttonBackground(c, primary));
        b.setStateListAnimator(null);  // no raised shadow under the flat body
        b.setDefaultFocusHighlightEnabled(false);  // the ring is the focus (buttonBackground)
        final int inset = ringInset(c), side = dp(c, 18);
        b.setPadding(inset + side, inset, inset + side, inset);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setMinHeight(dp(c, Look.BUTTON_H) + 2 * inset);
        b.setMinimumHeight(dp(c, Look.BUTTON_H) + 2 * inset);
        return b;
    }

    // --- the header: our icon and a title on a see-through bar, a line under it --------------------
    static LinearLayout header(Context c, String title, float sp) {
        final LinearLayout h = new LinearLayout(c);
        h.setOrientation(LinearLayout.HORIZONTAL);
        h.setGravity(Gravity.CENTER_VERTICAL);
        h.setPadding(dp(c, 16), 0, dp(c, 16), 0);
        h.setBackgroundColor(Look.HEADER);
        final ImageView icon = new ImageView(c);
        icon.setImageDrawable(new Glyph(c, Glyph.ICON));
        final LinearLayout.LayoutParams ip = lp(dp(c, 26), dp(c, 26), 0f);
        ip.rightMargin = dp(c, 10);
        h.addView(icon, ip);
        final TextView t = text(c, title, sp, Look.TEXT, SANS_BOLD);
        t.setSingleLine(true);
        h.addView(t, lp(0, WRAP, 1f));
        return h;
    }

    static View line(Context c, int color) {
        final View v = new View(c);
        v.setBackgroundColor(color);
        return v;
    }

    // --- the settings' controls ---------------------------------------------------------------------
    // A row: the gamepad's unit (focusable, A and left/right act on it), its ring and tint while
    // focused, a line under it.
    static Drawable rowBackground(Context c) {
        final StateListDrawable s = new StateListDrawable();
        s.addState(new int[] {android.R.attr.state_focused},
                   rect(c, Look.ACCENT_TINT, 4, 2, Look.ACCENT_DARK));
        s.addState(new int[] {android.R.attr.state_pressed}, rect(c, Look.ACCENT_TINT, 4, 0, 0));
        s.addState(new int[] {}, new ColorDrawable(0));
        return s;
    }

    // One choice of a segmented control: the chosen one outlined in the accent.
    static void segment(Context c, TextView t, boolean chosen, boolean readOnly) {
        t.setBackground(chosen ? rect(c, Look.alpha(Look.ACCENT, 0.10), 3, 1, Look.ACCENT)
                               : rect(c, 0, 3, 1, 0));
        t.setTextColor(readOnly ? Look.FAINT : chosen ? Look.ACCENT_DARK : Look.DIM);
    }

    static TextView segmentView(Context c, String label) {
        final TextView t = text(c, label, 13, Look.DIM, MONO);
        t.setGravity(Gravity.CENTER);
        t.setPadding(dp(c, 10), 0, dp(c, 10), 0);
        t.setMinHeight(dp(c, 30));
        return t;
    }

    // A switch: a 44x24 track, the knob at the end while on.
    static FrameLayout switchView(Context c) {
        final FrameLayout f = new FrameLayout(c);
        final View knob = new View(c);
        f.addView(knob, new FrameLayout.LayoutParams(dp(c, 16), dp(c, 16), Gravity.CENTER_VERTICAL));
        return f;
    }

    static void setSwitch(Context c, FrameLayout f, boolean on, boolean readOnly) {
        f.setBackground(rect(c, on ? Look.alpha(Look.ACCENT, 0.30) : Look.CONTROL, 12, 1,
                             on ? Look.ACCENT : Look.SWITCH_OFF_EDGE));
        final View knob = f.getChildAt(0);
        final GradientDrawable k = new GradientDrawable();
        k.setShape(GradientDrawable.OVAL);
        k.setColor(on ? Look.ACCENT : Look.SWITCH_OFF_KNOB);
        knob.setBackground(k);
        final FrameLayout.LayoutParams p = (FrameLayout.LayoutParams) knob.getLayoutParams();
        p.gravity = Gravity.CENTER_VERTICAL | (on ? Gravity.END : Gravity.START);
        p.leftMargin = p.rightMargin = dp(c, 3);
        knob.setLayoutParams(p);
        f.setAlpha(readOnly ? 0.45f : 1f);
    }

    // The sensitivity's bar: a 4 dp line, its filled part the accent, an 18 dp knob. Not focusable:
    // its row takes the focus and moves it with left/right; touch still drags it.
    // A bar's line (the settings' bar, a progress bar): the track and its filled part.
    static Drawable barDrawable(Context c) {
        final GradientDrawable track = rect(c, Look.TRACK, 2, 0, 0);
        final ClipDrawable fill = new ClipDrawable(rect(c, Look.ACCENT, 2, 0, 0), Gravity.START,
                                                   ClipDrawable.HORIZONTAL);
        final LayerDrawable p = new LayerDrawable(new Drawable[] {track, fill});
        p.setId(0, android.R.id.background);
        p.setId(1, android.R.id.progress);
        return p;
    }

    static SeekBar bar(Context c) {
        final SeekBar s = new SeekBar(c);
        s.setProgressDrawable(barDrawable(c));
        final GradientDrawable thumb = new GradientDrawable();
        thumb.setShape(GradientDrawable.OVAL);
        thumb.setColor(Look.ACCENT);
        thumb.setSize(dp(c, 18), dp(c, 18));
        s.setThumb(thumb);
        if (Build.VERSION.SDK_INT >= 29) {
            s.setMinHeight(dp(c, 4));
            s.setMaxHeight(dp(c, 4));
        }
        s.setSplitTrack(false);
        s.setBackground(null);
        s.setFocusable(false);
        s.setPadding(dp(c, 9), 0, dp(c, 9), 0);
        return s;
    }

    // --- our own small pictures, drawn ---------------------------------------------------------------
    static final class Glyph extends Drawable {
        static final int ICON = 0, FOLDER = 1, CHECK = 2, LOCK = 3;
        private final int kind;
        private final float unit;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path path = new Path();

        Glyph(Context c, int kind) {
            this.kind = kind;
            this.unit = c.getResources().getDisplayMetrics().density;
        }

        @Override
        public void draw(Canvas canvas) {
            final Rect b = getBounds();
            final float u = unit;
            canvas.save();
            canvas.translate(b.left, b.top);
            paint.setStrokeCap(Paint.Cap.ROUND);
            paint.setStrokeJoin(Paint.Join.ROUND);
            switch (kind) {
                case ICON: {  // the launcher placeholder's light ring on dark teal
                    paint.setStyle(Paint.Style.FILL);
                    paint.setColor(Look.ICON_GROUND);
                    canvas.drawRoundRect(0, 0, b.width(), b.height(), 5 * u, 5 * u, paint);
                    paint.setStyle(Paint.Style.STROKE);
                    paint.setStrokeWidth(3 * u);
                    paint.setColor(Look.ICON_RING);
                    canvas.drawCircle(b.width() / 2f, b.height() / 2f, 8.5f * u, paint);
                    break;
                }
                case FOLDER: {  // 26x22: a folder's outline
                    paint.setStyle(Paint.Style.STROKE);
                    paint.setStrokeWidth(1.8f * u);
                    paint.setColor(Look.ACCENT);
                    path.reset();
                    path.moveTo(2 * u, 4 * u);
                    path.lineTo(10 * u, 4 * u);
                    path.lineTo(12 * u, 7 * u);
                    path.lineTo(24 * u, 7 * u);
                    path.lineTo(24 * u, 20 * u);
                    path.lineTo(2 * u, 20 * u);
                    path.close();
                    canvas.drawPath(path, paint);
                    break;
                }
                case CHECK: {  // 30x30: a circle and a check
                    paint.setStyle(Paint.Style.STROKE);
                    paint.setStrokeWidth(2 * u);
                    paint.setColor(Look.ACCENT);
                    canvas.drawCircle(15 * u, 15 * u, 14 * u, paint);
                    paint.setStrokeWidth(2.4f * u);
                    paint.setColor(Look.ACCENT_DARK);
                    path.reset();
                    path.moveTo(9 * u, 15.5f * u);
                    path.lineTo(13 * u, 19.5f * u);
                    path.lineTo(21 * u, 10.5f * u);
                    canvas.drawPath(path, paint);
                    break;
                }
                default: {  // LOCK, 16x18
                    paint.setStyle(Paint.Style.STROKE);
                    paint.setStrokeWidth(1.6f * u);
                    paint.setColor(Look.ACCENT_DARK);
                    canvas.drawRoundRect(1.5f * u, 8 * u, 14.5f * u, 17 * u, 1.5f * u, 1.5f * u, paint);
                    path.reset();
                    path.moveTo(4.5f * u, 8 * u);
                    path.lineTo(4.5f * u, 5.5f * u);
                    path.arcTo(4.5f * u, 2 * u, 11.5f * u, 9 * u, 180, 180, false);
                    path.lineTo(11.5f * u, 8 * u);
                    canvas.drawPath(path, paint);
                    break;
                }
            }
            canvas.restore();
        }

        @Override public int getIntrinsicWidth() {
            return Math.round((kind == FOLDER ? 26 : kind == CHECK ? 30 : kind == LOCK ? 16 : 26) * unit);
        }

        @Override public int getIntrinsicHeight() {
            return Math.round((kind == FOLDER ? 22 : kind == CHECK ? 30 : kind == LOCK ? 18 : 26) * unit);
        }

        @Override public void setAlpha(int alpha) {
            paint.setAlpha(alpha);
        }

        @Override public void setColorFilter(ColorFilter f) {
            paint.setColorFilter(f);
        }

        @Override @SuppressWarnings("deprecation")  // abstract in Drawable: every subclass implements it
        public int getOpacity() {
            return PixelFormat.TRANSLUCENT;
        }
    }
}
