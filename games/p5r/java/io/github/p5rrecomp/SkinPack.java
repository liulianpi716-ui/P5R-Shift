package io.github.p5rrecomp;

import java.io.*;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/** File order matches P5R's 16 pad slots, then the two left-stick layers. */
final class SkinPack {
    static final String[] NAMES = {"A","B","X","Y","R","ZR","L","ZL","MINUS","PLUS",
            "DPAD_UP","DPAD_DOWN","DPAD_LEFT","DPAD_RIGHT","L3","R3","STICK_BASE","STICK_KNOB"};
    final byte[][] normal = new byte[NAMES.length][], down = new byte[NAMES.length][];
    byte[] manifest, preview;

    int count() {
        int n = 0;
        for (byte[] icon : normal) if (icon != null) ++n;
        return n;
    }

    // BitmapFactory can return a partially decoded image for truncated input.
    private static boolean validPng(byte[] data) {
        java.nio.ByteBuffer in = java.nio.ByteBuffer.wrap(data);
        if (data.length<33 || in.getLong()!=0x89504e470d0a1a0aL) return false;
        java.util.zip.CRC32 crc = new java.util.zip.CRC32();
        while (in.remaining()>=12) {
            int length=in.getInt();
            if (length<0 || length>in.remaining()-8) return false;
            crc.reset();
            crc.update(data,in.position(),length+4);
            int type=in.getInt();
            in.position(in.position()+length);
            if ((int)crc.getValue()!=in.getInt()) return false;
            if (type==0x49454e44) return length==0;
        }
        return false;
    }

    // Never extract archive paths. Count ignored entries against the same expansion budget.
    static SkinPack read(InputStream source) throws IOException {
        SkinPack pack = new SkinPack();
        int entries = 0, remaining = 24 << 20;
        byte[] buffer = new byte[16384];
        try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(source))) {
            for (ZipEntry e; (e = zip.getNextEntry()) != null;) {
                if (++entries > 256) throw new IOException("ZIP > 256");
                String path = e.getName().replace('\\','/').toUpperCase(Locale.ROOT);
                if (path.startsWith("/") || ("/"+path+"/").contains("/../")) throw new IOException("ZIP path");
                int slash = path.lastIndexOf('/');
                String file = path.substring(slash+1);
                String folder = path.substring(0,slash+1);
                boolean pressed = folder.endsWith("PRESSED/");
                boolean meta = file.equals("SKIN.JSON");
                boolean preview = file.equals("PREVIEW.PNG");
                int slot = -1;
                if (folder.isEmpty() || folder.matches("(.*/)?(BUTTONS|FULL|STICK|PRESSED)/"))
                    for (int i=0; i<NAMES.length; ++i) if (file.equals(NAMES[i]+".PNG")) slot=i;
                ByteArrayOutputStream out = meta || preview || slot>=0 ? new ByteArrayOutputStream() : null;
                for (int n; (n=zip.read(buffer))!=-1;) {
                    remaining -= n;
                    if (remaining < 0) throw new IOException("ZIP > 24 MiB");
                    if (out != null) {
                        if (out.size()+n > (meta ? 65536 : 4<<20)) throw new IOException(file);
                        out.write(buffer,0,n);
                    }
                }
                if (out == null) continue;
                byte[] data = out.toByteArray();
                if (meta) {
                    if (pack.manifest != null) throw new IOException(file);
                    pack.manifest = data;
                    continue;
                }
                if (!validPng(data)) throw new IOException(file);
                if (preview) {
                    if (pack.preview != null) throw new IOException(file);
                    pack.preview = data;
                } else {
                    byte[][] icons = pressed ? pack.down : pack.normal;
                    if (icons[slot]!=null) throw new IOException(file);
                    icons[slot]=data;
                }
            }
        }
        if (pack.count()==0) throw new IOException("buttons/A.png · full/A.png");
        for (int i=0;i<NAMES.length;++i)
            if (pack.down[i]!=null && pack.normal[i]==null) throw new IOException("buttons/"+NAMES[i]+".png");
        return pack;
    }
}
