package io.github.p5rrecomp;

import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Only protocol fields are copied. Never include raw exception text, log lines or exit history. */
final class AnonymousReport {
    static String signal(String line) {
        Matcher m = Pattern.compile("^CRASH: signal ([0-9]{1,2})\\b").matcher(line);
        return m.find() ? "native / signal " + m.group(1) : "native crash";
    }

    // Parse a bounded prefix, never copy entire lines or absolute addresses.
    static String detail(String prefix, boolean nativeCrash) {
        StringBuilder out = new StringBuilder();
        if (nativeCrash) {
            if (!prefix.startsWith("CRASH: signal ")) return "";
            Matcher guest = Pattern.compile("(?m)^  in guest code at ((?:main|sdk|rtld|subsdk[0-9]+)\\+[0-9a-f]{1,10}),").matcher(prefix);
            if (guest.find()) return "\nPC: " + guest.group(1);
            Matcher host = Pattern.compile("(?m)^  host (pc|lr) 0x[0-9a-f]+ \\([^\\r\\n(]*?/" +
                    "(lib(?:p5r|c|vulkan|GLES_mali|vulkan_freedreno|vulkan_adreno)\\.so|vulkan\\.(?:adreno|mali)\\.so)" +
                    "\\+(0x[0-9a-f]{1,10}) ").matcher(prefix);
            while (host.find() && out.length() < 80)
                out.append("\n").append(host.group(1)).append(": ").append(host.group(2)).append("+").append(host.group(3));
        } else {
            Matcher type = Pattern.compile("(?m)^(?:java\\.(?:lang|io|util)|android\\.[a-z]+|io\\.github\\.p5rrecomp)" +
                    "\\.([A-Za-z0-9$]{1,60}(?:Error|Exception))$").matcher(prefix);
            if (type.find()) out.append("\nJava: ").append(type.group(1));
            Matcher frame = Pattern.compile("(?m)^  at io\\.github\\.p5rrecomp\\.[A-Za-z0-9_.$]+\\(" +
                    "([A-Za-z0-9_]{1,60}\\.java:[0-9]{1,6})\\)$").matcher(prefix);
            for (int i=0; i<3 && frame.find(); i++) out.append("\n  ").append(frame.group(1));
        }
        return out.toString();
    }

    static String gpu(String line) {
        if (line == null) return "unknown";
        Matcher m = Pattern.compile("^GPU: .* vendor=(0x[0-9a-fA-F]{1,8}) device=(0x[0-9a-fA-F]{1,8}) " +
                "driver=(0x[0-9a-fA-F]{1,8}) Vulkan=([0-9]{1,3}\\.[0-9]{1,4}\\.[0-9]{1,4})$").matcher(line);
        if (!m.matches()) return "unknown";
        return m.group(1) + "/" + m.group(2) + "  Driver " + m.group(3) + "\nVulkan " + m.group(4);
    }

    static String format(String model, int api, String build, String gpu, String summary) {
        if (model == null || !model.matches("[\\p{L}0-9 ._()+-]{1,48}")) model = "unknown";
        if (build == null || !build.matches("[0-9a-fA-F]{32}")) build = "unknown";
        return "P5R-Shift / " + build + "\nAndroid API " + api + " / " + model +
                "\nGPU " + gpu + "\nExit: " + summary;
    }
}
