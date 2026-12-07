package com.joolace.t5jool;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.Charset;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * 0.18: installs a mod or custom map into <game>/mods/<name>/ from what players usually download:
 * a .zip (with or without a mods/ folder inside, or the files at its root) or an already extracted
 * folder. The mod's folder is where its .ff files are; everything below it is copied, nothing above.
 */
final class ModInstaller {
    interface Progress { void step(String message); }
    interface Opener { InputStream open() throws IOException; }

    static final class Result {
        final List<String> installed = new ArrayList<>();
        final List<String> warnings = new ArrayList<>();
        String error;
    }

    private ModInstaller() {}

    /** Folder name a mod gets: letters, digits, '_', '-', '.'; anything else becomes '_'. */
    static String cleanName(String raw) {
        String s = raw == null ? "" : raw.trim();
        StringBuilder b = new StringBuilder();
        for (char c : s.toCharArray())
            b.append(Character.isLetterOrDigit(c) || c == '_' || c == '-' || c == '.' ? c : '_');
        String out = b.toString().replaceAll("_+", "_").replaceAll("^[_.]+|[_.]+$", "");
        return out.isEmpty() ? "mod" : out;
    }

    static String stem(String fileName) {
        String n = fileName == null ? "" : fileName;
        int slash = Math.max(n.lastIndexOf('/'), n.lastIndexOf('\\'));
        n = n.substring(slash + 1);
        int dot = n.lastIndexOf('.');
        return dot > 0 ? n.substring(0, dot) : n;
    }

    private static boolean skipped(String path) {
        for (String seg : path.split("/"))
            if (seg.startsWith(".") || seg.equalsIgnoreCase("__MACOSX"))
                return true;
        return false;
    }

    /**
     * Mod roots (path prefix ending in '/', or "" for the archive's root) -> mod name. A mods/<name>/
     * folder inside wins (several of them are several mods); otherwise the shallowest folder that
     * holds a .ff is the mod, named after that folder, or after the archive when it is the root.
     */
    static Map<String, String> roots(List<String> paths, String fallbackName) {
        Map<String, String> byMods = new LinkedHashMap<>();
        String best = null;
        int bestDepth = Integer.MAX_VALUE;
        for (String p : paths) {
            if (!p.toLowerCase(Locale.US).endsWith(".ff") || skipped(p))
                continue;
            String[] segs = p.split("/");
            for (int i = 0; i + 2 < segs.length; ++i)
                if (segs[i].equalsIgnoreCase("mods")) {
                    StringBuilder root = new StringBuilder();
                    for (int j = 0; j <= i + 1; ++j)
                        root.append(segs[j]).append('/');
                    byMods.put(root.toString(), cleanName(segs[i + 1]));
                    break;
                }
            int depth = segs.length - 1;
            if (depth < bestDepth) {
                bestDepth = depth;
                best = p.substring(0, p.length() - segs[segs.length - 1].length());
            }
        }
        if (!byMods.isEmpty())
            return byMods;
        Map<String, String> out = new LinkedHashMap<>();
        if (best == null)
            return out;
        if (best.isEmpty())
            out.put("", cleanName(fallbackName));
        else {
            String[] segs = best.split("/");
            out.put(best, cleanName(segs[segs.length - 1]));
        }
        return out;
    }

    /** Relative path inside the mod, or null when the entry is outside it or unsafe. */
    private static String inside(String path, String root) {
        if (!path.startsWith(root) || skipped(path))
            return null;
        String rel = path.substring(root.length());
        if (rel.isEmpty())
            return null;
        for (String seg : rel.split("/"))
            if (seg.equals(".."))
                return null;
        return rel;
    }

    private static ZipInputStream zip(Opener open, Charset cs) throws IOException {
        return new ZipInputStream(open.open(), cs);
    }

    private static List<String> listZip(Opener open, Charset cs) throws IOException {
        List<String> names = new ArrayList<>();
        try (ZipInputStream z = zip(open, cs)) {
            for (ZipEntry e; (e = z.getNextEntry()) != null; )
                if (!e.isDirectory())
                    names.add(e.getName().replace('\\', '/'));
        }
        return names;
    }

