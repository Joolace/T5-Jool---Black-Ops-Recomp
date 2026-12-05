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
