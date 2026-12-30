package com.psp2i.recomp;

import android.app.Activity;
import android.app.Dialog;
import android.content.Context;
import android.content.Intent;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.LayerDrawable;
import android.net.Uri;
import android.util.DisplayMetrics;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.concurrent.CountDownLatch;

/* The first-run screen: data folder, game dump, PSP fonts, in the Infinity red, black and grey.
   The game's thread calls show() for a step and then waitAction(), which returns CHOOSE or BACK
   (tap, or the controller's bottom / right face buttons). Laid out on a 1920x1080 grid, scaled. */
final class SetupScreen {
    static final int CHOOSE = 1, BACK = 2;
    static final int STEP_FOLDER = 1, STEP_ISO = 2, STEP_FONTS = 3, STEP_TEX = 4, STEPS = 4;

    private static final int RED = 0xFFD61C29, WHITE = 0xFFF2F2F5, DIM = 0xFFA3A6AD, DARK = 0xFF6B6E75,
                             PANEL = 0xFF1C1C20, ROW = 0xFF2B2B30, BORDER = 0xFF38383D;

    private static final String ROZALIN = "https://psp2i.wiki/w/PSP2i_Texture_Restoration";

    private static Dialog sDialog;
    private static float u;
    private static Typeface sFont;
    private static CountDownLatch sLatch;
    private static volatile int sAction;
    private static int sStep;
    private static final Card[] sCards = new Card[STEPS];
    private static TextView sStart, sBackLabel;

    private static final class Card {
        LinearLayout root; TextView num, title, desc, path, error, button;
    }

    /* Shows the screen (made the first time) with this step active. button: the active card's button text;
       detail: replaces that card's description (null: keep); error: a red line under it (null: none). */
    static void show(final Activity a, final int step, final String button, final String detail,
                     final String error, final String folderPath) {
        final CountDownLatch done = new CountDownLatch(1);
        a.runOnUiThread(() -> {
            try {
                if (sDialog == null) build(a);
                sStep = step;
                update(button, detail, error, folderPath);
                if (!sDialog.isShowing()) sDialog.show();
                immersive(sDialog.getWindow());
            } finally {
                done.countDown();
            }
        });
        try { done.await(); } catch (InterruptedException e) { }
    }

    static int waitAction() {
        final CountDownLatch l = new CountDownLatch(1);
        sAction = 0;
        sLatch = l;
        try { l.await(); } catch (InterruptedException e) { return BACK; }
        return sAction;
    }

    static void close(final Activity a) {
        if (a == null) return;
        a.runOnUiThread(() -> {
            if (sDialog != null) { sDialog.dismiss(); sDialog = null; }
        });
    }

    static boolean isOpen() { return sDialog != null; }

    private static void act(int what) {
        final CountDownLatch l = sLatch;
        if (l == null) return;
        sLatch = null;
        sAction = what;
        l.countDown();
    }

    private static int px(float v) { return Math.round(v * u); }