    static Result installZip(Opener open, String zipName, File modsDir, Progress progress) {
        Result r = new Result();
        Charset cs = StandardCharsets.UTF_8;
        List<String> names;
        try {
            progress.step("Reading " + zipName);
            try {
                names = listZip(open, cs);
            } catch (IllegalArgumentException badName) {   // names not in UTF-8 (older Windows zips)
                cs = Charset.forName("IBM437");
                names = listZip(open, cs);
            }
        } catch (Exception e) {
            r.error = zipName + " could not be read as a .zip: " + e.getMessage();
            return r;
        }
        Map<String, String> roots = roots(names, stem(zipName));
        if (roots.isEmpty()) {
            r.error = zipName + " has no .ff file, so it is not a Black Ops mod or map. "
                + "If it holds another archive (.7z, .rar, .exe), extract that first.";
            return r;
        }
        long files = 0;
        try (ZipInputStream z = zip(open, cs)) {
            byte[] buf = new byte[1 << 16];
            for (ZipEntry e; (e = z.getNextEntry()) != null; ) {
                if (e.isDirectory())
                    continue;
                String path = e.getName().replace('\\', '/');
                for (Map.Entry<String, String> root : roots.entrySet()) {
                    String rel = inside(path, root.getKey());
                    if (rel == null)
                        continue;
                    File out = new File(new File(modsDir, root.getValue()), rel);
                    out.getParentFile().mkdirs();
                    if (++files % 20 == 1)
                        progress.step(root.getValue() + ": " + rel);
                    try (OutputStream o = new FileOutputStream(out)) {
                        for (int n; (n = z.read(buf)) > 0; )
                            o.write(buf, 0, n);
                    }
                    break;
                }
            }
        } catch (Exception e) {
            r.error = "Copying " + zipName + " failed: " + e.getMessage()
                + (String.valueOf(e.getMessage()).contains("ENOSPC") ? " (the storage is full)" : "");
            return r;
        }
        finish(r, roots.values(), modsDir);
        return r;
    }

    private static void walk(File dir, String prefix, List<String> out, int depth) {
        File[] list = dir.listFiles();
        if (list == null || depth > 8)
            return;
        for (File f : list) {
            if (f.isDirectory())
                walk(f, prefix + f.getName() + "/", out, depth + 1);
            else
                out.add(prefix + f.getName());
        }
    }

    static Result installFolder(File src, File modsDir, Progress progress) {
        Result r = new Result();
        if (!src.isDirectory()) {
            r.error = "Cannot open the folder " + src.getPath();
            return r;
        }
        List<String> paths = new ArrayList<>();
        walk(src, "", paths, 0);
        Map<String, String> roots = roots(paths, src.getName());
        if (roots.isEmpty()) {
            r.error = "No .ff file in " + src.getName() + ", so it is not a Black Ops mod or map. "
                + "If it holds an archive (.zip, .7z, .rar, .exe), extract that first.";
            return r;
        }
        long files = 0;
        byte[] buf = new byte[1 << 16];
        try {
            for (String path : paths)
                for (Map.Entry<String, String> root : roots.entrySet()) {
                    String rel = inside(path, root.getKey());
                    if (rel == null)
                        continue;
                    File in = new File(src, path), out = new File(new File(modsDir, root.getValue()), rel);
                    if (in.getCanonicalPath().equals(out.getCanonicalPath()))
                        break;   // already where it belongs
                    out.getParentFile().mkdirs();
                    if (++files % 20 == 1)
                        progress.step(root.getValue() + ": " + rel);
                    try (InputStream i = new java.io.FileInputStream(in); OutputStream o = new FileOutputStream(out)) {
                        for (int n; (n = i.read(buf)) > 0; )
                            o.write(buf, 0, n);
                    }
                    break;
                }
        } catch (Exception e) {
            r.error = "Copying failed: " + e.getMessage();
            return r;
        }
        finish(r, roots.values(), modsDir);
        return r;
    }

