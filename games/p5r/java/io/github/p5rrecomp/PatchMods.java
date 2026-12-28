package io.github.p5rrecomp;

import java.io.*;
import java.nio.ByteBuffer;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.*;

import static java.nio.charset.StandardCharsets.UTF_8;

// Only the index is rebuilt. Payloads (including compressed entries) stay in their original CPKs.
final class PatchMods {
    static final class Mod {
        final long id;
        final String name;
        boolean on;
        int wins, lost, count, source;
        String example;
        Mod(long id, String name, boolean on) { this.id=id; this.name=name; this.on=on; }
    }
    final List<Mod> list = new ArrayList<>(); // highest priority first
    final File dir, index, legacy;
    File file(long id) { return id == 0 ? legacy : new File(dir, id + ".cpk"); }
    static void check(boolean ok) throws IOException {
        if (!ok) throw new IOException("Invalid or unsupported PATCH1.CPK / index");
    }

    PatchMods(File data) throws IOException {
        dir = new File(data, "mods/_P5RP");
        index = new File(dir, "active.idx");
        legacy = new File(data, "mods/translation/romfs/CPK/PATCH1.CPK");
        boolean known = false;
        if (index.isFile()) try (DataInputStream in = new DataInputStream(new BufferedInputStream(new FileInputStream(index)))) {
            check(in.readInt()==0x50354d31);
            in.readInt(); // native section offset
            int n = in.readInt();
            check(n>=0 && n<=4096);
            for (int i=0;i<n;i++) {
                long id = in.readLong();
                Mod m = new Mod(id, in.readUTF(), in.readBoolean());
                m.count=in.readInt(); m.wins=in.readInt(); m.lost=in.readInt(); m.example=in.readUTF();
                list.add(m);
                if (id==0) known=true;
            }
        }
        if (!known && legacy.isFile()) list.add(new Mod(0,"translation",true));
    }

    void add(String name, InputStream in) throws IOException {
        check(in!=null && (dir.isDirectory() || dir.mkdirs()));
        long id = UUID.randomUUID().getLeastSignificantBits() & Long.MAX_VALUE;
        File dest=file(id);
        check(id!=0 && dest.createNewFile());
        boolean ok=false;
        try {
            try (OutputStream out=new FileOutputStream(dest)) {
                byte[] buf=new byte[65536];
                for(int n;(n=in.read(buf))!=-1;) out.write(buf,0,n);
            }
            Mod m=new Mod(id,name,true);
            read(m);
            list.add(0,m);
            ok=true;
        } finally { if (!ok) dest.delete(); }
    }

    // Big-endian @UTF tables inside little-endian CRI chunks. Never extract user-supplied paths.
    private static final class Table {
        final ByteBuffer b;
        final int rows, width, strings, end, n;
        final Map<String,Integer> cols=new HashMap<>();
        Table(RandomAccessFile f,long offset,String tag) throws IOException {
            check(offset>=0 && offset<=f.length()-16);
            f.seek(offset);
            check(f.readInt()==ByteBuffer.wrap(tag.getBytes(UTF_8)).getInt());
            f.readInt();
            long len=Long.reverseBytes(f.readLong());
            check(len>=32 && len<=16*1024*1024 && len<=f.length()-f.getFilePointer());
            byte[] bytes=new byte[(int)len];
            f.readFully(bytes);
            b=ByteBuffer.wrap(bytes);
            check(b.getInt()==0x40555446);
            rows=8+(b.getShort(10)&65535); strings=8+b.getInt(12); end=8+b.getInt(16);
            width=b.getShort(26)&65535; n=b.getInt(28);
            check(n>0 && n<=100000 && rows>=32 && rows+(long)width*n<=strings && strings<=end && end<=len);
            int p=32, r=0;
            for(int i=0;i<(b.getShort(24)&65535);i++) {
                check(p+5<=rows);
                int flags=bytes[p]&255, t=flags&15, mode=flags&240;
                String key=str(b.getInt(p+1));
                p+=5;
                check(t<=11);
                int size=t<8?1<<(t/2):t==8||t==10?4:8;
                if(mode==16) continue;
                check(mode==48||mode==80);
                cols.put(key, flags<<16 | (mode==48?p:r));
                if(mode==48) p+=size; else r+=size;
                check(p<=rows && r<=width);
            }
        }
        String str(int off) throws IOException {
            check(off>=0 && off<end-strings);
            int p=strings+off, e=p;
            while(e<end && e-p<=4096 && b.get(e)!=0) e++;
            check(e<end && e-p<=4096);
            return new String(b.array(),p,e-p,UTF_8);
        }
        long get(String key,int row,long fallback) throws IOException {
            Integer col=cols.get(key);
            if(col==null) return fallback;
            int p=(col&65535)+((col>>20)==5?rows+row*width:0);
            switch((col>>16)&15) {
                case 0: case 1: return b.get(p)&255;
                case 2: case 3: return b.getShort(p)&65535;
                case 4: case 5: case 10: return b.getInt(p)&0xffffffffL;
                case 6: case 7: return b.getLong(p);
                default: throw new IOException("Invalid CPK field");
            }
        }
        String text(String key,int row) throws IOException {
            return cols.containsKey(key)?str((int)get(key,row,-1)):"";
        }
    }

