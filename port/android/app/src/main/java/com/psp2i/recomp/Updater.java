/* Parts from Peanuts Native, MIT License, (c) 2026 seedds, Swap2-Native contributors, EddizEge: see assets/LICENSE-peanuts-native.txt */
package com.psp2i.recomp;

import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInstaller;
import android.os.Build;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.ConnectException;
import java.net.SocketTimeoutException;
import java.net.URL;
import java.net.UnknownHostException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

import javax.net.ssl.HttpsURLConnection;

/* The launcher's network and install work. Nothing about the player or the device is sent: one plain request for the public list of releases. */
final class Updater {
    private Updater() {}

    static final class Failure extends IOException { Failure(String m) { super(m); } }
    interface Progress { void at(long done, long total); }

    /* The test copy (-PsetupCopy) only: Android/data/<app>/files/update.txt with version=<pretend to be this version>, apk=<file to install instead> */
    private static Map<String, String> pretend(Context c) {
        final Map<String, String> m = new HashMap<>();
        if (!c.getPackageName().endsWith(".setupcopy")) return m;
        try {
            for (String l : new String(Files.readAllBytes(new File(c.getExternalFilesDir(null), "update.txt").toPath()), StandardCharsets.UTF_8).split("\n")) {
                final int eq = l.indexOf('=');
                if (eq > 0) m.put(l.substring(0, eq).trim(), l.substring(eq + 1).trim());
            }
        } catch (IOException | RuntimeException none) { }
        return m;
    }

    static String version(Context c) {
        final String p = pretend(c).get("version");
        if (p != null) return p;
        try { return c.getPackageManager().getPackageInfo(c.getPackageName(), 0).versionName; }
        catch (android.content.pm.PackageManager.NameNotFoundException e) { return "0"; }
    }

    private static HttpsURLConnection open(String url, String accept, int connectMs, int readMs) throws IOException {
        final HttpsURLConnection c = (HttpsURLConnection) new URL(url).openConnection();
        c.setRequestProperty("User-Agent", "psp2i-remaster-launcher");
        c.setRequestProperty("Accept", accept);
        c.setConnectTimeout(connectMs);
        c.setReadTimeout(readMs);
        final int code = c.getResponseCode();   // follows GitHub's redirect to its storage; never from https to http
        if (code == 200) return c;
        c.disconnect();
        throw new Failure(code == 403 || code == 429 ? "GitHub is busy. Try again later." : "GitHub answered with error " + code + ".");
    }

    static List<UpdateCheck.Release> releases() throws IOException {
        final HttpsURLConnection c = open(UpdateCheck.API, "application/vnd.github+json", 6000, 8000);
        try (InputStream in = c.getInputStream()) {
            final ByteArrayOutputStream out = new ByteArrayOutputStream();
            final byte[] b = new byte[1 << 15];
            for (int n; (n = in.read(b)) > 0; ) {
                out.write(b, 0, n);
                if (out.size() > 4 << 20) throw new Failure("GitHub's answer is too large.");
            }
            return UpdateCheck.parse(out.toString("UTF-8"));
        } catch (IllegalArgumentException e) {
            throw new Failure("GitHub's answer could not be read.");
        } finally {
            c.disconnect();
        }
    }

    static String why(Throwable e) {
        if (e instanceof Failure) return e.getMessage();
        if (e instanceof UnknownHostException || e instanceof ConnectException || e instanceof SocketTimeoutException) return "No connection to GitHub. Check your internet and try again.";
        return "The download stopped. Check your internet and try again.";
    }

    static void cleanup(Context c) {
        final File[] old = new File(c.getCacheDir(), "updates").listFiles();
        if (old != null) for (File f : old) f.delete();
    }

    /* Downloads the APK and checks its size and SHA-256 against GitHub's; only a file that passed is returned. */
    static File fetch(Context c, UpdateCheck.Release r, boolean[] cancel, Progress p) throws IOException {
        final File dir = new File(c.getCacheDir(), "updates"), part = new File(dir, "update.part"), apk = new File(dir, "update.apk");
        if (!dir.isDirectory() && !dir.mkdirs()) throw new Failure("The app could not make its download folder.");
        part.delete(); apk.delete();
        if (r.size <= 0 || r.size > 1L << 30) throw new Failure("The release gives a wrong file size.");
        if (dir.getUsableSpace() < r.size * 2 + (32 << 20)) throw new Failure("Not enough free space: the update needs about " + UpdateCheck.mb(r.size * 2) + ".");
        final MessageDigest md;
        try { md = MessageDigest.getInstance("SHA-256"); } catch (NoSuchAlgorithmException e) { throw new Failure("This device cannot check the download."); }
        final HttpsURLConnection con = open(r.apkUrl, "application/octet-stream", 15000, 30000);
        long n = 0, shown = 0;
        try (InputStream in = con.getInputStream(); OutputStream out = new FileOutputStream(part)) {
            final byte[] b = new byte[1 << 16];
            for (int k; (k = in.read(b)) > 0; ) {
                if (cancel[0]) throw new Failure("Cancelled.");
                if ((n += k) > r.size) throw new Failure("The download is larger than the release says, so it was not used.");
                out.write(b, 0, k);
                md.update(b, 0, k);
                if (n - shown >= 256 << 10) { shown = n; p.at(n, r.size); }
            }
        } catch (IOException e) {
            part.delete();
            throw e;
        } finally {
            con.disconnect();
        }
        final StringBuilder h = new StringBuilder();
        for (byte x : md.digest()) h.append(String.format(Locale.ROOT, "%02x", x));
        if (n != r.size) { part.delete(); throw new Failure("The download is not complete. Try again."); }
        if (!h.toString().equals(r.sha256)) { part.delete(); throw new Failure("The download is damaged or not the real file, so it was not used. Try again."); }
        if (!part.renameTo(apk)) throw new Failure("The app could not save the download.");
        final String local = pretend(c).get("apk");
        return local != null ? new File(local) : apk;
    }

    /* Hands the checked file to Android, which asks the player and refuses a file signed with another key. Slow: off the UI thread. */
    static void install(Context c, File apk) throws IOException {
        final PackageInstaller pi = c.getPackageManager().getPackageInstaller();
        final PackageInstaller.SessionParams sp = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        sp.setAppPackageName(c.getPackageName());
        sp.setSize(apk.length());
        final int id = pi.createSession(sp);
        try (PackageInstaller.Session s = pi.openSession(id)) {
            try (InputStream in = new FileInputStream(apk); OutputStream out = s.openWrite("base.apk", 0, apk.length())) {
                final byte[] b = new byte[1 << 16];
                for (int k; (k = in.read(b)) > 0; ) out.write(b, 0, k);
                s.fsync(out);
            }
            final int flags = PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0);   // the installer adds its answer
            s.commit(PendingIntent.getBroadcast(c, id, new Intent(c, InstallReceiver.class), flags).getIntentSender());
        } catch (IOException | RuntimeException e) {
            pi.abandonSession(id);
            throw e;
        }
    }
}