    /** Loose files (the .ff files and whatever goes with them) into mods/<name>/. */
    static Result installFiles(List<String> names, List<Opener> files, String modName, File modsDir, Progress progress) {
        Result r = new Result();
        String name = cleanName(modName);
        File dir = new File(modsDir, name);
        dir.mkdirs();
        byte[] buf = new byte[1 << 16];
        try {
            for (int k = 0; k < files.size(); ++k) {
                String file = new File(names.get(k)).getName();
                progress.step(name + ": " + file);
                try (InputStream i = files.get(k).open(); OutputStream o = new FileOutputStream(new File(dir, file))) {
                    for (int n; (n = i.read(buf)) > 0; )
                        o.write(buf, 0, n);
                }
            }
        } catch (Exception e) {
            r.error = "Copying failed: " + e.getMessage();
            return r;
        }
        List<String> one = new ArrayList<>();
        one.add(name);
        finish(r, one, modsDir);
        return r;
    }

    // ------------------------------------------------------------------ archives inside a Windows .exe
    // A mod's .exe is usually a self-extracting archive: a small Windows program with the archive
    // appended. A 7-Zip or zip archive is found by its signature and opened from there; Inno Setup,
    // NSIS and RAR installers use formats this does not read, so they get an explanation instead.
    private static final byte[] SIG_7Z = { '7', 'z', (byte) 0xBC, (byte) 0xAF, 0x27, 0x1C };
    private static final byte[] SIG_ZIP = { 'P', 'K', 3, 4 };
    private static final byte[] SIG_RAR = { 'R', 'a', 'r', '!', 0x1A, 0x07 };
    private static final byte[] SIG_INNO = "Inno Setup Setup Data".getBytes(StandardCharsets.US_ASCII);
    private static final byte[] SIG_NSIS = "NullsoftInst".getBytes(StandardCharsets.US_ASCII);

    /** First offsets (or -1) of each signature, in a single pass. */
    static long[] scanSignatures(File f, Progress progress) throws IOException {
        byte[][] sigs = { SIG_7Z, SIG_ZIP, SIG_RAR, SIG_INNO, SIG_NSIS };
        long[] at = { -1, -1, -1, -1, -1 };
        byte[] buf = new byte[1 << 20];
        int keep = 32;
        long base = 0;
        int have = 0;
        try (InputStream in = new java.io.FileInputStream(f)) {
            for (int n; (n = in.read(buf, have, buf.length - have)) > 0; ) {
                int len = have + n;
                for (int s = 0; s < sigs.length; ++s) {
                    if (at[s] >= 0)
                        continue;
                    byte[] sig = sigs[s];
                    outer:
                    for (int i = 0; i + sig.length <= len; ++i) {
                        for (int k = 0; k < sig.length; ++k)
                            if (buf[i + k] != sig[k])
                                continue outer;
                        if (base + i == 0 && s == 1)
                            continue;   // a plain zip renamed .exe is not an installer, but still fine below
                        at[s] = base + i;
                        break;
                    }
                }
                int carry = Math.min(keep, len);
                System.arraycopy(buf, len - carry, buf, 0, carry);
                base += len - carry;
                have = carry;
                if (base % (64L << 20) < (1 << 20))
                    progress.step("Looking inside the installer: " + (base >> 20) + " MB");
            }
        }
        return at;
    }

    /** A read-only channel over [offset, end) of a file, so an archive inside an .exe opens as its own file. */
    private static final class OffsetChannel implements java.nio.channels.SeekableByteChannel {
        private final java.nio.channels.FileChannel ch;
        private final long offset;
        private long pos;
        OffsetChannel(File f, long offset) throws IOException {
            this.ch = new java.io.RandomAccessFile(f, "r").getChannel();
            this.offset = offset;
        }
        @Override public int read(java.nio.ByteBuffer dst) throws IOException {
            int n = ch.read(dst, offset + pos);
            if (n > 0) pos += n;
            return n;
        }
        @Override public int write(java.nio.ByteBuffer src) throws IOException { throw new java.nio.channels.NonWritableChannelException(); }
        @Override public long position() { return pos; }
        @Override public java.nio.channels.SeekableByteChannel position(long p) { pos = p; return this; }
        @Override public long size() throws IOException { return ch.size() - offset; }
        @Override public java.nio.channels.SeekableByteChannel truncate(long size) { throw new java.nio.channels.NonWritableChannelException(); }
        @Override public boolean isOpen() { return ch.isOpen(); }
        @Override public void close() throws IOException { ch.close(); }
    }

