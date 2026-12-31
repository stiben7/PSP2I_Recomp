package com.psp2i.recomp;

import android.Manifest;
import android.app.AlertDialog;
import android.content.ContentResolver;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.provider.Settings;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.concurrent.CountDownLatch;

import org.libsdl.app.SDLActivity;

public class PSP2iActivity extends SDLActivity {
    private static final int REQ_ISO = 0x5101, REQ_FOLDER = 0x5102, REQ_STORAGE = 0x5103, REQ_ALL_FILES = 0x5104;
    private static PSP2iActivity sSelf;

    /* for the launcher: the game is open, also in the background */
    static boolean running() { final PSP2iActivity a = sSelf; return a != null && !a.isFinishing() && !a.isDestroyed(); }
    private static CountDownLatch sLatch;
    private static Uri sPicked;

    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL3", "main" };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        sSelf = this;
        super.onCreate(savedInstanceState);
        preview(getIntent());
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        preview(intent);
    }

    /* For screenshots: adb shell am start -n com.psp2i.recomp/.PSP2iActivity --ei setup_preview 1..3
       shows the first-run screen at that step over whatever is running; any button closes it. Changes nothing. */
    private void preview(Intent intent) {
        final int step = intent != null ? intent.getIntExtra("setup_preview", 0) : 0;
        if (step < 1 || step > 3 || SetupScreen.isOpen()) return;
        new Thread(() -> {
            SetupScreen.show(this, step, "CHOOSE", null, null, step > 1 ? (sData != null ? sData : "/storage/emulated/0/PSP2i") : null);
            SetupScreen.waitAction();
            SetupScreen.close(this);
        }).start();
    }

    private static Uri ask(final String title, final String message, final boolean folder) {
        final PSP2iActivity a = sSelf;
        if (a == null) return null;
        final CountDownLatch latch = new CountDownLatch(1);
        sLatch = latch;
        sPicked = null;
        a.runOnUiThread(() -> new AlertDialog.Builder(a, R.style.PSP2iDialog)
            .setTitle(title)
            .setMessage(message)
            .setCancelable(false)
            .setPositiveButton("Choose", (d, w) -> {
                Intent i = new Intent(folder ? Intent.ACTION_OPEN_DOCUMENT_TREE : Intent.ACTION_OPEN_DOCUMENT);
                if (!folder) {
                    i.addCategory(Intent.CATEGORY_OPENABLE);
                    i.setType("*/*");
                }
                try {
                    a.startActivityForResult(i, folder ? REQ_FOLDER : REQ_ISO);
                } catch (Exception e) {
                    latch.countDown();
                }
            })
            .setNegativeButton("Quit", (d, w) -> latch.countDown())
            .show());
        try {
            latch.await();
        } catch (InterruptedException e) {
            return null;
        }
        return sPicked;
    }

    /* opens the system file or folder picker; null when nothing was picked */
    private static Uri pick(final boolean folder) {
        final PSP2iActivity a = sSelf;
        if (a == null) return null;
        final CountDownLatch latch = new CountDownLatch(1);
        sLatch = latch;
        sPicked = null;
        a.runOnUiThread(() -> {
            Intent i = new Intent(folder ? Intent.ACTION_OPEN_DOCUMENT_TREE : Intent.ACTION_OPEN_DOCUMENT);
            if (!folder) {
                i.addCategory(Intent.CATEGORY_OPENABLE);
                i.setType("*/*");
            }
            try {
                a.startActivityForResult(i, folder ? REQ_FOLDER : REQ_ISO);
            } catch (Exception e) {
                latch.countDown();
            }
        });
        try {
            latch.await();
        } catch (InterruptedException e) {
            return null;
        }
        return sPicked;
    }

    /* asks Android for storage access straight away (the setup screen explains why) */
    private static void requestStorage(final PSP2iActivity a) {
        final CountDownLatch latch = new CountDownLatch(1);
        sLatch = latch;
        a.runOnUiThread(() -> {
            try {
                if (Build.VERSION.SDK_INT >= 30) {
                    a.startActivityForResult(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                                                        Uri.parse("package:" + a.getPackageName())), REQ_ALL_FILES);
                } else {
                    a.requestPermissions(new String[] { Manifest.permission.WRITE_EXTERNAL_STORAGE,
                                                        Manifest.permission.READ_EXTERNAL_STORAGE }, REQ_STORAGE);
                }
            } catch (Exception e) {
                latch.countDown();
            }
        });
        try {
            latch.await();
        } catch (InterruptedException e) {
        }
    }

    /* step 1 of the setup screen: storage access, then the data folder */
    private static String setupDataFolder(final PSP2iActivity a, final String saved) {
        String error = saved != null ? "The data folder (" + saved + ") cannot be used any more. Choose it again, or another one." : null;
        for (;;) {
            if (!haveStorage(a)) {
                SetupScreen.show(a, SetupScreen.STEP_FOLDER, "ALLOW",
                    "PSP2i keeps its saves, settings, logs and HD textures in a folder you choose. Android needs "
                    + (Build.VERSION.SDK_INT >= 30 ? "\"All files access\" for this: turn it on for PSP2i on the next screen."
                                                   : "the storage permission for this."), error, null);
                if (SetupScreen.waitAction() != SetupScreen.CHOOSE) return null;
                requestStorage(a);
                error = haveStorage(a) ? null : "Storage access is still off. PSP2i cannot start without it.";
                continue;
            }
            SetupScreen.show(a, SetupScreen.STEP_FOLDER, "CHOOSE",
                "Where your saves, settings, logs and HD textures live. Make or pick a folder of its own, e.g. PSP2i in your internal storage or on the SD card.",
                error, null);
            if (SetupScreen.waitAction() != SetupScreen.CHOOSE) return null;
            final Uri tree = pick(true);
            if (tree == null) { error = null; continue; }
            final String path = treePath(tree);
            if (path != null && writable(path)) return path;
            error = "PSP2i cannot write to that folder" + (path != null ? " (" + path + ")" : "")
                    + ". Pick one in your internal storage or on an SD card (not the top of the storage or Downloads itself).";
        }
    }

    /* the native side calls this once the game files are found: the setup screen goes away */
    public static void setupDone() {
        SetupScreen.close(sSelf);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode == REQ_ALL_FILES) {
            if (sLatch != null) sLatch.countDown();
            return;
        }
        if (requestCode == REQ_ISO || requestCode == REQ_FOLDER) {
            if (resultCode == RESULT_OK && data != null) sPicked = data.getData();
            if (sLatch != null) sLatch.countDown();
            return;
        }
        super.onActivityResult(requestCode, resultCode, data);
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        if (requestCode == REQ_STORAGE) {
            if (sLatch != null) sLatch.countDown();
            return;
        }
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
    }

    private static String sData;

    private static boolean haveStorage(PSP2iActivity a) {
        if (Build.VERSION.SDK_INT >= 30) return Environment.isExternalStorageManager();
        return a.checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED;
    }

    private static boolean askStorage(final PSP2iActivity a) {
        final CountDownLatch latch = new CountDownLatch(1);
        sLatch = latch;
        a.runOnUiThread(() -> new AlertDialog.Builder(a, R.style.PSP2iDialog)
            .setTitle("Storage")
            .setMessage("PSP2i keeps its settings (psp2i.ini), saves, fonts and logs in a folder you choose, "
                        + "so you can open them with a file manager or over USB. Android needs "
                        + (Build.VERSION.SDK_INT >= 30 ? "\"All files access\" for this; turn it on for PSP2i on the next screen."
                                                       : "the storage permission for this."))
            .setCancelable(false)
            .setPositiveButton("Allow", (d, w) -> {
                try {
                    if (Build.VERSION.SDK_INT >= 30) {
                        Intent i = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                                              Uri.parse("package:" + a.getPackageName()));
                        a.startActivityForResult(i, REQ_ALL_FILES);
                    } else {
                        a.requestPermissions(new String[] { Manifest.permission.WRITE_EXTERNAL_STORAGE,
                                                            Manifest.permission.READ_EXTERNAL_STORAGE }, REQ_STORAGE);
                    }
                } catch (Exception e) {
                    latch.countDown();
                }
            })
            .setNegativeButton("Not now", (d, w) -> latch.countDown())
            .show());
        try {
            latch.await();
        } catch (InterruptedException e) {
            return false;
        }
        return haveStorage(a);
    }

    private static void copyMissing(File src, File dst) {
        File[] list = src.listFiles();
        if (list == null) return;
        for (File f : list) {
            File out = new File(dst, f.getName());
            if (f.isDirectory()) {
                if (out.isDirectory() || out.mkdirs()) copyMissing(f, out);
            } else if (!out.exists()) {
                try (InputStream in = new FileInputStream(f); OutputStream o = new FileOutputStream(out)) {
                    byte[] buf = new byte[1 << 16];
                    int n;
                    while ((n = in.read(buf)) > 0) o.write(buf, 0, n);
                } catch (Exception e) {
                    out.delete();
                }
            }
        }
    }

    private static void tell(final PSP2iActivity a, final String title, final String message) {
        final CountDownLatch latch = new CountDownLatch(1);
        a.runOnUiThread(() -> new AlertDialog.Builder(a, R.style.PSP2iDialog)
            .setTitle(title)
            .setMessage(message)
            .setCancelable(false)
            .setPositiveButton("OK", (d, w) -> latch.countDown())
            .show());
        try {
            latch.await();
        } catch (InterruptedException e) {
        }
    }

    private static String treePath(Uri tree) {
        final String id;
        try {
            id = DocumentsContract.getTreeDocumentId(tree);
        } catch (Exception e) {
            return null;
        }
        final int colon = id.indexOf(':');
        if (colon < 0) return null;
        final String vol = id.substring(0, colon), rel = id.substring(colon + 1);
        if ("raw".equalsIgnoreCase(vol)) return rel;
        final File root = "primary".equalsIgnoreCase(vol) ? Environment.getExternalStorageDirectory() : new File("/storage/" + vol);
        return rel.isEmpty() ? root.getAbsolutePath() : new File(root, rel).getAbsolutePath();
    }

    private static boolean writable(String path) {
        final File dir = new File(path);
        if (!dir.isDirectory() && !dir.mkdirs()) return false;
        final File probe = new File(dir, ".psp2i_write_test");
        try (OutputStream o = new FileOutputStream(probe)) {
            o.write(1);
        } catch (Exception e) {
            return false;
        }
        probe.delete();
        return true;
    }

    private static String chooseDataFolder(final PSP2iActivity a, final String why) {
        for (;;) {
            if (!haveStorage(a) && !askStorage(a)) {
                if (!askRetry(a, "Storage", "PSP2i needs storage access to keep its files in a folder you choose. "
                                            + "Without it, it cannot start.")) return null;
                continue;
            }
            final Uri tree = ask("Data folder", why + "\n\nPSP2i keeps its settings (psp2i.ini), saves, fonts and "
                                 + "logs there, where you can open them with a file manager or over USB. Make or pick "
                                 + "a folder of its own, e.g. PSP2i in your internal storage.", true);
            if (tree == null) return null;
            final String path = treePath(tree);
            if (path != null && writable(path)) return path;
            if (!askRetry(a, "Data folder", "PSP2i cannot write to that folder" + (path != null ? " (" + path + ")" : "")
                                            + ". Pick a folder in your internal storage or on an SD card "
                                            + "(not the top of the storage or Downloads itself).")) return null;
        }
    }

    private static boolean askRetry(final PSP2iActivity a, final String title, final String message) {
        final boolean[] retry = { false };
        final CountDownLatch latch = new CountDownLatch(1);
        a.runOnUiThread(() -> new AlertDialog.Builder(a, R.style.PSP2iDialog)
            .setTitle(title)
            .setMessage(message)
            .setCancelable(false)
            .setPositiveButton("Retry", (d, w) -> { retry[0] = true; latch.countDown(); })
            .setNegativeButton("Quit", (d, w) -> latch.countDown())
            .show());
        try {
            latch.await();
        } catch (InterruptedException e) {
            return false;
        }
        return retry[0];
    }

    private static void copyOld(final PSP2iActivity a, final File to, final String also) {
        final File priv = a.getExternalFilesDir(null);
        final File[] old = { priv, new File(Environment.getExternalStorageDirectory(), "PSP2i"),
                             also != null ? new File(also) : null };
        for (File f : old) copyFolder(f, to);
    }

    private static void copyFolder(File from, File to) {
        if (from == null || !from.isDirectory()) return;
        final String f = from.getAbsolutePath() + "/", t = to.getAbsolutePath() + "/";
        if (f.startsWith(t) || t.startsWith(f)) return;
        copyMissing(from, to);
    }

    /* the HD text's font: Michroma from the app, written as <data>/fonts/ui.ttf when there is none
       (a player's own ui.ttf is kept) */
    private static void installFont(final PSP2iActivity a, final String data) {
        final File dir = new File(data, "fonts"), ttf = new File(dir, "ui.ttf");
        if (ttf.exists() || (!dir.isDirectory() && !dir.mkdirs())) return;
        final String[][] files = { { "fonts/Michroma-Regular.ttf", "ui.ttf" }, { "fonts/OFL.txt", "ui-OFL.txt" } };
        for (String[] f : files) {
            final File out = new File(dir, f[1]);
            try (InputStream in = a.getAssets().open(f[0]); OutputStream o = new FileOutputStream(out)) {
                byte[] buf = new byte[1 << 16];
                int n;
                while ((n = in.read(buf)) > 0) o.write(buf, 0, n);
            } catch (Exception e) {
                out.delete();
            }
        }
    }

    /* Files the game reads from the data folder and that ship in the APK: copied once, never over the player's own. */
    private static void installDefaults(final PSP2iActivity a, final String data) {
        final String[] files = { "sun_areas.txt" };
        for (String f : files) {
            final File out = new File(data, f);
            if (out.exists()) continue;
            try (InputStream in = a.getAssets().open("defaults/" + f); OutputStream o = new FileOutputStream(out)) {
                byte[] buf = new byte[1 << 16];
                int n;
                while ((n = in.read(buf)) > 0) o.write(buf, 0, n);
            } catch (Exception e) {
                out.delete();
            }
        }
    }

    private static final String PREF_DATA = "data_folder";

    public static String dataFolder() {
        if (sData != null) return sData;
        final PSP2iActivity a = sSelf;
        if (a == null) return null;
        final SharedPreferences prefs = a.getSharedPreferences("psp2i", MODE_PRIVATE);
        final String saved = prefs.getString(PREF_DATA, null);
        if (saved != null && haveStorage(a) && new File(saved).isDirectory()) {
            installFont(a, saved);
            installDefaults(a, saved);
            deleteTree(new File(saved, "psu_unpack"));   /* left behind when the app was closed in the middle of an import */
            sData = saved;
            return sData;
        }
        final String path = setupDataFolder(a, saved);
        if (path == null) {
            SetupScreen.close(a);
            a.runOnUiThread(a::finishAndRemoveTask);
            return null;
        }
        copyOld(a, new File(path), saved);
        prefs.edit().putString(PREF_DATA, path).apply();
        installFont(a, path);
        installDefaults(a, path);
        sData = path;
        SetupScreen.show(a, SetupScreen.STEP_ISO, "CHOOSE", null, null, path);
        return sData;
    }

    private static void moveDataFolder(final PSP2iActivity a) {
        final String path = chooseDataFolder(a, "Choose the new folder for PSP2i's files"
                                                + (sData != null ? " (now " + sData + ")" : "") + ".");
        if (path == null || path.equals(sData)) return;
        if (sData != null && ((path + "/").startsWith(sData + "/") || (sData + "/").startsWith(path + "/"))) {
            tell(a, "Data folder", "The new folder cannot be inside the current one (" + sData + ") or contain it. "
                                   + "Nothing was moved.");
            return;
        }
        if (sData != null) copyMissing(new File(sData), new File(path));
        copyOld(a, new File(path), null);
        a.getSharedPreferences("psp2i", MODE_PRIVATE).edit().putString(PREF_DATA, path).commit();
        tell(a, "Data folder", "PSP2i's files are now in\n\n" + path + "\n\nThe old folder"
                               + (sData != null ? " (" + sData + ")" : "") + " was left as it was; delete it once "
                               + "you have checked the new one. PSP2i closes now: start it again to use the new folder.");
        a.runOnUiThread(a::finishAndRemoveTask);
        System.exit(0);
    }

    public static String askModernServer(final String here) {
        final PSP2iActivity a = sSelf;
        if (a == null) return null;
        for (;;) {
            final boolean[] move = { false };
            final String server = askModernServerOnce(a, here, move);
            if (!move[0]) return server;
            moveDataFolder(a);
        }
    }

    private static String askModernServerOnce(final PSP2iActivity a, final String here, final boolean[] move) {
        final SharedPreferences prefs = a.getSharedPreferences("psp2i", MODE_PRIVATE);
        final String last = prefs.getString("modern_server", "host");
        final String[] answer = { last };
        final CountDownLatch latch = new CountDownLatch(1);
        a.runOnUiThread(() -> {
            final android.widget.EditText edit = new android.widget.EditText(a);
            edit.setSingleLine(true);
            edit.setText(last);
            edit.setSelection(last.length());
            new AlertDialog.Builder(a, R.style.PSP2iDialog)
                .setTitle("Multiplayer server")
                .setMessage("Ad hoc multiplayer (modern): type host to host on this device, or the address of the "
                            + "player hosting (shown in their settings menu under MODERN SERVER)."
                            + (here != null && !here.isEmpty()
                               ? "\n\nTo host here, the others type: " + here
                                 + "\n(players outside this network also need TCP 27330-27331 forwarded to this device)"
                               : ""))
                .setView(edit)
                .setCancelable(false)
                .setPositiveButton("OK", (d, w) -> {
                    String t = edit.getText().toString().trim();
                    answer[0] = t.isEmpty() ? "host" : t;
                    prefs.edit().putString("modern_server", answer[0]).apply();
                    latch.countDown();
                })
                .setNeutralButton("Data folder", (d, w) -> { move[0] = true; latch.countDown(); })
                .show();
        });
        try {
            latch.await();
        } catch (InterruptedException e) {
            return last;
        }
        return answer[0];
    }

    public static String askText(final String title, final String message, final String value) {
        final PSP2iActivity a = sSelf;
        if (a == null) return null;
        final String[] answer = { null };
        final CountDownLatch latch = new CountDownLatch(1);
        a.runOnUiThread(() -> {
            final android.widget.EditText edit = new android.widget.EditText(a);
            edit.setSingleLine(true);
            edit.setText(value != null ? value : "");
            edit.setSelection(edit.getText().length());
            new AlertDialog.Builder(a, R.style.PSP2iDialog)
                .setTitle(title)
                .setMessage(message)
                .setView(edit)
                .setCancelable(false)
                .setPositiveButton("OK", (d, w) -> { answer[0] = edit.getText().toString().trim(); latch.countDown(); })
                .setNegativeButton("Cancel", (d, w) -> latch.countDown())
                .show();
        });
        try {
            latch.await();
        } catch (InterruptedException e) {
            return null;
        }
        return answer[0];
    }

    /* why: 0 = open the saved ISO; 1 not a disc image, 2 another game, 3 encrypted EBOOT, 4 another version (sdl_main.c ISO_*) */
    private static String isoRefusal(int why) {
        switch (why) {
            case 1: return "That file is not a PSP disc image (.iso). Choose the game's ISO.";
            case 2: return "That disc is not Phantasy Star Portable 2 Infinity (NPJH50332). Choose your Infinity ISO.";
            case 3: return "That ISO's game program (EBOOT.BIN) is encrypted. Choose a dump with a decrypted EBOOT, "
                    + "or put a decrypted EBOOT.BIN in your data folder and choose it again.";
            default: return "That ISO's game program is not the version this app was built from, so it cannot run it. "
                    + "Choose another Infinity ISO.";
        }
    }

    public static int openGameImage(int why) {
        final boolean choose = why != 0;
        final PSP2iActivity a = sSelf;
        if (a == null) return -1;
        SharedPreferences prefs = a.getSharedPreferences("psp2i", MODE_PRIVATE);
        String saved = prefs.getString("iso", null);
        Uri uri = !choose && saved != null ? Uri.parse(saved) : null;
        String error = choose ? isoRefusal(why) : null;
        for (int attempt = 0; attempt < 6; attempt++) {
            if (uri == null) {
                SetupScreen.show(a, SetupScreen.STEP_ISO, "CHOOSE", null, error, sData);
                if (SetupScreen.waitAction() != SetupScreen.CHOOSE) { SetupScreen.close(a); return -1; }
                uri = pick(false);
                if (uri == null) { error = null; continue; }
                try {
                    a.getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
                } catch (Exception e) {
                }
                prefs.edit().putString("iso", uri.toString()).apply();
            }
            try {
                ParcelFileDescriptor pfd = a.getContentResolver().openFileDescriptor(uri, "r");
                if (pfd != null) return pfd.detachFd();
            } catch (Exception e) {
            }
            uri = null;
            error = "That file could not be opened. Choose the game's ISO again.";
        }
        SetupScreen.close(a);
        return -1;
    }

    public static boolean copyFonts() {
        final PSP2iActivity a = sSelf;
        if (a == null) return false;
        String error = null;
        for (;;) {
            SetupScreen.show(a, SetupScreen.STEP_FONTS, "CHOOSE", null, error, sData);
            if (SetupScreen.waitAction() != SetupScreen.CHOOSE) return false;   // skipped; setupDone() closes the screen
            Uri tree = pick(true);
            if (tree == null) { error = null; continue; }
            ContentResolver cr = a.getContentResolver();
            String rootId = DocumentsContract.getTreeDocumentId(tree);
            String flashId = rootId;
            if (findChild(cr, tree, rootId, "font") == null) flashId = findChild(cr, tree, rootId, "flash");
            if (flashId == null) { error = "No font or flash folder there. Pick your GameData folder or its flash folder."; continue; }
            String base = dataFolder();
            File dst = new File(base != null ? new File(base) : a.getExternalFilesDir(null), "GameData/flash");
            if ((dst.isDirectory() || dst.mkdirs()) && copyTree(cr, tree, flashId, dst)) return true;
            error = "The fonts could not be copied from there. Try the flash folder itself.";
        }
    }

    /* ---- HD texture pack (.zip): the last first-run step, and Settings > Saves > HD texture pack ---- */
    private static File findPack(String data) {   // the folders sdl_main.c looks in, in its order
        final String[] dirs = { data + "/TEXTURES/NPJH50332", data + "/textures", "/storage/emulated/0/Emu/PSP/PSP/TEXTURES/NPJH50332",
                                "/storage/emulated/0/PSP/TEXTURES/NPJH50332", "/storage/emulated/0/PSP/TEXTURES/ULJM05732" };
        for (String d : dirs)
            if (new File(d, "textures.ini").exists() || new File(d, "hdui/textures.ini").exists()) return new File(d);
        return null;
    }

    private interface Progress { void at(int files); }

    /* What comes before the pack's own files in the zip: the folder of its topmost textures.ini, or what is
       above "hdui/" when that file is inside the HD layer. null if the zip holds no textures.ini. */
    private static String packPrefix(ContentResolver cr, Uri zip) throws Exception {
        String best = null;
        int depth = Integer.MAX_VALUE;
        try (java.util.zip.ZipInputStream z = new java.util.zip.ZipInputStream(new java.io.BufferedInputStream(cr.openInputStream(zip), 1 << 16))) {
            for (java.util.zip.ZipEntry e; (e = z.getNextEntry()) != null; ) {
                final String n = e.getName().replace('\\', '/');
                if (e.isDirectory() || !(n.equals("textures.ini") || n.endsWith("/textures.ini"))) continue;
                final int d = n.length() - n.replace("/", "").length();
                if (d < depth) { depth = d; best = n; }
            }
        }
        if (best == null) return null;
        final String dir = best.substring(0, best.length() - "textures.ini".length());
        final int h = dir.startsWith("hdui/") ? 0 : dir.indexOf("/hdui/") >= 0 ? dir.indexOf("/hdui/") + 1 : -1;
        return h >= 0 ? dir.substring(0, h) : dir;
    }

    /* Unpacks a texture pack into dst. Returns the files written, 0 if the zip holds no pack, -1 if it failed. */
    private static int unzipPack(ContentResolver cr, Uri zip, File dst, Progress pr) {
        try {
            final String prefix = packPrefix(cr, zip);
            if (prefix == null) return 0;
            final String root = dst.getCanonicalPath() + File.separator;
            final byte[] buf = new byte[1 << 16];
            int files = 0;
            try (java.util.zip.ZipInputStream z = new java.util.zip.ZipInputStream(new java.io.BufferedInputStream(cr.openInputStream(zip), 1 << 16))) {
                for (java.util.zip.ZipEntry e; (e = z.getNextEntry()) != null; ) {
                    final String n = e.getName().replace('\\', '/');
                    if (e.isDirectory() || !n.startsWith(prefix) || n.length() == prefix.length()) continue;
                    final File out = new File(dst, n.substring(prefix.length()));
                    if (!out.getCanonicalPath().startsWith(root)) continue;   // a name that climbs out of the folder
                    final File dir = out.getParentFile();
                    if (dir == null || (!dir.isDirectory() && !dir.mkdirs())) return -1;
                    try (OutputStream o = new FileOutputStream(out)) {
                        int k;
                        while ((k = z.read(buf)) > 0) o.write(buf, 0, k);
                    }
                    if (++files % 200 == 0 && pr != null) pr.at(files);
                }
            }
            return files > 0 ? files : 0;
        } catch (Exception e) {
            android.util.Log.e("PSP2i", "texture pack: " + e);
            return -1;
        }
    }

    private static String packError(int n) {
        return n == 0 ? "That zip has no texture pack in it (no textures.ini). Choose the pack's .zip. A .7z has to be unpacked first."
                      : "The zip could not be unpacked. Check the free space in your data folder and try again.";
    }

    /* First run only, and only when no pack is installed yet. Skipping is remembered. */
    public static boolean setupTextures() {
        final PSP2iActivity a = sSelf;
        final String data = dataFolder();
        if (a == null || data == null) return false;
        final SharedPreferences prefs = a.getSharedPreferences("psp2i", MODE_PRIVATE);
        if (prefs.getBoolean("tex_asked", false) || findPack(data) != null) return false;
        boolean done = false;
        String error = null;
        for (;;) {
            SetupScreen.show(a, SetupScreen.STEP_TEX, "CHOOSE", null, error, sData);
            if (SetupScreen.waitAction() != SetupScreen.CHOOSE) break;
            final Uri zip = pick(false);
            if (zip == null) { error = null; continue; }
            SetupScreen.show(a, SetupScreen.STEP_TEX, "WAIT", "Reading the zip. Please wait.", null, sData);
            final int n = unzipPack(a.getContentResolver(), zip, new File(data, "TEXTURES/NPJH50332"),
                files -> SetupScreen.show(a, SetupScreen.STEP_TEX, "WAIT", "Installing the textures: " + files + " files so far. Please wait.", null, sData));
            if (n > 0) { done = true; break; }
            error = packError(n);
        }
        prefs.edit().putBoolean("tex_asked", true).apply();
        return done;
    }

    public static void importTextures() {
        final PSP2iActivity a = sSelf;
        final String data = dataFolder();
        if (a == null || data == null || !sImporting.compareAndSet(false, true)) return;
        try {
            final Uri zip = pick(false);
            if (zip == null) return;
            File dst = findPack(data);
            if (dst == null) dst = new File(data, "TEXTURES/NPJH50332");
            toast("Installing the texture pack. This can take a few minutes: keep the game open.");
            final int n = unzipPack(a.getContentResolver(), zip, dst, null);
            toast(n > 0 ? "Texture pack installed (" + n + " files). Restart the game to use it." : packError(n));
        } finally {
            sImporting.set(false);
        }
    }

    /* ---- Settings > Audio > Import PSU/Enhanced sounds: the player picks their own PSU (PC) once, its folder or a zip of it ---- */
    private static native String psuImport(String folder, String data);   /* sdl_main.c; what to tell the player */
    private static native boolean psuWants(String name);     /* is it one of the files the import uses? */
    private static native void psuUnpacking(int percent);    /* a zip is being unpacked for it; -1: done */

    /* the real path of a picked file, null when it isn't one on this device */
    private static String filePath(ContentResolver cr, Uri uri) {
        try (android.os.ParcelFileDescriptor fd = cr.openFileDescriptor(uri, "r")) {
            if (fd == null) return null;
            final String p = android.system.Os.readlink("/proc/self/fd/" + fd.getFd());
            return p != null && p.startsWith("/") && new File(p).canRead() && new File(p).isFile() ? p : null;
        } catch (Exception e) {
            return null;
        }
    }

    private static void importPsuZip(PSP2iActivity a, String data) {
        final Uri picked = pick(false);
        if (picked == null) return;
        final String zip = filePath(a.getContentResolver(), picked);
        if (zip == null) {
            gameToast("That zip cannot be read directly.\nCopy it to this device or an SD card first.");
            return;
        }
        final File stage = new File(data, "psu_unpack");   /* beside psu_music, so that the music is moved and not copied again */
        deleteTree(stage);
        try {
            if (!stage.mkdirs()) { gameToast("The zip could not be unpacked.\nCheck the free space in your data folder."); return; }
            psuUnpacking(0);
            gameToast("Unpacking PSU's music and sounds. Keep the game open.\nSettings, Audio shows how far it is.");
            if (PsuZip.unpack(new File(zip), stage, PSP2iActivity::psuWants, PSP2iActivity::psuUnpacking) == 0) {
                gameToast("No PSU music or sounds found in that zip.\nChoose a zip of the Phantasy Star Universe (PC) folder.");
                return;
            }
            final String says = psuImport(stage.getPath(), data);
            if (says != null) gameToast(says);
        } catch (SaveZip.Bad e) {
            gameToast("The zip could not be used, nothing was imported\nWhy: " + e.getMessage());
        } catch (Exception e) {
            android.util.Log.w("psp2i", "psu zip", e);
            gameToast("The zip could not be unpacked.\nCheck the free space in your data folder and try again.");
        } finally {
            psuUnpacking(-1);
            deleteTree(stage);
        }
    }

    public static void importPsu() {
        final PSP2iActivity a = sSelf;
        final String data = dataFolder();
        if (a == null || data == null || !sImporting.compareAndSet(false, true)) return;
        try {
            final int from = askSource(a, "Import PSU/Enhanced sounds", "From your own copy of Phantasy Star Universe (PC). Pick a zip of its folder, or the folder itself.\n\nA zip is unpacked for you, and what isn't needed afterwards is removed.");
            if (from == 0) return;
            if (from == 1) { importPsuZip(a, data); return; }
            final Uri tree = pick(true);
            if (tree == null) return;
            final String path = treePath(tree);
            if (path == null || !new File(path).isDirectory()) {
                gameToast("That folder cannot be read directly.\nCopy PSU's folder to this device or an SD card first.");
                return;
            }
            gameToast("Copying PSU's music and sounds. Keep the game open.\nSettings, Audio shows how far it is.");
            final String says = psuImport(path, data);
            if (says != null) gameToast(says);
        } finally {
            sImporting.set(false);
        }
    }

    /* ---- Settings > Mods > Import mods: a zip or a folder with one or more mods in it ---- */
    private static native void modsChanged();   /* the game looks at its mods folder again (port/host/mods.c) */

    private static String displayName(ContentResolver cr, Uri uri) {
        try (Cursor c = cr.query(uri, new String[] { android.provider.OpenableColumns.DISPLAY_NAME }, null, null, null)) {
            if (c != null && c.moveToFirst() && c.getString(0) != null) return c.getString(0);
        } catch (Exception e) {
        }
        return "Mod";
    }

    public static void importMods() {
        final PSP2iActivity a = sSelf;
        final String data = dataFolder();
        if (a == null || data == null || !sImporting.compareAndSet(false, true)) return;
        final File mods = new File(data, "mods"), backup = new File(data, "mods_replaced"), copy = new File(a.getCacheDir(), "picked_mod.zip");
        try {
            final int from = askSource(a, "Import mods", "Pick a zip with one or more mods in it, or a mod's folder.\n\nNew mods start switched off. If you already have one of them, it is replaced and the old one is kept in the mods_replaced folder.");
            if (from == 0) return;
            final Uri picked = pick(from == 2);
            if (picked == null) return;
            final ModZip.Done done;
            if (from == 1) {
                final ContentResolver cr = a.getContentResolver();
                final String direct = filePath(cr, picked);
                gameToast("Reading the zip. Keep the game open.");
                if (direct == null) copyMod(cr, picked, copy);
                done = ModZip.fromZip(direct != null ? new File(direct) : copy, displayName(cr, picked), mods, backup);
            } else {
                final String path = treePath(picked);
                if (path == null || !new File(path).isDirectory()) {
                    gameToast("That folder cannot be read directly\nCopy it to this device or an SD card first");
                    return;
                }
                gameToast("Copying the mods. Keep the game open.");
                done = ModZip.fromFolder(new File(path), mods, backup);
            }
            gameToast(ModZip.says(done));
        } catch (SaveZip.Bad e) {
            gameToast("Nothing was imported\nWhy: " + e.getMessage());
        } catch (Exception e) {
            android.util.Log.w("psp2i", "mod import", e);
            gameToast("The import did not finish\nCheck the free space in your data folder and try again");
        } finally {
            modsChanged();      /* also when it stopped half way: some may be there */
            copy.delete();
            sImporting.set(false);
        }
    }

    private static void copyMod(ContentResolver cr, Uri from, File to) throws java.io.IOException {
        try (InputStream in = cr.openInputStream(from); OutputStream o = new FileOutputStream(to)) {
            if (in == null) throw new java.io.IOException("open");
            final byte[] b = new byte[1 << 16];
            for (int n; (n = in.read(b)) > 0; ) o.write(b, 0, n);
        }
    }

    /* ---- Settings > Saves ---- */
    private static final java.util.concurrent.atomic.AtomicBoolean sImporting = new java.util.concurrent.atomic.AtomicBoolean();

    /* in the game (sdl_main.c): why a keys file can't be used (null: it can), whether a PARAM.SFO is an encrypted save's, and the game's own toast */
    private static native String keysProblem(byte[] file);
    private static native boolean sfoEncrypted(byte[] sfo);
    private static native void gameToast(String text);

    private static void toast(final String msg) {
        final PSP2iActivity a = sSelf;
        if (a != null) a.runOnUiThread(() -> android.widget.Toast.makeText(a, msg, android.widget.Toast.LENGTH_LONG).show());
    }

    /* the save folders (NPJH50332...) in what was picked: the folder itself, its children, SAVEDATA/ or PSP/SAVEDATA/ */
    private static java.util.List<String[]> findSaves(ContentResolver cr, Uri tree) {
        final java.util.List<String[]> out = new java.util.ArrayList<>();
        final String root = DocumentsContract.getTreeDocumentId(tree);
        String name = null;
        try (Cursor c = cr.query(DocumentsContract.buildDocumentUriUsingTree(tree, root), COLUMNS, null, null, null)) {
            if (c != null && c.moveToFirst()) name = c.getString(1);
        } catch (Exception e) {
        }
        if (name != null && name.toUpperCase().startsWith("NPJH50332")) { out.add(new String[] { root, name }); return out; }
        String dir = root;
        String sd = findChild(cr, tree, dir, "SAVEDATA");
        if (sd == null) { final String psp = findChild(cr, tree, dir, "PSP"); if (psp != null) sd = findChild(cr, tree, psp, "SAVEDATA"); }
        if (sd != null) dir = sd;
        try (Cursor c = cr.query(DocumentsContract.buildChildDocumentsUriUsingTree(tree, dir), COLUMNS, null, null, null)) {
            while (c != null && c.moveToNext())
                if (Document.MIME_TYPE_DIR.equals(c.getString(2)) && c.getString(1).toUpperCase().startsWith("NPJH50332"))
                    out.add(new String[] { c.getString(0), c.getString(1) });
        } catch (Exception e) {
        }
        return out;
    }

    /* 1 a zip, 2 a folder, 0 neither */
    private static int askSource(final PSP2iActivity a, final String title, final String message) {
        final CountDownLatch latch = new CountDownLatch(1);
        final int[] pick = { 0 };
        a.runOnUiThread(() -> new AlertDialog.Builder(a, R.style.PSP2iDialog)
            .setTitle(title)
            .setMessage(message)
            .setPositiveButton("Zip file", (d, w) -> pick[0] = 1)
            .setNeutralButton("Folder", (d, w) -> pick[0] = 2)
            .setNegativeButton("Cancel", null)
            .setOnDismissListener(d -> latch.countDown())
            .show());
        try {
            latch.await();
        } catch (InterruptedException e) {
            return 0;
        }
        return pick[0];
    }

    private static void copyUri(ContentResolver cr, Uri from, File to, long most) throws java.io.IOException {
        try (InputStream in = cr.openInputStream(from); OutputStream o = new FileOutputStream(to)) {
            if (in == null) throw new java.io.IOException("open");
            final byte[] b = new byte[1 << 16];
            long all = 0;
            for (int n; (n = in.read(b)) > 0; ) {
                if ((all += n) > most) throw new SaveZip.Bad("it is over 512 MB. Zip only the SAVEDATA folder");
                o.write(b, 0, n);
            }
        }
    }

    /* a file or folder over another; throws if anything could not be copied */
    private static void copyOver(File from, File to) throws java.io.IOException {
        if (from.isDirectory()) {
            final File[] list = from.listFiles();
            if (list == null || (!to.isDirectory() && !to.mkdirs())) throw new java.io.IOException(to.getPath());
            for (File f : list) copyOver(f, new File(to, f.getName()));
            return;
        }
        try (InputStream in = new FileInputStream(from); OutputStream o = new FileOutputStream(to)) {
            final byte[] b = new byte[1 << 16];
            for (int n; (n = in.read(b)) > 0; ) o.write(b, 0, n);
        }
        if (to.length() != from.length()) throw new java.io.IOException(to.getPath());
    }

    private static void deleteTree(File f) {   /* only ever an import's own folder: in the app's cache, or psu_unpack */
        final File[] list = f.listFiles();
        if (list != null) for (File c : list) deleteTree(c);
        f.delete();
    }

    public static void importSaves() {
        final PSP2iActivity a = sSelf;
        final String data = dataFolder();
        if (a == null || data == null || !sImporting.compareAndSet(false, true)) return;
        try {
            final int from = askSource(a, "Import saves", "From PPSSPP or a PSP. Pick a zip with the save in it, or the SAVEDATA folder itself (PPSSPP keeps it in PSP/SAVEDATA).\n\nYour saves now are backed up first.");
            if (from == 0) return;
            final Uri picked = pick(from == 2);
            if (picked == null) return;
            final ContentResolver cr = a.getContentResolver();
            /* unpacked or copied aside first: a bad zip or a failed copy never touches the saves in use */
            final File stage = new File(a.getCacheDir(), "save_import");
            deleteTree(stage);
            final java.util.List<String> saves = new java.util.ArrayList<>();
            final File dst = new File(data, "GameData/ms/PSP/SAVEDATA");
            String backup = null;
            try {
                final File got = new File(stage, "saves");
                if (!got.mkdirs()) { gameToast("Nothing was imported\nWhy: there is no room for a copy"); return; }
                if (from == 1) {
                    final File zip = new File(stage, "picked.zip");
                    copyUri(cr, picked, zip, 512L << 20);
                    saves.addAll(SaveZip.unpack(zip, got));
                } else {
                    for (String[] sv : findSaves(cr, picked)) {
                        if (SaveZip.isInstall(sv[1])) continue;
                        final File out = new File(got, sv[1]);
                        if (!out.mkdirs() || !copyTree(cr, picked, sv[0], out)) throw new java.io.IOException("copy");
                        saves.add(sv[1]);
                    }
                }
                if (saves.isEmpty()) {
                    gameToast("No Phantasy Star Portable 2 Infinity save found\nPick " + (from == 1 ? "a zip that has" : "the SAVEDATA folder with") + " NPJH50332 in it");
                    return;
                }
                final File[] now = dst.listFiles();
                if (now != null && now.length > 0) {
                    backup = "save_backups/import_" + new java.text.SimpleDateFormat("yyyyMMdd_HHmmss", java.util.Locale.US).format(new java.util.Date());
                    try {
                        final File b = new File(data, backup + "/SAVEDATA");
                        if (!b.mkdirs()) throw new java.io.IOException("mkdirs");
                        for (File f : now) if (!SaveZip.isInstall(f.getName())) copyOver(f, new File(b, f.getName()));
                    } catch (java.io.IOException e) {
                        gameToast("Nothing was imported\nWhy: your current saves could not be backed up first");
                        return;
                    }
                }
                for (String n : saves) copyOver(new File(got, n), new File(dst, n));
            } catch (SaveZip.Bad e) {
                gameToast("The zip could not be used, nothing was imported\nWhy: " + e.getMessage());
                return;
            } catch (Exception e) {
                android.util.Log.w("psp2i", "save import", e);
                gameToast(backup == null ? "Nothing was imported\nWhy: the files could not be read or copied"
                                         : "The import did not finish\nYour old saves are in " + backup);
                return;
            } finally {
                deleteTree(stage);
            }
            final String done = "Imported " + saves.size() + " save folder" + (saves.size() == 1 ? "" : "s") + ": go back to the title, then Continue\n"
                              + "Don't save before that" + (backup != null ? ". Your old saves are in " + backup : "");
            boolean locked = false;
            for (String n : saves) {
                final byte[] sfo = readSmall(new File(dst, n + "/PARAM.SFO"));
                locked |= sfo != null && sfoEncrypted(sfo);
            }
            final File kf = new File(data, "keys/psp_keys.txt");
            final byte[] kb = readSmall(kf);
            final String bad = !locked ? null : !kf.exists() ? "there is no keys file. See Saves > No keys file?" : keysProblem(kb == null ? new byte[0] : kb);
            gameToast(bad == null ? done : "Save imported, but it is locked" + (kf.exists() ? ": your keys file was rejected" : "") + "\nWhy: " + bad);
        } finally {
            sImporting.set(false);
        }
    }

    public static void saveGuide() {
        final PSP2iActivity a = sSelf;
        if (a == null || !sImporting.compareAndSet(false, true)) return;
        try {
            tell(a, "PPSSPP save, no keys file", "PPSSPP can write your save unlocked:\n\n"
                 + "1. Back up PPSSPP's PSP/SAVEDATA folder and close PPSSPP.\n"
                 + "2. Open PSP/SYSTEM/ppsspp.ini in a text editor. Under [SystemParam], change EncryptSave to False.\n"
                 + "3. In PPSSPP, load your character and save inside the game. A save state doesn't count.\n"
                 + "4. Back here, choose Import saves and pick PPSSPP's SAVEDATA folder.\n\n"
                 + "Not zipped: the import needs the folder itself.");
        } finally {
            sImporting.set(false);
        }
    }

    public static void importKeys() {
        final PSP2iActivity a = sSelf;
        final String data = dataFolder();
        if (a == null || data == null || !sImporting.compareAndSet(false, true)) return;
        try {
            final Uri uri = pick(false);
            if (uri == null) return;
            final File dir = new File(data, "keys"), out = new File(dir, "psp_keys.txt");
            if (!dir.isDirectory() && !dir.mkdirs()) { toast("Could not make the keys folder."); return; }
            final java.io.ByteArrayOutputStream buf = new java.io.ByteArrayOutputStream();
            try (InputStream in = a.getContentResolver().openInputStream(uri)) {
                byte[] b = new byte[8192];
                int r;
                while ((r = in.read(b)) > 0) { buf.write(b, 0, r); if (buf.size() > 65536) break; }
            } catch (Exception e) {
                toast("Could not read that file.");
                return;
            }
            final String bad = keysProblem(buf.toByteArray());
            if (bad != null) { gameToast("Keys file rejected" + (out.exists() ? ", the old one is kept" : "") + "\nWhy: " + bad); return; }
            if (out.exists()) out.renameTo(new File(dir, "psp_keys.txt.bak"));
            try (OutputStream o = new FileOutputStream(out)) {
                buf.writeTo(o);
            } catch (Exception e) {
                toast("Could not save the keys file.");
                return;
            }
            gameToast("Keys file accepted\nRestart the game to use it");
        } finally {
            sImporting.set(false);
        }
    }

    /* a small file whole; null if it can't be read or is over 64 KB */
    private static byte[] readSmall(File f) {
        if (!f.isFile() || f.length() > 65536) return null;
        try (InputStream in = new java.io.FileInputStream(f)) {
            final java.io.ByteArrayOutputStream b = new java.io.ByteArrayOutputStream();
            final byte[] t = new byte[8192];
            for (int n; (n = in.read(t)) > 0; ) b.write(t, 0, n);
            return b.toByteArray();
        } catch (Exception e) {
            return null;
        }
    }

    private static final String[] COLUMNS = {
        Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE
    };

    private static String findChild(ContentResolver cr, Uri tree, String parentId, String name) {
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parentId);
        try (Cursor c = cr.query(children, COLUMNS, null, null, null)) {
            while (c != null && c.moveToNext())
                if (name.equalsIgnoreCase(c.getString(1)) && Document.MIME_TYPE_DIR.equals(c.getString(2)))
                    return c.getString(0);
        } catch (Exception e) {
            return null;
        }
        return null;
    }

    private static boolean copyTree(ContentResolver cr, Uri tree, String parentId, File dst) {
        boolean any = false;
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parentId);
        try (Cursor c = cr.query(children, COLUMNS, null, null, null)) {
            while (c != null && c.moveToNext()) {
                String id = c.getString(0), name = c.getString(1), mime = c.getString(2);
                File out = new File(dst, name);
                if (Document.MIME_TYPE_DIR.equals(mime)) {
                    if (out.isDirectory() || out.mkdirs()) copyTree(cr, tree, id, out);
                    continue;
                }
                try (InputStream in = cr.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, id));
                     OutputStream o = new FileOutputStream(out)) {
                    byte[] buf = new byte[1 << 16];
                    int n;
                    while ((n = in.read(buf)) > 0) o.write(buf, 0, n);
                    any = true;
                }
            }
        } catch (Exception e) {
            return false;   /* a save with a file missing is no save */
        }
        return any;
    }
}
