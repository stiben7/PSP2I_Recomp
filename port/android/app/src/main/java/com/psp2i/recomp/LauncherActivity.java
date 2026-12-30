package com.psp2i.recomp;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.SystemClock;
import android.provider.Settings;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.ForegroundColorSpan;
import android.text.style.LeadingMarginSpan;
import android.text.style.RelativeSizeSpan;
import android.util.DisplayMetrics;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.IOException;
import java.lang.ref.WeakReference;
import java.util.ArrayList;
import java.util.List;

/* The start screen: poster, menu, and the notice of a new version with its changes. PSP2iActivity is the game itself and can
   still be started directly (front ends, adb). Laid out on a 1920x1080 grid like SetupScreen, scaled. */
public final class LauncherActivity extends Activity {
    private static final int RED = 0xFFD61C29, WHITE = 0xFFF2F2F5, SOFT = 0xFFCFD0D6, DIM = 0xFFA3A6AD, GOLD = 0xFFFFB43A;
    private static final int FILL = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
    private static WeakReference<LauncherActivity> sFront = new WeakReference<>(null);
    private static boolean sChecked;                   // one check for each start of the app
    private static List<UpdateCheck.Release> sAll;     // GitHub's releases, newest first; null until an answer came

    private float u;
    private Typeface font;
    private SharedPreferences prefs;
    private MenuSounds sounds;
    private FrameLayout root, home, over;              // home: poster and menu; over: the open panel, or null
    private ScrollView scroll;                         // the open panel's notes, or null
    private View cameFrom, newTag, playItem;
    private SoundButton soundButton;
    private Runnable panelBack;
    private String version;
    private boolean swap, xbox, colour, ready, checking, quietFocus;
    private long openedAt;
    private boolean[] cancel;
    private UpdateCheck.Release waiting;               // the update that waits for "install unknown apps"

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (PSP2iActivity.running()) { play(); return; }   // the icon was tapped while the game is open: go back to it
        final DisplayMetrics dm = new DisplayMetrics();
        getWindowManager().getDefaultDisplay().getRealMetrics(dm);
        u = Math.min(Math.max(dm.widthPixels, dm.heightPixels) / 1920f, Math.min(dm.widthPixels, dm.heightPixels) / 1080f);
        try { font = Typeface.createFromAsset(getAssets(), "fonts/Michroma-Regular.ttf"); } catch (RuntimeException e) { font = null; }
        prefs = getSharedPreferences("launcher", MODE_PRIVATE);
        sounds = new MenuSounds(this, prefs.getBoolean("sounds", true));
        version = Updater.version(this);
        readGameSettings();
        if (Build.VERSION.SDK_INT >= 28) {
            final WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            getWindow().setAttributes(lp);
        }
        build();
        new Thread(() -> Updater.cleanup(getApplicationContext())).start();
        if (prefs.getBoolean("check", true) && !sChecked) check(false);
        else markNew();
    }

    @Override protected void onResume() {
        super.onResume();
        if (isFinishing()) return;
        sFront = new WeakReference<>(this);
        immersive();
        final UpdateCheck.Release r = waiting;
        waiting = null;
        if (r != null) {
            if (mayInstall()) download(r);
            else message("UPDATE", "Installs from this app are still off, so nothing was changed.");
        }
    }

    @Override public void onWindowFocusChanged(boolean on) { super.onWindowFocusChanged(on); if (on) immersive(); }

    @Override protected void onDestroy() {
        if (cancel != null) cancel[0] = true;
        if (sounds != null) sounds.close();
        super.onDestroy();
    }

    private void immersive() {
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
            | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }

    /* The launcher follows the game's own choices: which button confirms, and how the button signs look. */
    private void readGameSettings() {
        final String data = getSharedPreferences("psp2i", MODE_PRIVATE).getString("data_folder", null);
        if (data == null) return;
        try (BufferedReader in = new BufferedReader(new FileReader(new File(data, "psp2i.ini")))) {
            ready = true;
            for (String l; (l = in.readLine()) != null; ) {
                if (l.startsWith("swap_circle_cross=")) swap = l.startsWith("on", 18);
                else if (l.startsWith("button_type=")) { xbox = l.startsWith("xbox", 12); colour = l.endsWith("_colour"); }
            }
        } catch (IOException e) {
            ready = false;
        }
    }

    /* The right face button confirms, as in the game, until O and X are swapped; before the first setup it is the bottom one, as there. */
    private boolean bottomConfirms() { return !ready || swap; }

    private void play() {
        startActivity(new Intent(this, PSP2iActivity.class));
        finishAndRemoveTask();
        overridePendingTransition(android.R.anim.fade_in, android.R.anim.fade_out);
    }

    // ---- Building blocks ----

    private int px(float v) { return Math.round(v * u); }
    private static LinearLayout.LayoutParams lp(int w, int h) { return new LinearLayout.LayoutParams(w, h); }

    private TextView text(String s, float size, int color) {
        final TextView t = new TextView(this);
        t.setText(s);
        t.setTextColor(color);
        t.setTextSize(TypedValue.COMPLEX_UNIT_PX, size * u);
        if (font != null) t.setTypeface(font);
        t.setIncludeFontPadding(false);
        t.setLineSpacing(0, 1.35f);
        return t;
    }

    private void act(View v, Runnable r) {
        v.setFocusable(true);
        v.setClickable(true);
        v.setSoundEffectsEnabled(false);
        if (Build.VERSION.SDK_INT >= 26) v.setDefaultFocusHighlightEnabled(false);
        v.setOnFocusChangeListener((x, on) -> {
            if (!on) x.setFocusableInTouchMode(false);   // see focus()
            else if (!quietFocus) sounds.play(MenuSounds.MOVE);
        });
        v.setOnClickListener(x -> {
            if (SystemClock.uptimeMillis() - openedAt < 400) return;   // a press meant for what was on screen before
            sounds.play(MenuSounds.CONFIRM);
            r.run();
        });
    }

    private TextView button(String label, float size, float spacing, boolean strong, Runnable r) {
        final TextView b = text(label, size, WHITE);
        b.setSingleLine(true);
        b.setLetterSpacing(spacing);
        b.setGravity(Gravity.CENTER);
        b.setBackground(new Plate(u, strong, true));
        act(b, r);
        return b;
    }

    private void focus(View v) {
        if (v == null) return;
        quietFocus = true;
        v.setFocusableInTouchMode(true);   // so one button is lit after a tap too, and the controller goes on from there
        v.requestFocus();
        quietFocus = false;
    }

    // ---- The home screen ----

    private void build() {
        root = new FrameLayout(this);
        home = new FrameLayout(this);
        root.addView(home, new FrameLayout.LayoutParams(FILL, FILL));
        final PosterView poster = new PosterView(this);
        poster.setPoster(BitmapFactory.decodeResource(getResources(), R.drawable.launcher_poster));
        home.addView(poster, new FrameLayout.LayoutParams(FILL, FILL));

        final ImageView logo = new ImageView(this);
        logo.setImageResource(R.drawable.setup_logo);
        logo.setAdjustViewBounds(true);
        logo.setContentDescription("Phantasy Star Portable 2 Infinity Recomp");
        FrameLayout.LayoutParams f = new FrameLayout.LayoutParams(px(600), WRAP, Gravity.BOTTOM | Gravity.RIGHT);
        f.rightMargin = px(44); f.bottomMargin = px(16);
        home.addView(logo, f);
        final ImageView sega = new ImageView(this);
        sega.setImageResource(R.drawable.launcher_sega);
        sega.setAdjustViewBounds(true);
        sega.setContentDescription("(c) SEGA");
        f = new FrameLayout.LayoutParams(px(184), WRAP, Gravity.BOTTOM | Gravity.LEFT);
        f.leftMargin = px(40); f.bottomMargin = px(38);
        home.addView(sega, f);

        final View stripe = new View(this);
        stripe.setBackgroundColor(RED);
        home.addView(stripe, new FrameLayout.LayoutParams(FILL, px(6), Gravity.TOP));

        final LinearLayout menu = new LinearLayout(this);
        menu.setOrientation(LinearLayout.VERTICAL);
        playItem = item(menu, "PLAY", true, this::play);
        final FrameLayout news = item(menu, "WHAT'S NEW", false, this::whatsNew);
        final TextView tag = text("UPDATE", 15, 0xFF1A0D02);
        tag.setBackgroundColor(GOLD);
        tag.setPadding(px(14), px(9), px(14), px(9));
        f = new FrameLayout.LayoutParams(WRAP, WRAP, Gravity.CENTER_VERTICAL | Gravity.RIGHT);
        f.rightMargin = px(38);
        news.addView(tag, f);
        newTag = tag;
        tag.setVisibility(View.GONE);
        item(menu, "SETTINGS", false, () -> settings(0));
        item(menu, "ABOUT", false, this::about);
        final TextView ver = text("Unofficial remaster  \u00B7  Version " + UpdateCheck.text(version), 15, DIM);
        final LinearLayout.LayoutParams p = lp(WRAP, WRAP);
        p.topMargin = px(14); p.leftMargin = px(6);
        menu.addView(ver, p);
        f = new FrameLayout.LayoutParams(px(528), WRAP, Gravity.CENTER_VERTICAL | Gravity.LEFT);
        f.leftMargin = px(112); f.bottomMargin = px(20);
        home.addView(menu, f);

        soundButton = new SoundButton(this);
        act(soundButton, () -> { setSounds(!sounds.on); });
        f = new FrameLayout.LayoutParams(px(88), px(76), Gravity.TOP | Gravity.RIGHT);
        f.rightMargin = px(70); f.topMargin = px(46);
        home.addView(soundButton, f);

        final LinearLayout keys = new LinearLayout(this);
        keys.setGravity(Gravity.CENTER_VERTICAL);
        final boolean bottom = bottomConfirms();
        for (int k = 0; k < 2; k++) {
            LinearLayout.LayoutParams q = lp(px(38), px(38));
            q.leftMargin = px(k == 0 ? 0 : 30);
            keys.addView(new Sign(this, (k == 0) == bottom), q);
            final TextView t = text(k == 0 ? "Choose" : "Back", 17, SOFT);
            q = lp(WRAP, WRAP);
            q.leftMargin = px(12);
            keys.addView(t, q);
        }
        f = new FrameLayout.LayoutParams(WRAP, WRAP, Gravity.BOTTOM | Gravity.LEFT);
        f.leftMargin = px(272); f.bottomMargin = px(38);
        home.addView(keys, f);

        setContentView(root);
        focus(playItem);
    }

    private FrameLayout item(LinearLayout menu, String label, boolean strong, Runnable r) {
        final FrameLayout b = new FrameLayout(this);
        b.setBackground(new Plate(u, strong, true));
        b.setContentDescription(label);
        final TextView t = text(label, strong ? 32 : 22, WHITE);
        t.setLetterSpacing(strong ? 0.25f : 0.16f);
        final FrameLayout.LayoutParams f = new FrameLayout.LayoutParams(WRAP, WRAP, Gravity.CENTER_VERTICAL | Gravity.LEFT);
        f.leftMargin = px(42);
        b.addView(t, f);
        act(b, r);
        final LinearLayout.LayoutParams p = lp(FILL, px(strong ? 104 : 84));
        p.bottomMargin = px(12);
        menu.addView(b, p);
        return b;
    }

    /* the face buttons in the player's chosen look: PS or Xbox signs, white or in colour */
    private final class Sign extends View {
        private final boolean bottom;
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        Sign(Context c, boolean bottom) { super(c); this.bottom = bottom; }
        @Override protected void onDraw(Canvas cv) {
            final float s = getWidth() / 40f, c = getWidth() / 2f;
            final int ink = !colour ? WHITE : xbox ? (bottom ? 0xFF6BC74D : 0xFFED544A) : bottom ? 0xFF6EA1F5 : 0xFFED4F4F;
            p.setStyle(Paint.Style.FILL); p.setColor(0xFF141416); cv.drawCircle(c, c, 18 * s, p);
            p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(2 * s); p.setColor(0xFF8B8E96); cv.drawCircle(c, c, 18 * s, p);
            p.setColor(ink); p.setStrokeWidth(3 * s); p.setStrokeCap(Paint.Cap.ROUND);
            if (xbox) {
                p.setStyle(Paint.Style.FILL); p.setTextAlign(Paint.Align.CENTER); p.setTypeface(Typeface.DEFAULT_BOLD); p.setTextSize(23 * s);
                cv.drawText(bottom ? "A" : "B", c, c + 8.2f * s, p);
            } else if (bottom) {
                cv.drawLine(13 * s, 13 * s, 27 * s, 27 * s, p); cv.drawLine(27 * s, 13 * s, 13 * s, 27 * s, p);
            } else cv.drawCircle(c, c, 8.5f * s, p);
        }
    }

    private final class SoundButton extends View {
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path speaker = new Path();
        SoundButton(Context c) {
            super(c);
            setBackground(new Plate(u, false, false));
            speaker.moveTo(-17, -6); speaker.lineTo(-10, -6); speaker.lineTo(-2, -13); speaker.lineTo(-2, 13); speaker.lineTo(-10, 6); speaker.lineTo(-17, 6); speaker.close();
            label();
        }
        void label() { setContentDescription(sounds.on ? "Menu sounds are on" : "Menu sounds are off"); invalidate(); }
        @Override protected void onDraw(Canvas c) {
            c.translate(getWidth() / 2f, getHeight() / 2f);
            c.scale(u, u);
            p.setStyle(Paint.Style.FILL); p.setColor(sounds.on ? WHITE : DIM); c.drawPath(speaker, p);
            p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(3.4f); p.setStrokeCap(Paint.Cap.ROUND);
            if (sounds.on) {
                p.setColor(0xFFFFC46A);
                c.drawArc(-6, -9, 12, 9, -50, 100, false, p);
                c.drawArc(-10, -16, 20, 16, -50, 100, false, p);
            } else { c.drawLine(6, -6, 18, 6, p); c.drawLine(18, -6, 6, 6, p); }
        }
    }

    private void setSounds(boolean on) {
        sounds.on = on;
        prefs.edit().putBoolean("sounds", on).apply();
        sounds.play(MenuSounds.CONFIRM);
        soundButton.label();
    }

    // ---- Panels ----

    /* A panel over the dimmed home screen. Returns its column for the content; height 0: as high as the content. */
    private LinearLayout panel(String title, String side, int width, int height, Runnable back) {
        if (over == null) cameFrom = getCurrentFocus(); else root.removeView(over);
        openedAt = SystemClock.uptimeMillis();
        scroll = null;
        panelBack = back;
        over = new FrameLayout(this);
        over.setBackgroundColor(0x9E060506);
        over.setClickable(true);   // taps do not reach the menu below
        over.setFocusable(false);
        final LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        final GradientDrawable g = new GradientDrawable();
        g.setColor(0xF7141215);
        g.setStroke(px(2), 0xFF5A3035);
        box.setBackground(g);
        box.setPadding(px(2), px(2), px(2), px(2));
        final LinearLayout head = new LinearLayout(this);
        head.setGravity(Gravity.CENTER_VERTICAL);
        head.setPadding(px(44), 0, px(44), 0);
        head.setBackground(new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, new int[] { 0x59D61C29, 0x10D61C29, 0x00D61C29 }));
        final View mark = new View(this);
        mark.setBackgroundColor(RED);
        head.addView(mark, lp(px(6), px(44)));
        final TextView t = text(title, 29, WHITE);
        t.setLetterSpacing(0.08f);
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, WRAP, 1f);
        p.leftMargin = px(24);
        head.addView(t, p);
        if (side != null) head.addView(text(side, 18, 0xFFB9BBC2));
        box.addView(head, lp(FILL, px(100)));
        final View line = new View(this);
        line.setBackgroundColor(0xFF43292D);
        box.addView(line, lp(FILL, px(2)));
        over.addView(box, new FrameLayout.LayoutParams(px(width), height > 0 ? px(height) : WRAP, Gravity.CENTER));
        root.addView(over, new FrameLayout.LayoutParams(FILL, FILL));
        home.setDescendantFocusability(ViewGroup.FOCUS_BLOCK_DESCENDANTS);   // the d-pad stays in the panel
        return box;
    }

    private void close() {
        if (over == null) return;
        home.setDescendantFocusability(ViewGroup.FOCUS_BEFORE_DESCENDANTS);
        root.removeView(over);
        over = null;
        scroll = null;
        panelBack = null;
        focus(cameFrom != null ? cameFrom : playItem);
    }

    private LinearLayout buttons(LinearLayout box) {
        final LinearLayout row = new LinearLayout(this);
        row.setPadding(px(40), px(14), px(40), px(28));
        box.addView(row, lp(FILL, WRAP));
        return row;
    }

    private View add(LinearLayout row, String label, boolean strong, Runnable r) {
        final TextView b = button(label, strong ? 22 : 19, strong ? 0.16f : 0.1f, strong, r);
        final LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, px(84), strong ? 1.5f : 1f);
        p.leftMargin = row.getChildCount() > 0 ? px(16) : 0;
        row.addView(b, p);
        return b;
    }

    private void notes(LinearLayout box, CharSequence s) {
        scroll = new ScrollView(this);
        scroll.setFocusable(false);
        final TextView t = text("", 18, SOFT);
        t.setText(s);
        t.setLineSpacing(0, 1.6f);
        t.setPadding(px(46), px(28), px(46), px(18));
        scroll.addView(t);
        box.addView(scroll, new LinearLayout.LayoutParams(FILL, 0, 1f));
    }

    private void message(String title, String words) {
        final LinearLayout box = panel(title, null, 1000, 0, this::close);
        final TextView t = text(words, 19, SOFT);
        t.setLineSpacing(0, 1.6f);
        t.setPadding(px(46), px(36), px(46), px(26));
        box.addView(t, lp(FILL, WRAP));
        focus(add(buttons(box), "OK", true, this::close));
    }

    private void settings(int at) {
        final LinearLayout box = panel("SETTINGS", null, 1200, 0, this::close);
        final View[] rows = {
            row(box, "Menu sounds", "The game's own, saved from your copy the first time you play", onOff(sounds.on), () -> { setSounds(!sounds.on); settings(0); }),
            row(box, "Check for updates", "When the app starts. Nothing is downloaded until you choose Update", onOff(prefs.getBoolean("check", true)), () -> flip("check", true, 1)),
            row(box, "Test builds", "Also offer early versions for testing. They can have bugs", onOff(prefs.getBoolean("tests", false)), () -> flip("tests", false, 2)),
            row(box, "Check now", "You have version " + UpdateCheck.text(version), "\u203A", () -> check(true)) };
        final TextView t = text("Graphics, controls, audio and mods are in the game's own settings menu.", 15, DIM);
        t.setPadding(px(42), px(26), px(42), px(26));
        box.addView(t, lp(FILL, WRAP));
        focus(rows[at]);
    }

    private static String onOff(boolean on) { return on ? "ON" : "OFF"; }

    private void flip(String key, boolean def, int at) {
        prefs.edit().putBoolean(key, !prefs.getBoolean(key, def)).apply();
        markNew();
        settings(at);
    }

    private View row(LinearLayout box, String title, String words, String value, Runnable r) {
        final LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(px(42), 0, px(42), 0);
        final GradientDrawable lit = new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, new int[] { 0x73D61C29, 0x1FD61C29 });
        lit.setStroke(px(2), 0xFFFF6A5A);
        final StateListDrawable bg = new StateListDrawable();
        bg.addState(new int[] { android.R.attr.state_focused }, lit);
        bg.addState(new int[] { android.R.attr.state_pressed }, lit);
        bg.addState(new int[0], new android.graphics.drawable.ColorDrawable(0));
        row.setBackground(bg);
        final LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.addView(text(title, 21, WHITE));
        final TextView d = text(words, 15, DIM);
        LinearLayout.LayoutParams p = lp(WRAP, WRAP);
        p.topMargin = px(10);
        col.addView(d, p);
        row.addView(col, new LinearLayout.LayoutParams(0, WRAP, 1f));
        row.addView(text(value, 20, GOLD));
        act(row, r);
        box.addView(row, lp(FILL, px(112)));
        final View line = new View(this);
        line.setBackgroundColor(0xFF2F2A2E);
        box.addView(line, lp(FILL, Math.max(1, px(1))));
        return row;
    }

    private void about() {
        final LinearLayout box = panel("ABOUT", "Version " + UpdateCheck.text(version), 1200, 860, this::close);
        final SpannableStringBuilder b = new SpannableStringBuilder();
        blocks(b, ReleaseNotes.parse(
            "An unofficial fan remaster of Phantasy Star Portable 2 Infinity. It needs your own copy of the game.\n\n"
            + "## Credits\n\n"
            + "* **zmbkilla**: PSP2I_Recomp and psprecomp, which this version is built on\n"
            + "* **Rozalin**: PSP2i Texture Restoration\n"
            + "* **M4he**: the HD interface pack\n"
            + "* **SEGA**: Phantasy Star Portable 2 Infinity and Phantasy Star Universe\n"
            + "* **PPSSPP**: the save format\n"
            + "* **Peanuts Native** (seedds, Swap2-Native contributors, EddizEge): the update check, MIT License\n"
            + "* **Michroma** font: SIL Open Font License\n\n"
            + "The full list is in the README on GitHub, github.com/stiben7/PSP2I_Recomp.\n\n"
            + "Phantasy Star Portable 2 Infinity \u00A9 SEGA. This is a fan project, not affiliated with or endorsed by SEGA."));
        notes(box, b);
        focus(add(buttons(box), "BACK", true, this::close));
    }

    /* the notes' blocks as styled text */
    private void blocks(SpannableStringBuilder b, List<ReleaseNotes.Block> l) {
        ReleaseNotes.Kind prev = null;
        for (ReleaseNotes.Block x : l) {
            if (x.kind == ReleaseNotes.Kind.IMAGE) continue;
            final boolean item = x.kind == ReleaseNotes.Kind.BULLET || x.kind == ReleaseNotes.Kind.NUMBER;
            if (b.length() > 0) b.append(item && (prev == ReleaseNotes.Kind.BULLET || prev == ReleaseNotes.Kind.NUMBER) || prev == ReleaseNotes.Kind.HEADING ? "\n" : "\n\n");
            if (b.length() > 1 && b.charAt(b.length() - 2) == '\n') b.setSpan(new RelativeSizeSpan(0.4f), b.length() - 1, b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            final int start = b.length();
            if (item) b.append(x.kind == ReleaseNotes.Kind.BULLET ? "\u2022  " : x.label + "  ");
            final int at = b.length();
            b.append(x.text);
            if (x.kind == ReleaseNotes.Kind.HEADING) {
                b.setSpan(new ForegroundColorSpan(GOLD), start, b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                b.setSpan(new RelativeSizeSpan(1.25f), start, b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            }
            if (item) b.setSpan(new LeadingMarginSpan.Standard(px(14 + 30 * x.level), px(42 + 30 * x.level)), start, b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            for (ReleaseNotes.Span s : x.spans)
                if (s.end > s.start && s.style != ReleaseNotes.Style.ITALIC)
                    b.setSpan(new ForegroundColorSpan(0xFFFFFFFF), at + s.start, at + s.end, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            prev = x.kind;
        }
    }

    private CharSequence changes(List<UpdateCheck.Release> l) {
        final SpannableStringBuilder b = new SpannableStringBuilder();
        for (UpdateCheck.Release r : l) {
            if (l.size() > 1) {   // several versions at once: a line with each one's number
                if (b.length() > 0) b.append("\n\n");
                final int s = b.length();
                b.append("VERSION ").append(r.name());
                b.setSpan(new RelativeSizeSpan(1.4f), s, b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                b.setSpan(new ForegroundColorSpan(0xFFFFFFFF), s, b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            }
            blocks(b, UpdateCheck.changes(r.notes));
        }
        return b;
    }

    // ---- Updates ----

    private List<UpdateCheck.Release> newer() {
        return sAll == null ? new ArrayList<>() : UpdateCheck.newer(sAll, version, prefs.getBoolean("tests", false));
    }

    private void markNew() {
        final List<UpdateCheck.Release> l = newer();
        newTag.setVisibility(!l.isEmpty() && !l.get(0).tag.equals(prefs.getString("skip", "")) ? View.VISIBLE : View.GONE);
    }

    /* asked: from the settings, so the answer is always shown; at the start only a new version is. */
    private void check(boolean asked) {
        if (asked) {
            final LinearLayout box = panel("CHECK FOR UPDATES", null, 1000, 0, this::close);
            final TextView t = text("Asking GitHub\u2026", 19, SOFT);
            t.setPadding(px(46), px(36), px(46), px(26));
            box.addView(t, lp(FILL, WRAP));
            focus(add(buttons(box), "CANCEL", false, this::close));
        }
        if (checking && !asked) return;
        checking = true;
        final FrameLayout mine = over;
        new Thread(() -> {
            List<UpdateCheck.Release> l = null;
            String err = null;
            try { l = Updater.releases(); }
            catch (IOException | RuntimeException e) { err = Updater.why(e); Log.i("psp2i", "update check: " + e); }
            final List<UpdateCheck.Release> got = l;
            final String fail = err;
            runOnUiThread(() -> {
                checking = false;
                if (got != null) { sAll = got; sChecked = true; }
                if (isFinishing() || isDestroyed()) return;
                markNew();
                if (asked && over != mine) return;   // closed meanwhile
                final List<UpdateCheck.Release> n = newer();
                if (asked) {
                    if (fail != null) message("CHECK FOR UPDATES", fail);
                    else if (n.isEmpty()) message("CHECK FOR UPDATES", "You have the newest version, " + UpdateCheck.text(version) + ".");
                    else update(n);
                } else if (over == null && !n.isEmpty() && !n.get(0).tag.equals(prefs.getString("skip", ""))) update(n);
            });
        }, "psp2i-update-check").start();
    }

    private void whatsNew() {
        final List<UpdateCheck.Release> n = newer();
        if (!n.isEmpty()) { update(n); return; }
        final List<UpdateCheck.Release> had = new ArrayList<>();
        final int[] now = UpdateCheck.version(version);
        if (sAll != null && now != null)
            for (UpdateCheck.Release r : sAll) if (UpdateCheck.compare(r.version, now) <= 0 && !r.test) had.add(r);
        if (had.isEmpty()) {
            message("WHAT'S NEW", "The list of changes comes from GitHub. Go online and choose Settings, Check now.");
            return;
        }
        final LinearLayout box = panel("WHAT'S NEW", "Version " + had.get(0).name(), 1200, 860, this::close);
        notes(box, changes(had));
        focus(add(buttons(box), "BACK", true, this::close));
    }

    private void update(List<UpdateCheck.Release> l) {
        final UpdateCheck.Release r = l.get(0);
        final LinearLayout box = panel("UPDATE AVAILABLE", "You have " + UpdateCheck.text(version) + "  \u2192  " + r.name() + "  \u00B7  " + UpdateCheck.mb(r.size), 1200, 880, this::close);
        notes(box, changes(l));
        final LinearLayout row = buttons(box);
        final View go = add(row, "UPDATE", true, () -> begin(r));
        add(row, "LATER", false, this::close);
        add(row, "SKIP", false, () -> {
            prefs.edit().putString("skip", r.tag).apply();
            markNew();
            close();
        });
        focus(go);
    }

    private boolean mayInstall() { return Build.VERSION.SDK_INT < 26 || getPackageManager().canRequestPackageInstalls(); }

    /* Android's "install unknown apps" is asked for before the download: turning it on can restart the app. */
    private void begin(UpdateCheck.Release r) {
        if (mayInstall()) { download(r); return; }
        final LinearLayout box = panel("ALLOW INSTALLS", null, 1000, 0, this::close);
        final TextView t = text("To install the update, Android needs your OK once: turn on \u201CAllow from this source\u201D on the next screen, then come back.", 19, SOFT);
        t.setLineSpacing(0, 1.6f);
        t.setPadding(px(46), px(36), px(46), px(26));
        box.addView(t, lp(FILL, WRAP));
        final LinearLayout row = buttons(box);
        final View go = add(row, "OPEN SETTINGS", true, () -> {
            waiting = r;
            try { startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + getPackageName()))); }
            catch (RuntimeException e) { waiting = null; message("ALLOW INSTALLS", "This device has no such screen. Download the new version from GitHub and install it by hand."); }
        });
        add(row, "LATER", false, this::close);
        focus(go);
    }

    private void download(UpdateCheck.Release r) {
        final boolean[] stop = cancel = new boolean[1];
        final Runnable quit = () -> { stop[0] = true; close(); };
        final LinearLayout box = panel("DOWNLOADING " + r.name(), null, 1000, 0, quit);
        final TextView t = text("Starting\u2026", 19, SOFT);
        t.setPadding(px(46), px(36), px(46), px(20));
        box.addView(t, lp(FILL, WRAP));
        final FrameLayout bar = new FrameLayout(this);
        bar.setBackgroundColor(0xFF2B2B30);
        final View done = new View(this);
        done.setBackgroundColor(RED);
        done.setPivotX(0);
        done.setScaleX(0);
        bar.addView(done, new FrameLayout.LayoutParams(FILL, FILL));
        final LinearLayout.LayoutParams p = lp(FILL, px(14));
        p.leftMargin = p.rightMargin = px(46);
        p.bottomMargin = px(30);
        box.addView(bar, p);
        focus(add(buttons(box), "CANCEL", false, quit));
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        new Thread(() -> {
            String err = null;
            try {
                final File apk = Updater.fetch(getApplicationContext(), r, stop, (n, all) -> runOnUiThread(() -> {
                    t.setText(UpdateCheck.mb(n) + " of " + UpdateCheck.mb(all));
                    done.setScaleX(all > 0 ? (float) n / all : 0);
                }));
                runOnUiThread(() -> { done.setScaleX(1); t.setText("Checked. Android asks you now if you want to install it."); });
                if (!stop[0]) Updater.install(getApplicationContext(), apk);
            } catch (IOException | RuntimeException e) {
                err = Updater.why(e);
                Log.i("psp2i", "update: " + e);
            }
            final String fail = err;
            runOnUiThread(() -> {
                getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                if (fail != null && !stop[0] && !isDestroyed()) message("UPDATE NOT INSTALLED", fail);
            });
        }, "psp2i-update-download").start();
    }

    /* from InstallReceiver, on the UI thread */
    static void installAnswer(String words) {
        final LauncherActivity a = sFront.get();
        if (a != null && !a.isFinishing() && !a.isDestroyed()) a.message("UPDATE NOT INSTALLED", words);
    }

    // ---- Buttons ----

    @Override public boolean dispatchKeyEvent(KeyEvent e) {
        final int k = e.getKeyCode();
        if (k == KeyEvent.KEYCODE_BUTTON_A || k == KeyEvent.KEYCODE_BUTTON_B) {
            final boolean confirm = (k == KeyEvent.KEYCODE_BUTTON_A) == bottomConfirms();
            if (!confirm) {
                if (e.getAction() == KeyEvent.ACTION_DOWN && e.getRepeatCount() == 0) back(false);
                return true;
            }
            return super.dispatchKeyEvent(new KeyEvent(e.getDownTime(), e.getEventTime(), e.getAction(), KeyEvent.KEYCODE_DPAD_CENTER, e.getRepeatCount(),
                                                       e.getMetaState(), e.getDeviceId(), e.getScanCode(), e.getFlags(), e.getSource()));
        }
        if (scroll != null && (k == KeyEvent.KEYCODE_DPAD_UP || k == KeyEvent.KEYCODE_DPAD_DOWN)) {   // the notes scroll, the buttons are beside each other
            if (e.getAction() == KeyEvent.ACTION_DOWN) scroll.smoothScrollBy(0, px(k == KeyEvent.KEYCODE_DPAD_UP ? -150 : 150));
            return true;
        }
        return super.dispatchKeyEvent(e);
    }

    private void back(boolean leave) {
        if (over != null) { sounds.play(MenuSounds.BACK); if (panelBack != null) panelBack.run(); }
        else if (leave) finish();
    }

    @SuppressWarnings("deprecation")
    @Override public void onBackPressed() { back(true); }
}
