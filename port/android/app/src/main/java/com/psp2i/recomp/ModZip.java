package com.psp2i.recomp;

import java.io.BufferedInputStream;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.TreeMap;
import java.util.TreeSet;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/* Finds the mods in a zip or a folder, wherever they sit in it, and puts each into the game's mods folder.
   A mod is a folder with one of the things port/host/mods.h lists in it. Everything is copied aside first
   (mods/.import, which the game does not look at), so a bad zip changes nothing. */
final class ModZip {
    static final int MAX_MODS = 64;                      /* as in port/host/mods.c */
    private static final int MAX_FILES = 100000, MAX_NAME = 100;
    private static final long SPARE = 64L << 20;

    static final class Done {
        final List<String> added = new ArrayList<>(), replaced = new ArrayList<>();
    }

    private interface Source {
        InputStream open(String path) throws IOException;
        long size(String path);
        void check(String path, long crc) throws IOException;
    }

    private ModZip() { }

    static Done fromZip(File zip, String zipName, File mods, File backup) throws IOException {
        ZipFile z;
        try {
            z = new ZipFile(zip, StandardCharsets.UTF_8);
        } catch (IllegalArgumentException | IOException e) {   /* names in another alphabet: any that maps every byte */
            try {
                z = new ZipFile(zip, StandardCharsets.ISO_8859_1);
            } catch (IllegalArgumentException | IOException x) {
                throw new SaveZip.Bad(kind(zip));
            }
        }
        final ZipFile f = z;
        try {
            final Map<String, ZipEntry> all = new TreeMap<>();
            for (Enumeration<? extends ZipEntry> en = f.entries(); en.hasMoreElements(); ) {
                final ZipEntry e = en.nextElement();
                if (!e.isDirectory()) all.put(e.getName().replace('\\', '/'), e);
                if (all.size() > MAX_FILES) throw new SaveZip.Bad("there are too many files in it for a mod");
            }
            return install(new ArrayList<>(all.keySet()), new Source() {
                public InputStream open(String p) throws IOException { return f.getInputStream(all.get(p)); }
                public long size(String p) { return all.get(p).getSize(); }
                public void check(String p, long crc) throws IOException {
                    if (all.get(p).getCrc() != -1 && all.get(p).getCrc() != crc) throw new SaveZip.Bad("it is damaged or has a password");
                }
            }, zipName.replaceAll("(?i)\\.zip$", ""), mods, backup);
        } finally {
            f.close();
        }
    }

    static Done fromFolder(final File dir, File mods, File backup) throws IOException {
        final String d = dir.getCanonicalPath() + "/", m = mods.getCanonicalPath() + "/";
        if (d.startsWith(m)) throw new SaveZip.Bad("it is already in the game's mods folder");
        if (m.startsWith(d)) throw new SaveZip.Bad("the game's own folder is inside it. Pick the mod's folder itself");
        final List<String> all = new ArrayList<>();
        walk(dir, "", all, 0);
        return install(all, new Source() {
            public InputStream open(String p) throws IOException { return new FileInputStream(new File(dir, p)); }
            public long size(String p) { return new File(dir, p).length(); }
            public void check(String p, long crc) { }
        }, dir.getName(), mods, backup);
    }

    private static void walk(File dir, String at, List<String> out, int depth) throws IOException {
        final File[] l = dir.listFiles();
        if (l == null || depth > 24) return;
        for (File f : l) {
            if (f.isDirectory()) walk(f, at + f.getName() + "/", out, depth + 1);
            else out.add(at + f.getName());
            if (out.size() > MAX_FILES) throw new SaveZip.Bad("there are too many files in it for a mod. Pick the mod's folder itself");
        }
    }

    private static String kind(File f) {
        final byte[] b = new byte[4];
        try (InputStream in = new FileInputStream(f)) {
            if (in.read(b) == 4) {
                if (b[0] == '7' && b[1] == 'z') return "it is a 7z file. Unpack it, then pick the folder instead";
                if (b[0] == 'R' && b[1] == 'a' && b[2] == 'r') return "it is a RAR file. Unpack it, then pick the folder instead";
            }
        } catch (IOException e) {
        }
        return "it is not a zip, or it is damaged";
    }