    static Result install7z(File file, long offset, String archiveName, File modsDir, Progress progress) {
        Result r = new Result();
        List<String> names = new ArrayList<>();
        try (org.apache.commons.compress.archivers.sevenz.SevenZFile z = org.apache.commons.compress.archivers.sevenz.SevenZFile
                 .builder().setSeekableByteChannel(new OffsetChannel(file, offset)).get()) {
            for (org.apache.commons.compress.archivers.sevenz.SevenZArchiveEntry e : z.getEntries())
                if (!e.isDirectory())
                    names.add(e.getName().replace('\\', '/'));
        } catch (Exception e) {
            r.error = archiveName + " could not be read as a 7-Zip archive: " + e.getMessage();
            return r;
        }
        Map<String, String> roots = roots(names, stem(archiveName));
        if (roots.isEmpty()) {
            r.error = archiveName + " has no .ff file, so it is not a Black Ops mod or map.";
            return r;
        }
        long files = 0;
        byte[] buf = new byte[1 << 16];
        try (org.apache.commons.compress.archivers.sevenz.SevenZFile z = org.apache.commons.compress.archivers.sevenz.SevenZFile
                 .builder().setSeekableByteChannel(new OffsetChannel(file, offset)).get()) {
            for (org.apache.commons.compress.archivers.sevenz.SevenZArchiveEntry e; (e = z.getNextEntry()) != null; ) {
                if (e.isDirectory())
                    continue;
                String path = e.getName().replace('\\', '/');
                for (Map.Entry<String, String> root : roots.entrySet()) {
                    String rel = inside(path, root.getKey());
                    if (rel == null)
                        continue;
                    File out = new File(new File(modsDir, root.getValue()), rel);
                    out.getParentFile().mkdirs();
                    if (++files % 20 == 1)
                        progress.step(root.getValue() + ": " + rel);
                    try (OutputStream o = new FileOutputStream(out)) {
                        for (int n; (n = z.read(buf)) > 0; )
                            o.write(buf, 0, n);
                    }
                    break;
                }
            }
        } catch (Exception e) {
            r.error = "Copying " + archiveName + " failed: " + e.getMessage();
            return r;
        }
        finish(r, roots.values(), modsDir);
        return r;
    }

    /** A Windows .exe (already copied to a local file): open the archive inside it if it is one we read. */
    static Result installExe(File exe, String exeName, File modsDir, Progress progress) {
        Result r = new Result();
        long[] at;
        try {
            at = scanSignatures(exe, progress);
        } catch (IOException e) {
            r.error = "Reading " + exeName + " failed: " + e.getMessage();
            return r;
        }
        if (at[0] >= 0) {
            Result z = install7z(exe, at[0], exeName, modsDir, progress);
            if (z.error == null || at[1] < 0)
                return z;
        }
        if (at[1] >= 0) {
            final long off = at[1];
            return installZip(() -> {
                InputStream in = new java.io.FileInputStream(exe);
                for (long left = off; left > 0; ) {
                    long k = in.skip(left);
                    if (k <= 0) throw new IOException("short file");
                    left -= k;
                }
                return in;
            }, exeName, modsDir, progress);
        }
        String kind = at[3] >= 0 ? "an Inno Setup installer" : at[4] >= 0 ? "an NSIS installer"
            : at[2] >= 0 ? "a RAR self-extracting archive" : "a Windows program with no archive this can read";
        r.error = exeName + " is " + kind + ", which the launcher can't unpack yet. "
            + (at[2] >= 0 ? "Open it with an archive app on this device (ZArchiver, RAR) and extract it, "
                          : "Run it on a PC (pointing it at any folder) or open it there with 7-Zip, ")
            + "then install the mods/<name> folder it creates.";
        return r;
    }

    private static void finish(Result r, Iterable<String> names, File modsDir) {
        for (String name : names) {
            File dir = new File(modsDir, name);
            r.installed.add(name);
            if (!new File(dir, "mod.ff").isFile())
                r.warnings.add(name + " has no mod.ff: the launcher lists only mods with one, "
                    + "and the game may need files that came separately (a base mod or a patch)");
        }
    }
}
