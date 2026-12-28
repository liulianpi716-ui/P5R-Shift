package io.github.p5rrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.util.LruCache;

final class DeckArt implements AutoCloseable {
    private final DeckShader shader;
    private final ButtonSkin skin;
    private final LruCache<String, Bitmap> cache = new LruCache<String, Bitmap>(16 * 1024 * 1024) {
        @Override protected int sizeOf(String key, Bitmap value) { return value.getAllocationByteCount(); }
    };

    DeckArt(Context context) {
        shader = new DeckShader(context);
        skin = ButtonSkin.active(context);
    }

    void draw(Canvas canvas, TouchDeck.Key key, float cx, float cy, float r,
              int globalOpacity, boolean selected) {
        if (r <= 0) return;
        int radius = Math.max(1, Math.round(r));
        int rim = key.source<4 && key.code==14 ? Math.min(20,Math.max(1,Math.round(canvas.getHeight()*.005f*Math.min(192,radius)/radius))) : 0;
        int opacity = Math.max(10, Math.min(100, globalOpacity));
        String id = key.source + ":" + key.code + ":" + Math.min(radius, 192) + ":" + opacity + ":" + key.alpha + ":" + rim;
        boolean custom = false;
        if (skin != null && key.source < 4) {
            float alpha = opacity * key.alpha / 10000f;
            if (key.code == 14) {
                custom = skin.draw(canvas,16,cx,cy,r,alpha,false);
            } else {
                int slot = key.code > 14 ? key.code-1 : key.code;
                custom = skin.draw(canvas,slot,cx,cy,r,alpha,false);
            }
        }
        Bitmap bitmap = custom ? null : cache.get(id);
        if (!custom && (bitmap == null || bitmap.isRecycled())) {
            bitmap = shader.render(key, radius, opacity, rim);
            if (bitmap != null) cache.put(id, bitmap);
        }
        if (bitmap != null && !bitmap.isRecycled()) {
            float extent = r + rim*r/Math.min(192,radius);
            float width = key.source == 4 && key.label().equals("Space") ? r * 5f : extent * 2f;
            Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
            canvas.drawBitmap(bitmap, null,
                    new RectF(cx - width * .5f, cy - extent, cx + width * .5f, cy + extent), paint);
        }
        if (skin != null && key.source < 4 && key.code == 14)
            skin.draw(canvas,17,cx,cy,r*.46f,opacity * key.alpha / 10000f,false);
        if (selected) {
            Paint outline = new Paint(Paint.ANTI_ALIAS_FLAG);
            outline.setStyle(Paint.Style.STROKE);
            outline.setColor(Color.rgb(239, 39, 52));
            outline.setStrokeWidth(Math.max(2, r * .07f));
            if (key.source == 4) {
                float width = key.label().equals("Space") ? r * 5f : r * 2f;
                canvas.drawRoundRect(new RectF(cx-width*.5f,cy-r,cx+width*.5f,cy+r),r*.25f,r*.25f,outline);
            } else canvas.drawCircle(cx, cy, r, outline);
        }
    }

    @Override public void close() {
        cache.evictAll();
        shader.close();
    }
}