    /* names that climb out of the folder, and what computers leave behind */
    private static boolean skip(String p) {
        if (p.isEmpty() || p.startsWith("/") || p.indexOf(':') >= 0 || p.indexOf('\0') >= 0) return true;
        for (String s : p.split("/", -1))
            if (s.isEmpty() || s.startsWith(".") || s.equals("__MACOSX") || s.equalsIgnoreCase("Thumbs.db") || s.equalsIgnoreCase("desktop.ini")) return true;
        return false;
    }

    /* the folder of the mod this file shows there is, "" for the top; null: this file says nothing */
    private static String rootOf(String p) {
        final String s = "/" + p, low = s.toLowerCase(Locale.ROOT);
        final int g = low.indexOf("/psp_game/");
        if (g >= 0) return s.substring(0, low.startsWith("/files", g - 6) && g >= 6 ? g - 6 + 1 : g + 1).substring(1);
        final int cut = low.lastIndexOf('/') + 1;
        final String leaf = low.substring(cut), dir = s.substring(1, cut);
        if (leaf.equals("textures.ini") && ("/" + dir).toLowerCase(Locale.ROOT).endsWith("/textures/")) return dir.substring(0, dir.length() - 9);
        return leaf.equals("mod.ini") || leaf.equals("cheats.ini") || leaf.equals("npjh50332.ini") || leaf.equals("boost.txt") || leaf.equals("textures.ini") ? dir : null;
    }

    private static String clean(String n) {
        String s = n.replaceAll("[\\\\/:*?\"<>|\\p{Cntrl}]", " ").replaceAll("^[. ]+|[. ]+$", "");
        while (s.getBytes(StandardCharsets.UTF_8).length > MAX_NAME) s = s.substring(0, s.offsetByCodePoints(s.length(), -1));
        s = s.trim();
        return s.isEmpty() ? "Mod" : s;
    }

