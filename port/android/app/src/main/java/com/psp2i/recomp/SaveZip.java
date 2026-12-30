package com.psp2i.recomp;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.TreeMap;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/* Finds this game's save folders in a zip, wherever they sit, and unpacks them into an empty folder.
   A save is a folder with a PARAM.SFO whose SAVEDATA_DIRECTORY is this game's, so a renamed folder, or the files
   zipped without their folder, work too. */
final class SaveZip {
    private static final long MAX_FILE = 32L << 20, MAX_ALL = 128L << 20;

    static final class Bad extends IOException {   /* the message is for the player */
        Bad(String m) { super(m); }
    }

    private SaveZip() { }

    /* the game's data install: 270 MB copied off the disc, not a save */
    static boolean isInstall(String name) { return name.equalsIgnoreCase("NPJH50332GI"); }

    /* the names of the folders made in out (empty: the zip has no save of this game) */
    static List<String> unpack(File zip, File out) throws IOException {
        final ZipFile z;
        try {
            z = new ZipFile(zip, StandardCharsets.ISO_8859_1);   /* never refuses a name; ours are plain letters */
        } catch (IOException e) {
            throw new Bad("it is not a zip, is damaged, or has a password");
        }
        try {
            final Map<String, List<ZipEntry>> dirs = new TreeMap<>();
            for (Enumeration<? extends ZipEntry> en = z.entries(); en.hasMoreElements(); ) {
                final ZipEntry e = en.nextElement();
                final String p = path(e), leaf = leaf(p);
                if (e.isDirectory() || leaf.isEmpty() || leaf.startsWith(".") || p.startsWith("__MACOSX/")) continue;
                final String d = p.substring(0, p.length() - leaf.length());
                List<ZipEntry> l = dirs.get(d);
                if (l == null) dirs.put(d, l = new ArrayList<>());
                l.add(e);
            }
            final Map<String, String> chosen = new TreeMap<>();   /* save name -> its folder in the zip */
            for (Map.Entry<String, List<ZipEntry>> d : dirs.entrySet()) {
                if (d.getValue().size() < 2) continue;
                for (ZipEntry e : d.getValue()) {
                    if (!leaf(path(e)).equalsIgnoreCase("PARAM.SFO")) continue;
                    final String name = saveName(read(z, e, 1 << 16));
                    if (name == null || isInstall(name)) continue;
                    final String had = chosen.get(name);
                    if (had == null || rank(d.getKey()) < rank(had)) chosen.put(name, d.getKey());
                }
            }
            long all = 0;
            for (Map.Entry<String, String> s : chosen.entrySet()) {
                final File to = new File(out, s.getKey());
                if (!to.mkdirs()) throw new IOException("mkdirs");
                for (ZipEntry e : dirs.get(s.getValue())) {
                    final byte[] b = read(z, e, MAX_FILE);
                    if ((all += b.length) > MAX_ALL) throw new Bad("the saves in it are too big");
                    try (OutputStream o = new FileOutputStream(new File(to, leaf(path(e))))) { o.write(b); }
                }
            }
            return new ArrayList<>(chosen.keySet());
        } finally {
            z.close();
        }
    }

    private static String path(ZipEntry e) { return e.getName().replace('\\', '/'); }
    private static String leaf(String p) { return p.substring(p.lastIndexOf('/') + 1); }

    /* the same save twice in one zip: not the copy in a backup folder, then the one nearest the top */
    private static int rank(String dir) {
        int n = dir.toLowerCase(Locale.ROOT).contains("backup") ? 1000 : 0;
        for (int i = 0; i < dir.length(); i++) if (dir.charAt(i) == '/') n++;
        return n;
    }

    private static byte[] read(ZipFile z, ZipEntry e, long most) throws IOException {
        final ByteArrayOutputStream b = new ByteArrayOutputStream();
        final CRC32 crc = new CRC32();
        try (InputStream in = z.getInputStream(e)) {
            final byte[] t = new byte[1 << 16];
            for (int n; (n = in.read(t)) > 0; ) {
                if (b.size() + n > most) throw new Bad("a file in it is too big for a save");
                b.write(t, 0, n);
                crc.update(t, 0, n);
            }
        } catch (Bad x) {
            throw x;
        } catch (IOException x) {
            throw new Bad("it is damaged or has a password");
        }
        if (e.getCrc() != -1 && e.getCrc() != crc.getValue()) throw new Bad("it is damaged or has a password");
        return b.toByteArray();
    }

    /* SAVEDATA_DIRECTORY of a PARAM.SFO, if it is one of this game's */
    static String saveName(byte[] s) {
        try {
            if (s[0] != 0 || s[1] != 'P' || s[2] != 'S' || s[3] != 'F') return null;
            final int names = le(s, 8, 4), values = le(s, 12, 4), count = le(s, 16, 4);
            for (int i = 0; i < count && i < 64; i++) {
                final int e = 20 + 16 * i;
                if (!text(s, names + le(s, e, 2)).equals("SAVEDATA_DIRECTORY")) continue;
                final String n = text(s, values + le(s, e + 12, 4)).toUpperCase(Locale.ROOT);
                return n.matches("NPJH50332[A-Z0-9_]{0,20}") ? n : null;
            }
        } catch (IndexOutOfBoundsException e) {
            return null;
        }
        return null;
    }

    private static String text(byte[] b, int at) {
        int end = at;
        while (b[end] != 0) end++;
        return new String(b, at, end - at, StandardCharsets.ISO_8859_1);
    }

    private static int le(byte[] b, int at, int n) {
        int v = 0;
        for (int i = n - 1; i >= 0; i--) v = v << 8 | (b[at + i] & 0xFF);
        return v;
    }
}