    static final class Entry {
        Mod mod;
        String dir, name;
        long off, size, extract, start;
    }
    private List<Entry> read(Mod m) throws IOException {
        List<Entry> entries=new ArrayList<>();
        try (RandomAccessFile f=new RandomAccessFile(file(m.id),"r")) {
            Table h=new Table(f,0,"CPK ");
            long toc=h.get("TocOffset",0,-1), content=h.get("ContentOffset",0,toc);
            check(toc>0 && content>=0);
            Table t=new Table(f,toc,"TOC ");
            long base=content==0?toc:Math.min(toc,content);
            int chars=0;
            for(int i=0;i<t.n;i++) {
                Entry e=new Entry();
                e.mod=m;
                e.dir=t.text("DirName",i).replace('\\','/');
                e.name=t.text("FileName",i);
                chars+=e.dir.length()+e.name.length();
                check(!e.name.isEmpty() && chars<=8*1024*1024 && !e.name.contains("\uFFFD") && !e.dir.contains("\uFFFD"));
                long rel=t.get("FileOffset",i,-1);
                e.size=t.get("FileSize",i,-1);
                e.extract=t.get("ExtractSize",i,e.size);
                if(e.extract==0) e.extract=e.size;
                check(rel>=0 && rel<=f.length()-base && e.size>=0 && e.size<=0xffffffffL &&
                        e.size<=f.length()-base-rel && e.extract>=0 && e.extract<=0xffffffffL);
                e.off=base+rel;
                entries.add(e);
            }
        }
        m.count=entries.size();
        return entries;
    }

    private static long align(long n) { return (n+511)&~511L; }

    // Type letters: q/u/h = 64/32/16-bit unsigned, s = string, - = absent string.
    private static final class Writer {
        final ByteArrayOutputStream pool=new ByteArrayOutputStream(), rows=new ByteArrayOutputStream();
        final DataOutputStream data=new DataOutputStream(rows);
        final String tag, types;
        final String[] names;
        final Map<String,Integer> offsets=new HashMap<>();
        int count;
        int string(String s) throws IOException {
            Integer i=offsets.get(s);
            if(i!=null) return i;
            int pos=pool.size();
            offsets.put(s,pos); pool.write(s.getBytes(UTF_8)); pool.write(0);
            return pos;
        }
        Writer(String tag,String table,String types,String fields) throws IOException {
            this.tag=tag; this.types=types; names=fields.split(" ");
            string("<NULL>"); string(table);
            for(String s:names) string(s);
        }
        void row(Object... values) throws IOException {
            count++;
            int i=0;
            for(int j=0;j<types.length();j++) {
                switch(types.charAt(j)) {
                    case 'q': data.writeLong(((Number)values[i++]).longValue()); break;
                    case 'u': data.writeInt(((Number)values[i++]).intValue()); break;
                    case 'h': data.writeShort(((Number)values[i++]).intValue()); break;
                    case 's': data.writeInt(string((String)values[i++])); break;
                }
            }
        }
        byte[] block() throws IOException {
            int start=32+5*names.length, len=(start+rows.size()+pool.size()+7)&~7;
            ByteBuffer buf=ByteBuffer.allocate(16+len);
            buf.put(tag.getBytes(UTF_8)).putInt(0xff000000).putLong(Long.reverseBytes(len));
            buf.putInt(0x40555446).putInt(len-8).putInt(start-8).putInt(start-8+rows.size())
                    .putInt(len-8).putInt(7).putShort((short)names.length).putShort((short)(rows.size()/count)).putInt(count);
            for(int i=0;i<names.length;i++) {
                int flag=new int[]{0x56,0x54,0x52,0x5a,0x1a}["quhs-".indexOf(types.charAt(i))];
                buf.put((byte)flag).putInt(string(names[i]));
            }
            buf.put(rows.toByteArray()).put(pool.toByteArray());
            return buf.array();
        }
    }