    /* name= of a mod.ini, null if there is none */
    private static String title(File mod) {
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(new File(mod, "mod.ini")), StandardCharsets.UTF_8))) {
            for (String l; (l = r.readLine()) != null; ) {
                final int q = l.indexOf('=');
                if (q > 0 && l.substring(0, q).replace("\uFEFF", "").trim().equalsIgnoreCase("name") && !l.substring(q + 1).trim().isEmpty()) return l.substring(q + 1).trim();
            }
        } catch (IOException e) {
        }
        return null;
    }

    private static Done install(List<String> all, Source src, String outer, File mods, File backup) throws IOException {
        final TreeSet<String> roots = new TreeSet<>();
        final List<String> use = new ArrayList<>();
        for (String p : all) {
            if (skip(p)) continue;
            use.add(p);
            if (("/" + p).toLowerCase(Locale.ROOT).endsWith("/hdui/textures.ini"))
                throw new SaveZip.Bad("it is the HD texture pack. Import it in Settings, Saves, HD texture pack");
            final String r = rootOf(p);
            if (r != null) roots.add(r);
        }
        for (String r : new ArrayList<>(roots))            /* a mod inside a mod is a part of it */
            for (String q : roots) if (!q.equals(r) && r.startsWith(q)) { roots.remove(r); break; }
        final Done done = new Done();
        if (roots.isEmpty()) return done;

        final Map<String, String> have = new TreeMap<>();  /* lower-case folder or title -> the folder */
        int count = 0;
        final File[] now = mods.listFiles();
        if (now != null) for (File f : now) if (f.isDirectory() && !f.getName().startsWith(".")) {
            count++;
            final String t = title(f);
            if (t != null) have.put(t.toLowerCase(Locale.ROOT), f.getName());
        }
        if (now != null) for (File f : now) if (f.isDirectory() && !f.getName().startsWith(".")) have.put(f.getName().toLowerCase(Locale.ROOT), f.getName());

        long need = 0;
        for (String p : use) for (String r : roots) if (p.startsWith(r)) need += Math.max(0, src.size(p));
        final File stage = new File(mods, ".import");
        delete(stage);
        try {
            if (!stage.mkdirs()) throw new SaveZip.Bad("the game's mods folder cannot be written");
            if (need + SPARE > stage.getUsableSpace()) throw new SaveZip.Bad("there is not enough free space (" + (need >> 20) + " MB needed)");
            final Map<File, String> made = new TreeMap<>();
            int k = 0;
            long left = need + SPARE;                       /* a zip can lie about its sizes */
            for (String r : roots) {
                final File to = new File(stage, "m" + k++);
                final String root = to.getCanonicalPath() + File.separator;
                for (String p : use) {
                    if (!p.startsWith(r)) continue;
                    final File out = new File(to, p.substring(r.length()));
                    if (!out.getCanonicalPath().startsWith(root)) continue;
                    left -= copy(src, p, out, left);
                }
                final String t = r.isEmpty() ? outer : r.substring(r.lastIndexOf('/', r.length() - 2) + 1, r.length() - 1);
                made.put(to, clean(t));
            }
            int fresh = 0;
            final Map<File, String> dest = new TreeMap<>();
            final TreeSet<String> taken = new TreeSet<>();
            for (Map.Entry<File, String> m : made.entrySet()) {
                final String t = title(m.getKey());
                String at = have.get(m.getValue().toLowerCase(Locale.ROOT));
                if (at == null && t != null) at = have.get(t.toLowerCase(Locale.ROOT));
                if (at == null) { at = m.getValue(); fresh++; }
                final String base = at;
                for (int i = 2; !taken.add(at.toLowerCase(Locale.ROOT)); i++) { if (i == 2 && have.containsValue(base)) fresh++; at = base + " " + i; }
                dest.put(m.getKey(), at);
            }
            if (count + fresh > MAX_MODS) throw new SaveZip.Bad("the game has room for " + MAX_MODS + " mods. Remove some first");
            for (Map.Entry<File, String> m : dest.entrySet()) {
                final File to = new File(mods, m.getValue()), old = new File(backup, m.getValue());
                final boolean was = to.exists();
                if (was) {                                  /* the version before is kept, once */
                    delete(old);
                    if (!backup.isDirectory() && !backup.mkdirs() || !to.renameTo(old)) throw new IOException("backup of " + to);
                }
                if (!m.getKey().renameTo(to)) {
                    if (was) old.renameTo(to);
                    throw new IOException("rename to " + to);
                }
                final String t = title(to);
                (was ? done.replaced : done.added).add(t != null ? t : m.getValue());
            }
            Collections.sort(done.added, String.CASE_INSENSITIVE_ORDER);
            Collections.sort(done.replaced, String.CASE_INSENSITIVE_ORDER);
            return done;
        } finally {
            delete(stage);
        }
    }

    private static long copy(Source src, String p, File out, long most) throws IOException {
        final File dir = out.getParentFile();
        if (dir == null || !dir.isDirectory() && !dir.mkdirs()) throw new IOException("mkdirs " + out);
        final CRC32 crc = new CRC32();
        long n = 0;
        try (OutputStream o = new FileOutputStream(out)) {
            final InputStream raw;
            try {
                raw = src.open(p);
            } catch (IOException e) {
                throw new SaveZip.Bad("it is damaged or has a password");
            }
            if (raw == null) throw new SaveZip.Bad("it is damaged");
            try (InputStream in = new BufferedInputStream(raw, 1 << 16)) {
                final byte[] b = new byte[1 << 16];
                for (;;) {
                    final int k;
                    try {
                        k = in.read(b);
                    } catch (IOException e) {
                        throw new SaveZip.Bad("it is damaged or has a password");
                    }
                    if (k <= 0) break;
                    if ((n += k) > most) throw new SaveZip.Bad("it is damaged: a file is bigger than it says");
                    o.write(b, 0, k);
                    crc.update(b, 0, k);
                }
            }
        }
        src.check(p, crc.getValue());
        return n;
    }

    private static void delete(File f) {   /* mods/.import, or the kept version a newer one takes the place of */
        final File[] l = f.listFiles();
        if (l != null) for (File c : l) delete(c);
        f.delete();
    }

    /* what to tell the player */
    static String says(Done d) {
        if (d.added.isEmpty() && d.replaced.isEmpty()) return "No mod found in there\nA mod has a mod.ini, textures.ini, cheats.ini, boost.txt or a files folder";
        String s = "";
        if (!d.added.isEmpty()) s = "Added " + list(d.added) + ". Switch " + (d.added.size() == 1 ? "it" : "them") + " on in the Mods tab";
        if (!d.replaced.isEmpty()) s += (s.isEmpty() ? "" : "\n") + "Updated " + list(d.replaced) + ". Restart the game to be sure all of it is used";
        return s;
    }
    private static String list(List<String> l) { return l.size() == 1 ? l.get(0) : l.size() == 2 ? l.get(0) + " and " + l.get(1) : l.size() + " mods"; }
}
