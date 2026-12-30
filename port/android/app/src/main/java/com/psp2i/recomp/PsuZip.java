package com.psp2i.recomp;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Enumeration;
import java.util.Map;
import java.util.TreeMap;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/* Takes the files the sound import knows out of a zip of the player's own PSU folder, wherever they sit in it, and
   puts them side by side in a folder. Everything else in the zip is left alone. */
final class PsuZip {
    interface Wants { boolean file(String name); }
    interface Progress { void at(int percent); }

    private static final long SPARE = 160L << 20;   /* what the import makes from them afterwards, and some room */

    private PsuZip() { }

    /* how many files were unpacked into out; 0: the zip has none of them */
    static int unpack(File zip, File out, Wants wants, Progress pr) throws IOException {
        final ZipFile z;
        try {
            z = new ZipFile(zip, StandardCharsets.ISO_8859_1);   /* never refuses a name; ours are plain letters */
        } catch (IOException | IllegalArgumentException e) {
            throw new SaveZip.Bad("it is not a zip, is damaged, or has a password");
        }
        try {
            final Map<String, ZipEntry> take = new TreeMap<>();
            for (Enumeration<? extends ZipEntry> en = z.entries(); en.hasMoreElements(); ) {
                final ZipEntry e = en.nextElement();
                final String path = e.getName().replace('\\', '/'), name = path.substring(path.lastIndexOf('/') + 1);
                if (e.isDirectory() || e.getSize() <= 0 || !wants.file(name)) continue;
                final ZipEntry had = take.get(name);   /* twice in the zip: the one nearest the top */
                if (had == null || depth(e) < depth(had)) take.put(name, e);
            }
            if (take.isEmpty()) return 0;
            long all = 0, done = 0;
            for (ZipEntry e : take.values()) all += e.getSize();
            final long lacks = all + SPARE - out.getUsableSpace();
            if (lacks > 0) throw new SaveZip.Bad("it needs " + ((lacks >> 20) + 1) + " MB more free space to unpack");
            final byte[] b = new byte[1 << 18];
            for (Map.Entry<String, ZipEntry> t : take.entrySet()) {
                final ZipEntry e = t.getValue();
                long n = 0;
                try (InputStream in = open(z, e); OutputStream o = new FileOutputStream(new File(out, t.getKey()))) {
                    for (int k; (k = read(in, b)) > 0; ) {
                        if ((n += k) > e.getSize()) throw new SaveZip.Bad("it is damaged");
                        o.write(b, 0, k);
                        pr.at((int) ((done + n) * 100 / all));
                    }
                }
                if (n != e.getSize()) throw new SaveZip.Bad("it is damaged");
                done += n;
            }
            return take.size();
        } finally {
            z.close();
        }
    }

    private static int depth(ZipEntry e) {
        final String n = e.getName().replace('\\', '/');
        return n.length() - n.replace("/", "").length();
    }

    private static InputStream open(ZipFile z, ZipEntry e) throws IOException {
        try {
            final InputStream in = z.getInputStream(e);
            if (in != null) return in;
        } catch (IOException x) { /* told below */ }
        throw new SaveZip.Bad("it has a password, or a packing this app cannot read. Make a normal zip");
    }

    private static int read(InputStream in, byte[] b) throws IOException {
        try { return in.read(b); }
        catch (IOException x) { throw new SaveZip.Bad("it is damaged, or it has a password"); }
    }
}