    private static byte[] prefix(Collection<Entry> entries) throws IOException {
        Writer t=new Writer("TOC ","CpkTocInfo","ssuuqu-","DirName FileName FileSize ExtractSize FileOffset ID UserString");
        long size=0, packed=0, unpacked=0;
        int id=0;
        for(Entry e:entries) {
            t.row(e.dir,e.name,e.size,e.extract,size,id++);
            e.start=size; size+=align(e.size); packed+=e.size; unpacked+=e.extract;
        }
        byte[] toc=t.block();
        int pad=(int)align(toc.length);
        ByteBuffer tb=ByteBuffer.wrap(toc);
        // Chunk header (16), UTF base (8), then the table-relative row offset.
        int row=24+tb.getInt(24);
        for(Entry e:entries) {
            tb.putLong(row+16,pad+e.start);
            row+=tb.getShort(42)&65535;
            e.start+=2048+pad;
        }
        Writer h=new Writer("CPK ","CpkHeader","qqqqqqqquuuhhhhhusuu",
                "UpdateDateTime FileSize ContentOffset ContentSize TocOffset TocSize EnabledPackedSize EnabledDataSize "+
                "Files Groups Attrs Version Revision Align Sorted EnableFileName CpkMode Tvers Codec DpkItoc");
        h.row(1,2048+pad+size,2048+pad,size,2048,toc.length,packed,unpacked,id,0,0,7,14,512,1,1,1,"P5RP",0,0);
        ByteBuffer result=ByteBuffer.allocate(2048+pad);
        result.put(h.block()); result.position(2042); result.put("(c)CRI".getBytes(UTF_8)); result.put(toc);
        return result.array();
    }

    void save() throws IOException {
        check(list.size()<=4096 && (dir.isDirectory() || dir.mkdirs()));
        TreeMap<String,Entry> all=new TreeMap<>();
        List<Mod> active=new ArrayList<>();
        int chars=0;
        for(Mod m:list) {
            m.wins=m.lost=0; m.example="";
            if(!m.on) continue;
            m.source=active.size();
            active.add(m);
            for(Entry e:read(m)) {
                String key=(e.dir.isEmpty()?e.name:e.dir+"/"+e.name).toUpperCase(Locale.ROOT);
                Entry winner=all.putIfAbsent(key,e);
                if(winner!=null) {
                    check(winner.mod!=m);
                    winner.mod.wins++; m.lost++;
                    if(m.example.isEmpty()) m.example=key;
                } else {
                    chars+=key.length();
                    check(all.size()<=100000 && chars<=8*1024*1024);
                }
            }
        }
        byte[] head=active.size()>1?prefix(all.values()):new byte[0];
        File tmp=File.createTempFile("active-", ".tmp",dir);
        try {
            try(DataOutputStream out=new DataOutputStream(new BufferedOutputStream(new FileOutputStream(tmp)))) {
                out.writeInt(0x50354d31); out.writeInt(0); out.writeInt(list.size());
                for(Mod m:list) {
                    out.writeLong(m.id); out.writeUTF(m.name); out.writeBoolean(m.on);
                    out.writeInt(m.count); out.writeInt(m.wins); out.writeInt(m.lost); out.writeUTF(m.example);
                }
                int nativeAt=out.size();
                out.writeInt(active.size()); out.writeInt(head.length); out.write(head);
                for(Mod m:active) { out.writeLong(m.id); out.writeLong(file(m.id).length()); }
                if(active.size()>1) {
                    out.writeInt(all.size());
                    for(Entry e:all.values()) {
                        out.writeLong(e.start); out.writeLong(e.off); out.writeLong(e.size);
                        out.writeInt(e.mod.source);
                    }
                }
                out.flush();
                try(RandomAccessFile raf=new RandomAccessFile(tmp,"rw")) { raf.seek(4); raf.writeInt(nativeAt); }
            }
            Files.move(tmp.toPath(),index.toPath(),StandardCopyOption.ATOMIC_MOVE,StandardCopyOption.REPLACE_EXISTING);
        } finally { tmp.delete(); }
    }
}