    private static TextView text(Context c, String s, float size, int color) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextColor(color);
        t.setTextSize(TypedValue.COMPLEX_UNIT_PX, size * u);
        if (sFont != null) t.setTypeface(sFont);
        t.setIncludeFontPadding(false);
        t.setLineSpacing(0, 1.35f);
        return t;
    }

    private static GradientDrawable box(int fill, int stroke, float radius) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(fill);
        if (stroke != 0) g.setStroke(px(2), stroke);
        g.setCornerRadius(radius * u);
        return g;
    }

    private static void noFocus(View v) {
        v.setFocusable(false);
        if (android.os.Build.VERSION.SDK_INT >= 26) v.setDefaultFocusHighlightEnabled(false);
    }

    private static LinearLayout.LayoutParams lp(int w, int h) { return new LinearLayout.LayoutParams(w, h); }

    private static void immersive(Window w) {
        if (w == null) return;
        w.getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
            | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }

    /* the PSP face buttons of the hint row: a dark disc with a grey rim, and a cross or a ring */
    private static final class PadButton extends View {
        final boolean cross; final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        PadButton(Context c, boolean cross) { super(c); this.cross = cross; }
        @Override protected void onDraw(Canvas cv) {
            final float s = getWidth() / 40f, c = getWidth() / 2f;
            p.setStyle(Paint.Style.FILL); p.setColor(0xFF141416); cv.drawCircle(c, c, 18 * s, p);
            p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(2 * s); p.setColor(DARK); cv.drawCircle(c, c, 18 * s, p);
            p.setColor(WHITE); p.setStrokeWidth(3 * s); p.setStrokeCap(Paint.Cap.ROUND);
            if (cross) { cv.drawLine(13 * s, 13 * s, 27 * s, 27 * s, p); cv.drawLine(27 * s, 13 * s, 13 * s, 27 * s, p); }
            else cv.drawCircle(c, c, 8.5f * s, p);
        }
    }

    private static void build(final Activity a) {
        final DisplayMetrics dm = a.getResources().getDisplayMetrics();
        final int W = Math.max(dm.widthPixels, dm.heightPixels), H = Math.min(dm.widthPixels, dm.heightPixels);
        u = Math.min(W / 1920f, H / 1080f);
        try { sFont = Typeface.createFromAsset(a.getAssets(), "fonts/Michroma-Regular.ttf"); } catch (Exception e) { sFont = null; }
        final float gw = W / u;   // the grid's width at this aspect

        final Dialog d = new Dialog(a, android.R.style.Theme_Black_NoTitleBar_Fullscreen);
        d.setCancelable(false);
        d.setOnKeyListener((di, code, ev) -> {
            if (ev.getAction() != KeyEvent.ACTION_DOWN || ev.getRepeatCount() > 0) {
                return code == KeyEvent.KEYCODE_BACK || code == KeyEvent.KEYCODE_BUTTON_A || code == KeyEvent.KEYCODE_BUTTON_B;
            }
            switch (code) {
                case KeyEvent.KEYCODE_BUTTON_A: case KeyEvent.KEYCODE_ENTER: case KeyEvent.KEYCODE_DPAD_CENTER:
                    act(CHOOSE); return true;
                case KeyEvent.KEYCODE_BUTTON_B: case KeyEvent.KEYCODE_BACK:
                    act(BACK); return true;
                case KeyEvent.KEYCODE_BUTTON_START:
                    if (sStep >= STEP_FONTS) act(BACK);
                    return true;
            }
            return false;
        });

        final FrameLayout root = new FrameLayout(a);
        root.setBackground(new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM, new int[] { 0xFF111114, 0xFF09090A }));
        final View glow = new View(a);
        final GradientDrawable g = new GradientDrawable();
        g.setGradientType(GradientDrawable.RADIAL_GRADIENT);
        g.setColors(new int[] { 0x29D61C29, 0x00D61C29 });
        g.setGradientCenter(0.78f, 0.3f);
        g.setGradientRadius(1000 * u);
        glow.setBackground(g);
        root.addView(glow, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        final View stripe = new View(a);
        stripe.setBackgroundColor(RED);
        root.addView(stripe, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, px(6), Gravity.TOP));

        // left: logo, tag line, welcome, the note about the dump
        final LinearLayout left = new LinearLayout(a);
        left.setOrientation(LinearLayout.VERTICAL);
        final ImageView logo = new ImageView(a);
        logo.setImageResource(R.drawable.setup_logo);
        logo.setAdjustViewBounds(true);
        left.addView(logo, lp(px(520), ViewGroup.LayoutParams.WRAP_CONTENT));
        final TextView tag = text(a, "UNOFFICIAL REMASTER\nANDROID", 22, RED);
        tag.setLetterSpacing(0.14f);
        LinearLayout.LayoutParams p = lp(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.topMargin = px(36);
        left.addView(tag, p);
        final TextView sub = text(a, "Welcome! Before the first start, show the app where your files are. This only happens once.", 19, DIM);
        sub.setLineSpacing(0, 1.45f);
        p = lp(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.topMargin = px(18);
        left.addView(sub, p);
        left.addView(new View(a), new LinearLayout.LayoutParams(1, 0, 1f));
        final LinearLayout note = new LinearLayout(a);
        final View bar = new View(a);
        bar.setBackgroundColor(RED);
        note.addView(bar, lp(px(4), ViewGroup.LayoutParams.MATCH_PARENT));
        final TextView nt = text(a, "You need your own dump of Phantasy Star Portable 2 Infinity. No game files come with this app.", 15, DARK);
        nt.setLineSpacing(0, 1.6f);
        p = lp(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.leftMargin = px(18);
        note.addView(nt, p);
        left.addView(note, lp(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        FrameLayout.LayoutParams fl = new FrameLayout.LayoutParams(px(560), ViewGroup.LayoutParams.MATCH_PARENT);
        fl.leftMargin = px(120); fl.topMargin = px(96); fl.bottomMargin = px(80);
        root.addView(left, fl);

        // right: the title, the four steps, START GAME and the button hints
        final LinearLayout right = new LinearLayout(a);
        right.setOrientation(LinearLayout.VERTICAL);
        final LinearLayout h1 = new LinearLayout(a);
        final TextView h1a = text(a, "FIRST ", 34, WHITE), h1b = text(a, "SETUP", 34, RED);
        h1a.setLetterSpacing(0.12f); h1b.setLetterSpacing(0.12f);
        h1.addView(h1a); h1.addView(h1b);
        p = lp(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.topMargin = px(10); p.bottomMargin = px(22);
        right.addView(h1, p);
        final String[][] steps = {
            { "Data folder", "Where your saves, settings, logs and HD textures live." },
            { "Your game dump", "Pick your Phantasy Star Portable 2 Infinity disc image (.iso) with a decrypted EBOOT." },
            { "PSP fonts", "Your GameData/flash folder. Skip it to use the HD font." },
            { "HD textures", "You download these yourself. Start with Rozalin's pack (.7z): unpack it to your internal storage and the app finds it. Have the bigger, sharper HD pack? Choose its .zip here." } };
        for (int i = 0; i < STEPS; i++) {
            final Card c = new Card();
            c.root = new LinearLayout(a);
            c.root.setGravity(Gravity.CENTER_VERTICAL);
            c.root.setPadding(px(34), px(18), px(34), px(18));   // four cards have to fit the height
            final FrameLayout numBox = new FrameLayout(a);
            c.num = text(a, String.valueOf(i + 1), 26, DIM);
            c.num.setGravity(Gravity.CENTER);
            numBox.addView(c.num, new FrameLayout.LayoutParams(px(64), px(64)));
            c.root.addView(numBox, lp(px(64), px(64)));
            final LinearLayout txt = new LinearLayout(a);
            txt.setOrientation(LinearLayout.VERTICAL);
            final LinearLayout titleRow = new LinearLayout(a);
            titleRow.setGravity(Gravity.CENTER_VERTICAL);
            c.title = text(a, steps[i][0], 24, WHITE);
            c.title.setLetterSpacing(0.04f);
            titleRow.addView(c.title);
            if (i >= 2) {
                final TextView opt = text(a, "OPTIONAL", 13, DARK);
                opt.setLetterSpacing(0.08f);
                opt.setPadding(px(12), px(4), px(12), px(4));
                opt.setBackground(box(0, BORDER, 20));
                ((GradientDrawable) opt.getBackground()).setStroke(Math.max(1, px(1)), BORDER);
                p = lp(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                p.leftMargin = px(16);
                titleRow.addView(opt, p);
            }
            txt.addView(titleRow);
            c.desc = text(a, steps[i][1], 16, DIM);
            c.desc.setTag(steps[i][1]);
            c.desc.setLineSpacing(0, 1.5f);
            p = lp(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            p.topMargin = px(12);
            txt.addView(c.desc, p);
            if (i + 1 == STEP_TEX) {   // where to get a pack; opens the browser
                final TextView link = text(a, "Get Rozalin's pack: psp2i.wiki", 16, 0xFFFF5A64);
                link.setPaintFlags(link.getPaintFlags() | Paint.UNDERLINE_TEXT_FLAG);
                link.setPadding(0, px(8), px(40), px(8));
                link.setOnClickListener(v -> {
                    try { a.startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(ROZALIN))); }
                    catch (Exception e) { link.setText(ROZALIN); }   // no browser: show the address
                });
                noFocus(link);
                txt.addView(link, lp(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            }
            c.path = new TextView(a);
            c.path.setTextColor(DARK);
            c.path.setTextSize(TypedValue.COMPLEX_UNIT_PX, 14 * u);
            c.path.setTypeface(Typeface.MONOSPACE);
            p = lp(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            p.topMargin = px(10);
            txt.addView(c.path, p);
            c.error = text(a, "", 15, 0xFFFF5A64);
            c.error.setLineSpacing(0, 1.4f);
            p = lp(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            p.topMargin = px(10);
            txt.addView(c.error, p);
            p = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            p.leftMargin = px(30); p.rightMargin = px(30);
            c.root.addView(txt, p);
            c.button = text(a, "CHOOSE", 19, 0xFFD9D9DE);
            c.button.setLetterSpacing(0.1f);
            c.button.setGravity(Gravity.CENTER);
            c.button.setMinWidth(px(200));
            c.button.setPadding(px(26), px(20), px(26), px(20));
            final int idx = i;
            c.button.setOnClickListener(v -> { if (sStep == idx + 1) act(CHOOSE); });
            c.root.addView(c.button, lp(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            c.root.setOnClickListener(v -> { if (sStep == idx + 1) act(CHOOSE); });
            noFocus(c.root); noFocus(c.button);   // the controller is read by the dialog: no focus outline

            p = lp(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            p.bottomMargin = px(14);
            right.addView(c.root, p);
            sCards[i] = c;
        }
        right.addView(new View(a), new LinearLayout.LayoutParams(1, 0, 1f));
        final LinearLayout foot = new LinearLayout(a);
        foot.setGravity(Gravity.CENTER_VERTICAL);
        sStart = text(a, "START GAME", 24, DARK);
        sStart.setLetterSpacing(0.16f);
        sStart.setGravity(Gravity.CENTER);
        sStart.setPadding(px(70), px(26), px(70), px(26));
        sStart.setOnClickListener(v -> { if (sStep >= STEP_FONTS) act(BACK); });
        noFocus(sStart);
        foot.addView(sStart);
        final String[] keys = { "Choose", "Back" };
        for (int k = 0; k < 2; k++) {
            final PadButton pb = new PadButton(a, k == 0);
            p = lp(px(38), px(38));
            p.leftMargin = px(k == 0 ? 40 : 30);
            foot.addView(pb, p);
            final TextView kl = text(a, keys[k], 17, DIM);
            kl.setLetterSpacing(0.04f);
            p = lp(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            p.leftMargin = px(12);
            foot.addView(kl, p);
            if (k == 1) sBackLabel = kl;
        }
        final TextView tap = text(a, "or tap", 17, DIM);
        p = lp(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.leftMargin = px(30);
        foot.addView(tap, p);
        right.addView(foot, lp(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        fl = new FrameLayout.LayoutParams(px(gw - 880), ViewGroup.LayoutParams.MATCH_PARENT);
        fl.leftMargin = px(760); fl.topMargin = px(96); fl.bottomMargin = px(80);
        root.addView(right, fl);

        d.setContentView(root);
        final Window w = d.getWindow();
        if (w != null) {
            w.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
            w.addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        }
        sDialog = d;
    }

    private static void update(String button, String detail, String error, String folderPath) {
        for (int i = 0; i < STEPS; i++) {
            final Card c = sCards[i];
            final int step = i + 1;
            final boolean done = step < sStep, active = step == sStep;
            if (done) {
                c.root.setBackground(box(PANEL, BORDER, 14));
                c.num.setText("\u2713");
                c.num.setTextColor(Color.WHITE);
                final GradientDrawable o = new GradientDrawable(); o.setShape(GradientDrawable.OVAL); o.setColor(RED);
                c.num.setBackground(o);
                c.button.setText("DONE");
                c.button.setTextColor(DIM);
                c.button.setBackground(box(0, BORDER, 10));
            } else if (active) {
                final GradientDrawable bg = new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, new int[] { 0xFF361C21, PANEL, PANEL });
                bg.setStroke(px(2), RED);
                bg.setCornerRadius(14 * u);
                final LayerDrawable ld = new LayerDrawable(new android.graphics.drawable.Drawable[] { bg, box(RED, 0, 3) });
                ld.setLayerGravity(1, Gravity.LEFT | Gravity.FILL_VERTICAL);   // the red marker on the card's left edge
                ld.setLayerWidth(1, px(6));
                ld.setLayerInsetTop(1, px(22));
                ld.setLayerInsetBottom(1, px(22));
                c.root.setBackground(ld);
                c.num.setText(String.valueOf(step));
                c.num.setTextColor(Color.WHITE);
                final GradientDrawable o = new GradientDrawable(); o.setShape(GradientDrawable.OVAL); o.setColor(0xFF140608);
                o.setStroke(px(3), RED);
                c.num.setBackground(o);
                c.button.setText(button != null ? button : "CHOOSE");
                c.button.setTextColor(Color.WHITE);
                c.button.setBackground(box(RED, RED, 10));
            } else {
                c.root.setBackground(box(PANEL, ROW, 14));
                c.num.setText(String.valueOf(step));
                c.num.setTextColor(DIM);
                final GradientDrawable o = new GradientDrawable(); o.setShape(GradientDrawable.OVAL); o.setColor(ROW);
                c.num.setBackground(o);
                c.button.setText("CHOOSE");
                c.button.setTextColor(0xFFD9D9DE);
                c.button.setBackground(box(ROW, BORDER, 10));
            }
            c.desc.setText(active && detail != null ? detail : (String) c.desc.getTag());
            c.error.setText(active && error != null ? error : "");
            c.error.setVisibility(active && error != null ? View.VISIBLE : View.GONE);
            final String path = step == STEP_FOLDER ? folderPath : null;
            c.path.setText(path != null ? path : "");
            c.path.setVisibility(path != null ? View.VISIBLE : View.GONE);
        }
        // the two optional steps can be skipped with Back or the big button; skipping the last one starts the game
        final boolean optional = sStep >= STEP_FONTS, last = sStep == STEP_TEX, busy = "WAIT".equals(button);
        sStart.setText(last ? "START GAME" : optional ? "SKIP FONTS" : "START GAME");
        sStart.setTextColor(optional && !busy ? Color.WHITE : DARK);
        sStart.setBackground(optional && !busy ? box(RED, RED, 12) : box(ROW, BORDER, 12));
        sBackLabel.setText(last ? "Start" : optional ? "Skip" : "Quit");
    }
}
