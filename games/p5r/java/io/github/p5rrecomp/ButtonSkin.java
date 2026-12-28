package io.github.p5rrecomp;

import android.content.Context;
import android.graphics.*;
import java.io.*;
import org.json.*;

final class ButtonSkin {
    final Bitmap[] normal = new Bitmap[18], down = new Bitmap[18];
    final String name, author;
    final Bitmap preview;
    int mask;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
    private final RectF rect = new RectF();
    private final boolean standard;

    // Same 4-bit button masks as the layout editor, independent of the Vulkan present pass.
    private ButtonSkin(Context context, String style) throws IOException {
        standard = true;
        name = style;
        author = "";
        preview = null;
        byte[] atlas = new byte[8192];
        try (DataInputStream in = new DataInputStream(context.getAssets().open("controls/"+style+".bin"))) {
            in.readFully(atlas);
        }
        int[] xbox = {0x6bf580,0xff6b6b,0x6ebdff,0xffd652};
        int[] pixels = new int[32*32];
        for (int slot=0; slot<16; slot++) {
            int ink = slot<4 && "xbox".equals(style) ? xbox[slot] : 0xf6faff;
            for (int i=0; i<pixels.length; i++) {
                int a = (atlas[slot*512+i/2] >> ((i&1)*4)) & 15;
                pixels[i] = (a*17 << 24) | ink;
            }
            normal[slot] = Bitmap.createBitmap(pixels,32,32,Bitmap.Config.ARGB_8888);
        }
        mask = (1 << normal.length) - 1;
    }

    static ButtonSkin standard(Context context, String style) {
        try { return new ButtonSkin(context,style); }
        catch (IOException e) {
            android.util.Log.w("P5R","Using native controls: "+style,e);
            return null;
        }
    }

    ButtonSkin(SkinPack pack, String fallback) throws IOException {
        standard = false;
        try {
            JSONObject meta = pack.manifest == null ? new JSONObject() :
                    new JSONObject(new String(pack.manifest, "UTF-8"));
            String target = meta.optString("target","gamepad");
            if ((meta.has("version") && !Integer.valueOf(1).equals(meta.opt("version"))) ||
                    !(target.equals("gamepad") || target.equals("all")))
                throw new IOException("skin.json · version 1 / gamepad");
            String title = meta.optString("name","").trim();
            name = title.isEmpty() ? fallback : title;
            author = meta.optString("author","").trim();
            if (name.length()>100 || author.length()>100) throw new IOException("skin.json");
        } catch (JSONException e) { throw new IOException("skin.json",e); }
        for (int i=0;i<normal.length;++i) {
            String file = SkinPack.NAMES[i]+".png";
            normal[i]=decode(pack.normal[i],file,256);
            down[i]=decode(pack.down[i],"pressed/"+file,256);
            if (normal[i]!=null) mask |= 1<<i;
        }
        preview=decode(pack.preview,"preview.png",768);
    }

    private static Bitmap decode(byte[] data,String file,int size) throws IOException {
        if (data==null) return null;
        BitmapFactory.Options o=new BitmapFactory.Options();
        o.inJustDecodeBounds=true;
        BitmapFactory.decodeByteArray(data,0,data.length,o);
        int max=Math.max(o.outWidth,o.outHeight);
        if (o.outWidth<=0 || o.outHeight<=0 || max>2048) throw new IOException(file);
        o.inJustDecodeBounds=false;
        o.inSampleSize=1;
        while (max/o.inSampleSize>size) o.inSampleSize*=2;
        Bitmap bitmap=BitmapFactory.decodeByteArray(data,0,data.length,o);
        if (bitmap==null) throw new IOException(file);
        return bitmap;
    }

    static ButtonSkin active(Context context) {
        String id=SkinManager.selected(context);
        if (id.isEmpty()) return null;
        try { return SkinManager.load(context,id); }
        catch (IOException | RuntimeException e) {
            android.util.Log.w("P5R","Cannot load button skin",e);
            return null;
        }
    }

    boolean draw(Canvas canvas,int slot,float x,float y,float r,float opacity,boolean held) {
        if (standard && slot>=16) {
            if (slot==17 && !held) return true;
            float alpha = opacity * (slot==17 ? .45f : held ? .14f : .08f) / .85f;
            paint.setColor(Color.WHITE);
            paint.setAlpha(Math.round(255*alpha));
            canvas.drawCircle(x,y,r,paint);
            float rim = canvas.getHeight()*.005f;
            paint.setAlpha(Math.min(255,Math.round(765*alpha)));
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(rim);
            canvas.drawCircle(x,y,r+rim*.5f,paint);
            paint.setStyle(Paint.Style.FILL);
            return true;
        }
        Bitmap b=normal[slot];
        if (b==null) return false;
        if (standard) {
            paint.setColor(held ? 0xe6626876 : 0x9c0b0e17);
            paint.setAlpha(Math.round(paint.getAlpha()*opacity));
            canvas.drawCircle(x,y,r,paint);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(.08f*r);
            paint.setColor(0xfff6faff);
            paint.setAlpha(Math.round((held ? 255 : 158)*opacity));
            canvas.drawCircle(x,y,.96f*r,paint);
            paint.setStyle(Paint.Style.FILL);
            r *= .82f;
        } else if (held && down[slot]!=null) b=down[slot];
        else if (held && slot<16) r*=.92f;
        float scale=r/Math.max(b.getWidth(),b.getHeight());
        float w=scale*b.getWidth(), h=scale*b.getHeight();
        rect.set(x-w,y-h,x+w,y+h);
        paint.setAlpha(Math.min(255,Math.round(opacity*255)));
        canvas.drawBitmap(b,null,rect,paint);
        return true;
    }
}
