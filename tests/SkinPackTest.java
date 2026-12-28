package io.github.p5rrecomp;

import java.io.*;
import java.util.zip.*;
import javax.imageio.ImageIO;

public class SkinPackTest {
    private static byte[] png;
    private static byte[] zip(String... names) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        try (ZipOutputStream z = new ZipOutputStream(bytes)) {
            for (String name : names) {
                z.putNextEntry(new ZipEntry(name));
                z.write(png);
            }
        }
        return bytes.toByteArray();
    }

    private static SkinPack read(byte[] data) throws IOException {
        return SkinPack.read(new ByteArrayInputStream(data));
    }

    private static void reject(String... names) throws IOException {
        try { read(zip(names)); }
        catch (IOException expected) { return; }
        throw new AssertionError("accepted " + names[0]);
    }

    public static void main(String[] args) throws Exception {
        try (InputStream in = new FileInputStream(args[0])) {
            SkinPack pack = SkinPack.read(in);
            if (pack.count() != Integer.parseInt(args[1])) throw new AssertionError("count");
            png = pack.normal[0];
            for (byte[] icon : pack.normal)
                if (icon != null && ImageIO.read(new ByteArrayInputStream(icon)) == null)
                    throw new AssertionError("bad PNG");
        }
        SkinPack partial = read(zip("sub/BUTTONS/a.PnG","sub/pressed/A.png","sub/stick/STICK_KNOB.png"));
        if (partial.count()!=2 || partial.down[0]==null || partial.normal[17]==null ||
            partial.normal[1]!=null || read(zip("a.png")).normal[0]==null) throw new AssertionError();
        reject("a.png","full/A.png");
        reject("pressed/A.png");
        reject("preview/A.png");
        reject("../A.png");
        reject("layout_coordinates.csv");
        png = java.util.Arrays.copyOf(png,png.length-12);
        reject("buttons/A.png");
        png = new byte[128];
        reject("buttons/B.png");
        png = new byte[5*1024*1024];
        reject("A.png");
        System.out.println("SkinPackTest passed");
    }
}
