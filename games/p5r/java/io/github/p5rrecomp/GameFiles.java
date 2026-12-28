package io.github.p5rrecomp;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileReader;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.LinkedHashSet;
import java.util.Locale;
import java.util.Set;
import java.util.regex.Pattern;

final class GameFiles {
    final Set<File> games = new LinkedHashSet<>();
    private final Set<File> candidates = new LinkedHashSet<>();
    private static final Pattern PROD = Pattern.compile(
            "(?im)^[\\t \uFEFF]*(?:header_key[ \\t]*=[ \\t]*[0-9a-f]{64}|master_key_00[ \\t]*=[ \\t]*[0-9a-f]{32})\\b");
    private static final Pattern TITLE = Pattern.compile(
            "(?im)^[\\t \uFEFF]*[0-9a-f]{32}[ \\t]*=[ \\t]*[0-9a-f]{32}\\b");

    static String keyType(byte[] buf, int size) {
        String text = new String(buf, 0, size, StandardCharsets.UTF_8);
        if (PROD.matcher(text).find()) return "prod.keys";
        return TITLE.matcher(text).find() ? "title.keys" : null;
    }

    static int readKeys(InputStream in, byte[] buf) throws IOException {
        int n = 0, r;
        while (n < buf.length && (r = in.read(buf, n, buf.length - n)) > 0) n += r;
        return n == buf.length && in.read() != -1 ? 0 : n;
    }

    File[] findKeys() {
        File prod = null, title = null;
        byte[] buf = new byte[1 << 20];
        for (File f : candidates) {
            if (f.length() > buf.length) continue;
            try (InputStream in = new FileInputStream(f)) {
                String type = keyType(buf, readKeys(in, buf));
                if ("prod.keys".equals(type) && (prod == null || type.equalsIgnoreCase(f.getName()) && !type.equalsIgnoreCase(prod.getName()))) prod = f;
                if ("title.keys".equals(type) && (title == null || type.equalsIgnoreCase(f.getName()) && !type.equalsIgnoreCase(title.getName()))) title = f;
            } catch (IOException | SecurityException ignored) {}
        }
        return new File[]{prod, title};
    }

    // The old import.txt already records the executable build on line two.
    static String cachedBuild(File data) {
        File dir = new File(data, "spirv");
        try (BufferedReader in = new BufferedReader(new FileReader(new File(dir, "import.txt")))) {
            in.readLine();
            String id = in.readLine(), count = in.readLine();
            if (id == null || !id.matches("[0-9A-F]{16}") || id.equals("0000000000000000")
                    || count == null || !count.matches("[1-9][0-9]* shaders")) return null;
            try (java.nio.file.DirectoryStream<java.nio.file.Path> entries =
                    java.nio.file.Files.newDirectoryStream(dir.toPath(), "*.spv")) {
                for (java.nio.file.Path entry : entries)
                    if (entry.toFile().length() >= 4) return id;
            }
        } catch (IOException | SecurityException | java.nio.file.DirectoryIteratorException ignored) {}
        return null;
    }

    static final class ShaderCheck {
        int total, missing, invalid, failed;
    }

    // On demand only. An import marker counts extracted blocks, including failed translations.
    static ShaderCheck checkShaders(File data) throws IOException {
        File dir = new File(data, "spirv");
        ShaderCheck result = new ShaderCheck();
        Pattern hash = Pattern.compile("[0-9a-fA-F]{16}");
        byte[] magic = new byte[4];
        try (BufferedReader in = new BufferedReader(new FileReader(new File(dir, "results.tsv")))) {
            String header = in.readLine();
            if (header == null || !header.startsWith("hash\tgroup\tstage\tstages_using\tstatus\tms\tspv_bytes\t"))
                throw new IOException("Unknown shader index");
            for (String line; (line = in.readLine()) != null;) {
                String[] fields = line.split("\t", 8);
                if (fields.length < 7 || !hash.matcher(fields[0]).matches()) throw new IOException("Invalid shader row");
                result.total++;
                if (!fields[4].equals("ok") && !fields[4].equals("ok-retry")) { result.failed++; continue; }
                File file = new File(dir, fields[0] + ".spv");
                long size = file.length();
                if (size == 0 && !file.exists()) { result.missing++; continue; }
                if (size < 20 || size % 4 != 0 || !Long.toString(size).equals(fields[6])) { result.invalid++; continue; }
                try (FileInputStream stream = new FileInputStream(file)) {
                    if (stream.read(magic) != 4 || magic[0] != 3 || magic[1] != 2 || magic[2] != 35 || magic[3] != 7)
                        result.invalid++;
                } catch (IOException e) { result.invalid++; }
            }
        }
        if (result.total == 0) throw new IOException("Empty shader index");
        return result;
    }

    void scan(File root, int depth, int limit) {
        ArrayDeque<File> queue = new ArrayDeque<>();
        queue.add(root);
        for (int level = 0; level <= depth && !queue.isEmpty(); level++) {
            for (int left = queue.size(); left > 0; left--) {
                if (--limit < 0) return;
                File[] files = queue.remove().listFiles();
                if (files == null) continue;
                for (File f : files) {
                    String n = f.getName().toLowerCase(Locale.ROOT);
                    if (n.startsWith(".") || n.equals("android") || n.equals("lost+found")
                            || n.equals("spirv") || n.equals("spirv.old") || n.equals("spirv.new")) continue;
                    if (n.endsWith(".nsp") || n.endsWith(".xci")) {
                        if (f.isFile()) games.add(f);
                    } else if (n.endsWith(".keys") && f.isFile()) {
                        if (!n.matches("pipelines_[0-9a-f]+_[0-9a-f]+(_v[0-9]+)?[.]keys")) candidates.add(f);
                    } else if (level < depth && f.isDirectory()) queue.add(f);
                }
            }
        }
    }
}
