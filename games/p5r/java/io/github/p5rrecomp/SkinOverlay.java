package io.github.p5rrecomp;

import android.graphics.Canvas;
import android.view.Gravity;
import android.view.View;
import android.widget.PopupWindow;

/** Draw over NativeActivity without taking any of its input. */
final class SkinOverlay extends View implements Runnable {
    private static native void enable(int mask);
    private static native int frame(float[] values);
    private final ButtonSkin skin;
    private final PopupWindow window;
    private final float[] values = new float[(128+2)*6];
    private int size;
    int drawnButtons;

    SkinOverlay(View root, ButtonSkin skin) {
        super(root.getContext());
        this.skin=skin;
        window=new PopupWindow(this,root.getWidth(),root.getHeight(),false);
        window.setTouchable(false);
        window.setClippingEnabled(false);
        window.showAtLocation(root,Gravity.TOP | Gravity.LEFT,0,0);
        enable(skin.mask);
        postOnAnimation(this);
    }

    @Override public void run() {
        int n=frame(values);
        if (n>=0) {
            size=n;
            invalidate();
        }
        postOnAnimation(this);
    }

    @Override protected void onDraw(Canvas canvas) {
        drawnButtons = 0;
        for (int i=0;i<size;i+=6) {
            int slot = (int)values[i+4];
            if (values[i+3]>0 && skin.draw(canvas,slot,values[i]*getWidth(),values[i+1]*getHeight(),
                    values[i+2]*getHeight(),values[i+3],values[i+5]!=0) && slot<16) drawnButtons++;
        }
    }

    void close() {
        removeCallbacks(this);
        enable(0);
        window.dismiss();
    }
}
