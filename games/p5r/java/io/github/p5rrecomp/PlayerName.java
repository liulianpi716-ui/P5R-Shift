package io.github.p5rrecomp;

import java.util.Arrays;
import org.json.JSONArray;

// Glyph positions from Atlus-Script-Tools, Source/AtlusScriptLibrary/Charsets/P5R_CHS.tsv.
// P5R stores full-width glyphs as two bytes, not UTF-16.
final class PlayerName {
    private final JSONArray glyphs;
    PlayerName(JSONArray glyphs) { this.glyphs=glyphs; }

    String decode(byte[] data) {
        StringBuilder text=new StringBuilder();
        for (int i=0;i<data.length && data[i]!=0;) {
            int hi=data[i++]&255;
            if (hi<128) { text.append((char)hi); continue; }
            if (i==data.length || data[i]>=0) return null;
            String glyph=glyphs.optString(32+(hi-128)*128+(data[i++]&127),"");
            if (glyph.isEmpty()) return null;
            text.append(glyph);
        }
        return text.toString();
    }

    byte[] encode(String text,int bytes) {
        if (text.isEmpty() || text.length()>bytes/2) return null;
        byte[] data=new byte[bytes];
        for (int j=0;j<text.length();j++) {
            char ch=text.charAt(j);
            if (ch>=0xff01 && ch<=0xff5e) ch-=0xfee0;
            if (ch==0x3000) ch=' ';
            int i=32;
            while (i<glyphs.length() && !glyphs.optString(i).equals(String.valueOf(ch))) i++;
            if (i>=glyphs.length()) return null;
            data[j*2]=(byte)(128+(i-32)/128);
            data[j*2+1]=(byte)(128+(i-32)%128);
        }
        return data;
    }

    static byte[] join(byte[] first,byte[] second,boolean space) {
        byte[] full=new byte[33];
        int i=0;
        for (byte b:first) { if (b==0) break; full[i++]=b; }
        if (space) full[i++]=32;
        for (byte b:second) { if (b==0) break; full[i++]=b; }
        return full;
    }
}
