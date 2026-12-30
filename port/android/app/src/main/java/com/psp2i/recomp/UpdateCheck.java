/* Parts from Peanuts Native, MIT License, (c) 2026 seedds, Swap2-Native contributors, EddizEge: see assets/LICENSE-peanuts-native.txt */
package com.psp2i.recomp;

import java.net.URI;
import java.net.URISyntaxException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/* The launcher's update decisions: reads GitHub's list of releases, compares versions, finds the APK and its SHA-256.
   Plain Java, tested on the JVM (port/tests/launcher). */
final class UpdateCheck {
    private UpdateCheck() {}

    static final String API = "https://api.github.com/repos/stiben7/PSP2I_Recomp/releases?per_page=20";

    static final class Release {
        String tag = "", notes = "", apkUrl = "", sha256;
        long size;
        boolean draft, test;
        int[] version;
        String name() { return text(tag); }
    }

    /* v0.4-android, 0.5, v0.5.1-android, v0.5-test2-android: {major, minor, patch, test number}; a finished version ranks above its tests */
    private static final Pattern TAG = Pattern.compile("[vV]?(\\d{1,5})\\.(\\d{1,5})(?:\\.(\\d{1,5}))?(?:-test(\\d{1,4}))?(?:-android)?");
    private static final int FINAL = Integer.MAX_VALUE;

    static int[] version(String s) {
        if (s == null) return null;
        final Matcher m = TAG.matcher(s.trim());
        if (!m.matches()) return null;
        return new int[] { Integer.parseInt(m.group(1)), Integer.parseInt(m.group(2)),
                           m.group(3) == null ? 0 : Integer.parseInt(m.group(3)), m.group(4) == null ? FINAL : Integer.parseInt(m.group(4)) };
    }

    static int compare(int[] a, int[] b) {
        for (int i = 0; i < 4; i++) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
        return 0;
    }

    /* "0.4" for v0.4-android, "0.5 test 2" for v0.5-test2-android */
    static String text(String tag) {
        final int[] v = version(tag);
        if (v == null) return tag;
        return v[0] + "." + v[1] + (v[2] > 0 ? "." + v[2] : "") + (v[3] != FINAL ? " test " + v[3] : "");
    }

    /* The releases this app can take, newest first; IllegalArgumentException when the answer is not a list of releases */
    static List<Release> parse(String json) {
        final Object root = Json.parse(json);
        if (!(root instanceof List)) throw new IllegalArgumentException("not a list of releases");
        final List<Release> out = new ArrayList<>();
        for (Object o : (List<?>) root) {
            if (!(o instanceof Map)) continue;
            final Map<?, ?> r = (Map<?, ?>) o;
            final Release x = new Release();
            final String tag = Json.str(r, "tag_name"), body = Json.str(r, "body");
            x.version = version(tag);
            if (x.version == null || Json.bool(r, "draft")) continue;
            x.tag = tag;
            x.notes = body != null ? body : "";
            x.test = Json.bool(r, "prerelease") || x.version[3] != FINAL;
            final Object as = r.get("assets");
            if (as instanceof List) for (Object a : (List<?>) as) {
                if (!(a instanceof Map) || !x.apkUrl.isEmpty()) continue;
                final Map<?, ?> m = (Map<?, ?>) a;
                final String n = Json.str(m, "name"), u = Json.str(m, "browser_download_url"), d = sha256(Json.str(m, "digest"));
                if (n == null || !n.toLowerCase(Locale.ROOT).endsWith(".apk") || !ours(u) || d == null) continue;
                x.apkUrl = u;
                x.size = Json.num(m, "size");
                x.sha256 = d;
            }
            if (!x.apkUrl.isEmpty()) out.add(x);
        }
        Collections.sort(out, (a, b) -> compare(b.version, a.version));
        return out;
    }

    /* an APK is taken only from this project's own releases on GitHub */
    static boolean ours(String url) {
        if (url == null) return false;
        try {
            final URI u = new URI(url);
            return "https".equals(u.getScheme()) && "github.com".equalsIgnoreCase(u.getHost()) && u.getRawUserInfo() == null && u.getPort() == -1
                   && u.getPath() != null && u.getPath().equals(u.normalize().getPath())
                   && u.getPath().startsWith("/stiben7/PSP2I_Recomp/releases/download/");
        } catch (URISyntaxException e) {
            return false;
        }
    }

    /* GitHub's "sha256:<64 hex digits>" in lower case, or null: such a file cannot be checked, so it is never offered */
    static String sha256(String digest) {
        if (digest == null || !digest.toLowerCase(Locale.ROOT).startsWith("sha256:")) return null;
        final String h = digest.substring(7).trim().toLowerCase(Locale.ROOT);
        return h.matches("[0-9a-f]{64}") ? h : null;
    }

    /* Everything newer than this app, newest first; test builds only when asked for */
    static List<Release> newer(List<Release> all, String current, boolean tests) {
        final List<Release> out = new ArrayList<>();
        final int[] now = version(current);
        if (now == null) return out;
        for (Release r : all) if (compare(r.version, now) > 0 && (tests || !r.test)) out.add(r);
        return out;
    }

    /* The changes only: the part under "New in ..." when the notes have one (they also hold how to install, credits and limits) */
    static List<ReleaseNotes.Block> changes(String notes) {
        final List<ReleaseNotes.Block> all = ReleaseNotes.parse(notes), out = new ArrayList<>();
        int level = 0;
        for (ReleaseNotes.Block b : all) {
            final boolean head = b.kind == ReleaseNotes.Kind.HEADING;
            if (level == 0) {
                if (head && b.text.toLowerCase(Locale.ROOT).startsWith("new in")) level = b.level;
                continue;
            }
            if (head && b.level <= level) break;
            out.add(b);
        }
        return out.isEmpty() ? all : out;
    }

    static String mb(long bytes) { return String.format(Locale.US, "%.1f MB", bytes / 1048576.0); }
}
