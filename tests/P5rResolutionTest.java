package io.github.p5rrecomp;

import java.io.File;
import java.lang.reflect.Field;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.HashMap;
import java.util.Map;
import javax.xml.parsers.DocumentBuilderFactory;
import javax.xml.xpath.XPath;
import javax.xml.xpath.XPathFactory;
import org.w3c.dom.Document;

// Run on the host with the compiled launcher and android.jar on the classpath.
public class P5rResolutionTest {
    public static void main(String[] args) throws Exception {
        Path root = Files.createTempDirectory("p5r-resolution-");
        Field dataDir = Launcher.class.getDeclaredField("selectedDataDir");
        dataDir.setAccessible(true);
        dataDir.set(null, root.toFile());
        Path dir = Files.createDirectories(root.resolve("extract/romfs/app_config"));
        File xml = dir.resolve("boot_config.xml").toFile();
        byte[] original = ("<Application><params><param name=\"enable-mouse\">true</param></params>"
                + "<Platforms><Platform name=\"NX\" mode=\"console\"><params>"
                + "<param name=\"resolution-width-3d\">2560</param>"
                + "<param name=\"resolution-height-3d\">1440</param>"
                + "</params></Platform></Platforms></Application>").getBytes(StandardCharsets.UTF_8);
        Files.write(xml.toPath(), original);
        XPath xpath = XPathFactory.newInstance().newXPath();
        String path = "/Application/Platforms/Platform[@name='NX' and @mode='console']/params/param";
        Map<String, String> config = new HashMap<>();
        String[][] sizes = {{"720p", "1280", "720"}, {"2160p", "3840", "2160"}, {"360p", "640", "360"},
                {"1440p", "2560", "1440"}, {"480p", "854", "480"}, {"1080p", "1920", "1080"}, {"540p", "960", "540"}};
        for (String hud : new String[]{"1080p", "720p", "1440p", "480p", "360p"}) {
            config.put("NX_HUD_RES", hud);
            for (String[] size : sizes) {
                config.put("RESOLUTION", size[0]);
                config.put("NX_HANDHELD", "1");
                config.put("NX_LOW_3D", "2");
                config.put("NX_HUD_1080", "1");
                Launcher.applyResolutionConfig(config);
                for (String key : new String[]{"NX_HANDHELD", "NX_LOW_3D", "NX_HUD_1080"})
                    if (!"0".equals(config.get(key))) throw new AssertionError(config);
                for (String key : new String[]{"resolution", "NX_RES", "NX_RENDER_RES"})
                    if (!"1080p".equals(config.get(key))) throw new AssertionError(config);
                if (!Launcher.syncNative3DBootConfig(config) || !size[0].equals(config.get("RESOLUTION"))
                        || !(size[1] + "x" + size[2]).equals(config.get("NX_3D_RES")))
                    throw new AssertionError(config);
                Document doc = DocumentBuilderFactory.newInstance().newDocumentBuilder().parse(xml);
                if (!size[1].equals(xpath.evaluate(path + "[@name='resolution-width-3d']", doc))
                        || !size[2].equals(xpath.evaluate(path + "[@name='resolution-height-3d']", doc))
                        || !"true".equals(xpath.evaluate("/Application/params/param[@name='enable-mouse']", doc))
                        || !Arrays.equals(original, Files.readAllBytes(dir.resolve("boot_config.nx_3d_original.xml"))))
                    throw new AssertionError("boot_config mismatch: " + size[0]);
            }
        }
        byte[] saved = Files.readAllBytes(xml.toPath());
        if (!Launcher.syncNative3DBootConfig(config) || !Arrays.equals(saved, Files.readAllBytes(xml.toPath())))
            throw new AssertionError("Repeated save changed boot_config.xml");
        System.out.println("PASS: 35 docked presets, 3D XML, HUD, backup and mouse settings");
    }
}
