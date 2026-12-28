package io.github.p5rrecomp;

import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.animation.OvershootInterpolator;
import android.widget.PopupWindow;

/** Split-touch windows keep action taps independent of the moving thumb. */
final class TouchActions {
    private static native void setAction(int action, boolean down);
    static native int currentPage();
    static final String[] NAMES = {"第三只眼","疾跑","互动 / 详情","上","下","左","右","左肩键","右肩键",
            "确认 / 行动","取消","菜单","存档","地图","历史会话","辅助","镜头远近","解说 / 战术","切换显示","跳过 / 快进",
            "技能","攻击","道具","防御","自动","举枪","战斗确定","战斗取消","分析弱点","确认战况","战斗辅助","战斗自动","钩爪",
            "聊天","面具状态","装备比较","特性 / 更改技能","队伍编成","街道信息","删除面具","恢复默认","交谈","地图放大","潜入","镜头拉远","地图缩小","开门",
            "系统输入","切换大小写","退出隐蔽","区域地图缩放","决定姓氏 / 名字"};
    // Visual variants own layout slots, but dispatch the original native input.
    private static final int[] INPUT = {2,2,2,2,2,2,12,12,9,11,9,16,11,9,22,18,10,2,12};
    static int input(int slot) { return slot < 33 ? slot : INPUT[slot-33]; }
    // Atlas cells are zero-based. Slots 0..8 retain their original glyphs unless overridden.
    static final int[] DEFAULT = {-1,-1,-1,-1,-1,-1,-1,-1,-1,25,26,2,3,-1,6,7,8,13,14,-1,
            -1,27,-1,-1,-1,-1,29,30,-1,13,7,-1,-1,
            5,31,18,32,15,22,12,16,20,10,33,9,11,21,34,35,38,39,40};
    private static final String[] SHEETS = {"actions-white","next-back","confirm-white","combat-ink","name-entry"};
    private static final android.graphics.Bitmap[] sheets = new android.graphics.Bitmap[SHEETS.length];
    private static android.graphics.Bitmap atlas(View root, int sheet) {
        if (sheets[sheet] == null) {
            try (java.io.InputStream in = root.getContext().getAssets().open("controls/"+SHEETS[sheet]+".png")) {
                android.graphics.BitmapFactory.Options opt = new android.graphics.BitmapFactory.Options();
                opt.inSampleSize = sheet == 0 ? 1 : sheet == 4 ? 4 : 2;
                sheets[sheet] = android.graphics.BitmapFactory.decodeStream(in,null,opt);
            } catch (java.io.IOException e) {
                android.util.Log.e("P5R","Touch atlas",e);
            }
        }
        return sheets[sheet];
    }
    static TouchDeck.Key[] layout(android.content.Context context, float aspect, float scale, boolean reset) {
        // Default touch preset, with independent slots for the new contextual actions.
        float[] xs = {0.74195635f,0.915f,0.7278724f,0.21847868f,0.21847868f,0.16568626f,0.26862738f,0.85161966f,
                0.9460024f,0.8142548f,0.8030095f,0.81384057f,0.06020711f,0.9115378f,0.067f,0.06409786f,
                0.34992775f,0.058482703f,0.694f,0.7981091f,0.68077517f,0.68116724f,0.59049743f,0.7544727f,
                0.8650806f,0.8152733f,0.88745f,0.86885875f,0.455f,0.455f,0.455f,0.88549083f,
                0.716f,0.06303493f,0.85f,0.81f,0.9f,0.82f,0.87f,0.94f,
                0.91f,0.805f,0.83f,0.79f,0.68f,0.81f,0f,0.924f,
                0.924f,0f,0.84f,0.8f};
        float[] ys = {0.34248638f,0.735f,0.50849575f,0.58225065f,0.80625063f,0.690084f,0.69425064f,0.26625052f,
                0.26423603f,0.66358316f,0.80882585f,0.37393522f,0.3652313f,0.19001509f,0.12f,0.25043982f,
                0.06768503f,0.6145137f,0.35f,0.077152774f,0.39409724f,0.75696754f,0.5566436f,0.5450465f,
                0.07578701f,0.3918322f,0.54702306f,0.6954999f,0.33f,0.51f,0.69f,0.08372208f,
                0.365f,0.5062266f,0.38f,0.426f,0.436f,0.445f,0.455f,0.22f,
                0.24f,0.56f,0.35f,0.55f,0.795f,0.33f,0f,0.44f,
                0.625f,0f,0.38f,0.44f};
        float[] radii = {0.078f,0.0875f,0.076f,0.056f,0.056f,0.056f,0.056f,0.075f,
                0.075f,0.101f,0.101f,0.07f,0.0565f,0.0615f,0.0565f,0.0565f,
                0.0595f,0.0605f,0.0605f,0.052f,0.085f,0.09f,0.075f,0.075f,
                0.065f,0.074f,0.195f,0.192f,0.075f,0.07f,0.07f,0.075f,
                0.071f,0.0675f,0.075f,0.07f,0.075f,0.07f,0.07f,0.0575f,
                0.06f,0.0775f,0.0625f,0.09f,0.0595f,0.0625f,0f,0.0715f,
                0.07f,0f,0.07f,0.078f};
        android.content.SharedPreferences prefs = reset ? null : context.getSharedPreferences("touch-actions",0);
        TouchDeck.Key[] keys = new TouchDeck.Key[NAMES.length];
        for (int i=0; i<keys.length; i++) {
            // Start the independent door slot at the player's current NEXT placement.
            TouchDeck.Key next=i==46 ? keys[9] : i==49 ? keys[10] : null;
            float x=next!=null ? next.x : xs[i], y=next!=null ? next.y : ys[i];
            float r=next!=null ? next.r : radii[i];
            int alpha=next!=null ? next.alpha : 100;
            keys[i] = new TouchDeck.Key(0,0,reset ? x : prefs.getFloat(i+"x",x),
                    reset ? y : prefs.getFloat(i+"y",y), reset ? r : prefs.getFloat(i+"r",r),
                    reset ? alpha : prefs.getInt(i+"a",alpha),i>=3 && i<=6 ? 1 : i==7 || i==8 ? 2 : 0);
        }
        // Both camera zoom glyphs share the same editable position and size.
        keys[44] = keys[16];
        return keys;
    }
    static void save(android.content.Context context, TouchDeck.Key[] keys) {
        android.content.SharedPreferences.Editor prefs = context.getSharedPreferences("touch-actions",0).edit();
        for (int i=0; i<keys.length; i++) {
            TouchDeck.Key k=keys[i];
            prefs.putFloat(i+"x",k.x).putFloat(i+"y",k.y).putFloat(i+"r",k.r).putInt(i+"a",k.alpha);
        }
        prefs.apply();
    }
    private final TouchDeck.Key[] keys;
    private final PopupWindow[] windows = new PopupWindow[NAMES.length];

    private final boolean eyeToggle, runToggle, sound;
    private final View root;
    private final float scale;
    private int lastPage = -1, opacity = 100;
    private final Runnable refresh = new Runnable() {
        @Override public void run() {
            int page = currentPage();
            boolean wasRunning = battleAuto.running;
            battleAuto.sample(page,android.os.SystemClock.uptimeMillis());
            if (page != lastPage || wasRunning != battleAuto.running) {
                lastPage = page;
                display(page);
            }
            root.postDelayed(this, 90);
        }
    };

    TouchActions(View root, float sizeScale, boolean eyeToggle, boolean runToggle, boolean sound) {
        this.root = root;
        scale = sizeScale;
        this.eyeToggle = eyeToggle;
        this.runToggle = runToggle;
        this.sound = sound;
        if (sound) P5Feedback.init(root.getContext());
        keys = layout(root.getContext(), (float)root.getWidth()/root.getHeight(), sizeScale, false);
        refresh.run();
    }

    private static final int UP_DOWN = 1<<3 | 1<<4, LEFT_RIGHT = 1<<5 | 1<<6;
    private static final int FOUR = UP_DOWN | LEFT_RIGHT, SHOULDERS = 1<<7 | 1<<8;
    private static final int OK = 1<<9, BACK = 1<<10, DETAIL = 1<<2, SYSTEM = 1<<12;
    private static final int MENU = 1<<11, LOG = 1<<14, TRIGGERS = 1<<17 | 1<<18, SKIP = 1<<19;

    static long buttons(int page, int[] icons) {
        long visible = bindings(page,icons);
        for (int slot=33;slot<NAMES.length;slot++) {
            int base=input(slot);
            if ((visible & (1L<<base))!=0 && icons[base]==DEFAULT[slot])
                visible = (visible & ~(1L<<base)) | (1L<<slot);
        }
        return visible;
    }

    private static long bindings(int page, int[] icons) {
        if ((page & 0x200000) != 0) {
            int mask = 0;
            if ((page & 0x400) != 0) mask |= 1<<20 | 1<<21 | 1<<22 | 1<<23 | 1<<25;
            else {
                if ((page & 0x800) != 0 || (page & 0x7800) == 0x6000) mask |= UP_DOWN;
                if ((page & 0x2000) != 0) mask |= 1<<26;
                if ((page & 0x4000) != 0) mask |= 1<<27;
                if ((page & 0x7000) == 0x1000) mask |= 1<<26 | 1<<27;
            }
            mask |= (page & 15) << 28;
            if ((page & 0x800) != 0) mask |= (page & 48) << 3;
            if ((page & 0x1000) != 0) mask |= (page & 192) >> 1;
            if ((page & 256) != 0) mask |= DETAIL;
            return Integer.toUnsignedLong(mask);
        }
        boolean wire = (page & 0x400000) != 0;
        int tutorialAction = page & 0x7800000;
        int playback = page & 0x1c0000;
        page &= 0x3ffff;
        int show = OK | BACK | FOUR | SKIP | LOG | MENU | DETAIL;
        if ((page & 0x10000) != 0) {
            int help = page & 255, step = page >> 8 & 255;
            show = OK | BACK | UP_DOWN;
            icons[2] = 17;
            switch (help) {
                case 2: case 3: case 8: case 24: break;
                case 6: case 48: case 25: case 27: case 59:
                    show |= LEFT_RIGHT | SHOULDERS; break;
                case 9:
                    show |= LEFT_RIGHT | SHOULDERS | DETAIL; icons[2] = 18; break;
                case 10:
                    show |= LEFT_RIGHT | DETAIL | SYSTEM; icons[12] = 12; icons[2] = 31; break;
                case 33: case 34:
                    show = OK | BACK | SHOULDERS | TRIGGERS | DETAIL;
                    if (help == 34) show |= LEFT_RIGHT;
                    icons[2] = 32; break;
                case 12:
                    show |= SHOULDERS | DETAIL; icons[2] = 15; break;
                case 15: case 16:
                    show = OK | BACK | SHOULDERS | LEFT_RIGHT; break;
                case 20: show |= LEFT_RIGHT; break;
                case 21: show = BACK | SHOULDERS | 1<<6; break;
                case 22: show = OK | BACK | SHOULDERS | (step == 7 ? 1<<5 : UP_DOWN); break;
                case 23: show |= LEFT_RIGHT | (step == 4 ? SHOULDERS : 0); break;
                case 26: show |= LEFT_RIGHT | SYSTEM; icons[12] = 16; break;
                default: show |= LEFT_RIGHT | SHOULDERS; break;
            }
        } else if ((page & 0x20000) != 0) {
            switch (page & 0xffff) {
                case 9: case 14: case 16: case 17: case 22: show = OK; break;
                case 12: show = LEFT_RIGHT | OK | BACK; break;
                case 15: show = FOUR | OK | BACK; break;
                case 18: show = UP_DOWN | OK; break;
                default: show = (page & 0xffff) < 9 ? OK : FOUR | OK | BACK | SHOULDERS; break;
            }
        } else if (page == 1) {
            show = OK;
        } else if (page == 6) {
            show = SKIP | LOG | OK;
        } else if (page == 13) {
            show = SKIP | OK;
        } else if (page == 11 || page == 12) {
            show = (1<<1) | MENU | (page == 12 ? 1<<13 : 0);
            if (tutorialAction != 0) show |= OK;
            if (tutorialAction == 0x800000) icons[9] = 20;
            if ((playback & 0x40000) != 0) {
                show = OK | SKIP | 1<<24;
                icons[9] = DEFAULT[9];
                wire = false;
            }
        } else if (page == 14) {
            return BACK | 1L<<50;
        } else if (page == 15) {
            show = BACK | OK | UP_DOWN;
        } else if (page == 16) {
            show = BACK | MENU | 1<<13;
            icons[10] = 38;
        } else if (page == 17) {
            return LOG | UP_DOWN | OK | BACK;
        } else if (page == 18) {
            return UP_DOWN | OK;
        } else if (page >= 19 && page <= 24) {
            icons[48] = 35 + (page - 19) % 3;
            return FOUR | SHOULDERS | OK | BACK | 1L<<47 | 1L<<48 | (page>=22 ? 1L<<51 : 0);
        } else if (page == 10) {
            show = 3 | DETAIL | OK | BACK | MENU | LOG | SKIP | 1<<7 | 1<<13;
        } else if (page >= 2 && page <= 4) {
            show = 3 | DETAIL | MENU | SYSTEM | LOG | 1<<13 | 1<<15 | 1<<16;
            if (page != 2) show |= OK;
            icons[2] = 5;
            if (page == 3) icons[9] = 20;
        } else if (page >= 7 && page <= 9) {
            show = OK | BACK | FOUR | SHOULDERS;
            if (page == 7) { show = OK | BACK | UP_DOWN | MENU | 1<<8; icons[11] = 10; }
            if (page == 8) { show |= DETAIL; icons[2] = 22; }
        } else {
            icons[2] = 5;
        }
        if ((playback & 0x40000)==0 && (page==4 || page>=10 && page<=12)) {
            if (tutorialAction == 0x2000000) icons[9] = 33;
            if (tutorialAction == 0x4000000) icons[9] = 21;
        }
        if ((playback & 0x40000) != 0 && page == 16)
            show = OK | SKIP | 1<<24;
        else if ((playback & 0x40000) != 0 && page != 5 && page < 14)
            show = (show & ~DETAIL) | 1<<24 | SKIP | OK;
        if ((playback & 0x100000) != 0) show = SKIP;
        if (wire && (playback & 0x100000) == 0 && (page >= 2 && page <= 4 || page >= 10 && page <= 12 || page == 0))
            return (show & ~(1<<7 | OK | BACK)) | 1L<<32;
        return show;
    }

    static boolean playing(int slot, int page) {
        if ((page & 0x200000)!=0) return slot==31 && (page & 0x8000)!=0;
        return slot==19 && (page & 0x100000)!=0 || slot==24 && (page & 0x80000)!=0;
    }

    // Only the drawing clock is shared. Dialogue playback and RUSH have separate lifetimes.
    static class Motion {
        boolean running;
        private long start = -1;

        void setRunning(boolean value) {
            running = value;
            if (!value) start = -1;
        }

        float angle(long now,int period) {
            if (!running) return 0;
            if (start < 0) start = now;
            return -((now-start)%period)*360f/period;
        }
    }

    static final class AutoMotion extends Motion {
        private boolean stopping;
        void sync(boolean playing) {
            if (!playing) stopping = false;
            setRunning(playing && !stopping);
        }
        void press() {
            if (running) {
                stopping = true;
                setRunning(false);
            }
        }
    }

    static final class BattleMotion extends Motion {
        static final int RUSH_PERIOD = 360;
        private long cancelUntil;
        void cancel(long now) {
            // Cover the native (65 ms) and UI (90 ms) sampling delay, never a whole turn.
            cancelUntil = now + 180;
            setRunning(false);
        }
        void sample(int page,long now) {
            boolean on = playing(31,page);
            if (!on) cancelUntil = 0;
            setRunning(on && now >= cancelUntil);
        }
    }

    private final AutoMotion storyAuto = new AutoMotion();
    private final BattleMotion battleAuto = new BattleMotion();

    private void display(int page) {
        storyAuto.sync(playing(24,page));
        int[] icons = DEFAULT.clone();
        long show = buttons(page,icons);
        if ((show & (1L<<16)) == 0) farIcon=false;
        if ((show & (1L<<42)) == 0) smallMap=false;
        if (farIcon) show = (show & ~(1L<<16)) | 1L<<44;
        if (smallMap) show = (show & ~(1L<<42)) | 1L<<45;
        for (int i=0; i<keys.length; i++) {
            if ((show & (1L<<i)) == 0 || keys[i].alpha == 0) {
                remove(i);
                continue;
            }
            TouchDeck.Key k = keys[i];
            if (windows[i] == null) add(root,i,NAMES[i],k.x,k.y,2*k.r*scale);
            Action button = (Action)windows[i].getContentView();
            button.sprite(icons[i]);
            if (i==24 || i==31) {
                button.auto = i==24 ? storyAuto : battleAuto;
                button.invalidate();
            } else button.playing(playing(i,page));
        }
        alpha(opacity);
    }

    static float hitHeight(int index) { return index == 26 || index == 27 ? .38f : 1f; }

    private boolean farIcon, smallMap;
    private PopupWindow runArt;
    private void add(View root, int index, String name, float x, float y, float scale) {
        int size = Math.round(root.getHeight() * scale);
        int height = Math.round(size * hitHeight(index));
        Action button = new Action(root, index, name, index == 0 ? eyeToggle : index == 1 && runToggle, sound);
        if (index==16 || index==44 || index==42 || index==45) button.swap=()->{
            if (input(index)==16) farIcon=!farIcon;
            else smallMap=!smallMap;
            display(lastPage);
        };
        PopupWindow window = new PopupWindow(button, size, height, false);
        windows[index] = window;
        window.setSplitTouchEnabled(true);
        window.showAtLocation(root, Gravity.TOP | Gravity.LEFT,
                Math.round(root.getWidth()*x)-size/2, Math.round(root.getHeight()*y)-height/2);
        if (index==1) {
            // Room for the 1.32x pulse without expanding the input window.
            int extent=Math.round(size*1.4f);
            button.runLayer=new View(root.getContext()) {
                @Override protected void onDraw(Canvas c) {
                    c.translate((extent-size)*.5f,(extent-size)*.5f);
                    c.scale(size/100f,size/100f);
                    button.drawRunner(c);
                }
            };
            runArt=new PopupWindow(button.runLayer,extent,extent,false);
            runArt.setTouchable(false);
            runArt.setClippingEnabled(false);
            runArt.showAtLocation(root,Gravity.TOP|Gravity.LEFT,
                    Math.round(root.getWidth()*x)-extent/2,Math.round(root.getHeight()*y)-extent/2);
        }
    }

    int visibleWindows() {
        int count=0;
        for (PopupWindow window : windows)
            if (window!=null && window.isShowing() && window.getContentView().getAlpha()>0) count++;
        return count;
    }

    void alpha(int percent) {
        opacity = percent;
        if (runArt!=null) runArt.getContentView().setAlpha(percent*keys[1].alpha/10000f);
        for (int i=0;i<windows.length;i++) if (windows[i] != null)
            windows[i].getContentView().setAlpha(percent * keys[i].alpha / 10000f);
    }

    private void remove(int i) {
        if (windows[i] == null) return;
        Action button = (Action)windows[i].getContentView();
        if (button.active) setAction(button.action, false);
        if (i==1 && runArt!=null) {
            runArt.dismiss();
            runArt=null;
            button.runLayer=null;
        }
        windows[i].dismiss();
        windows[i] = null;
    }

    void dismiss() {
        root.removeCallbacks(refresh);
        for (int i=0;i<windows.length;i++) remove(i);
    }

    private static Path polygon(float... points) {
        Path path = new Path();
        path.moveTo(points[0], points[1]);
        for (int i=2; i<points.length; i+=2) path.lineTo(points[i], points[i+1]);
        path.close();
        return path;
    }

    private static Path icon(int action) {
        if (action == 2) return polygon(32,41,45,41,45,29,58,24,59,76,47,73,46,60,35,60,
                31,43);
        Path eye = new Path();
        eye.moveTo(7,61);
        eye.cubicTo(24,43,47,37,69,32);
        eye.lineTo(66,36); eye.lineTo(91,32); eye.lineTo(81,44);
        eye.lineTo(87,45); eye.lineTo(72,56); eye.lineTo(78,58);
        eye.cubicTo(46,75,36,65,19,61); eye.close();
        eye.moveTo(20,59); eye.quadTo(26,53,33,51);
        eye.cubicTo(38,67,57,64,61,45);
        eye.lineTo(72,43); eye.cubicTo(60,68,41,65,20,59); eye.close();
        eye.moveTo(36,50); eye.lineTo(41,48);
        eye.cubicTo(43,59,54,55,54,45); eye.lineTo(58,44);
        eye.cubicTo(55,62,40,63,36,50); eye.close();
        eye.setFillType(Path.FillType.EVEN_ODD);
        return eye;
    }

    static final class Action extends View {
        final int action;
        boolean active;
        final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        final Path glyph, plate;
        private static final int RED = 0xffff1018;
        private static final android.graphics.ColorFilter RED_INK =
                new android.graphics.ColorMatrixColorFilter(new float[]{
                        1,0,0,0,0, 0,.063f,0,0,0, 0,0,.094f,0,0, 0,0,0,1,0});
        private boolean flashing;
        private final Runnable endFlash = () -> {
            flashing = false;
            invalidate();
        };
        private int cell = -1;
        private android.graphics.Bitmap bitmap;
        private Motion auto;
        private boolean running;
        void playing(boolean value) {
            if (running == value) return;
            running = value;
            invalidate();
        }
        private final android.graphics.Rect source = new android.graphics.Rect();
        private Runnable swap;
        private final int slot;
        void sprite(int value) {
            if (value == cell) return;
            cell = value;
            bounds.set(0,0,100,100);
            if (cell==34 || cell==35 || cell==36 || cell==40) {
                bitmap = atlas(this,4);
                if (bitmap != null) {
                    int w=bitmap.getWidth()/2, h=bitmap.getHeight()/2;
                    int x=cell==36 || cell==40 ? w : 0, y=cell==34 || cell==40 ? h : 0;
                    source.set(x,y,x+w,y+h);
                }
                paint.setFilterBitmap(true);
            }
            if (cell >= 31) { invalidate(); return; }
            if (cell == 27) {
                paint.setFilterBitmap(true);
                bitmap = atlas(this,3);
                source.set(444,0,887,443);
            } else if (cell >= 25) {
                paint.setFilterBitmap(true);
                bitmap = atlas(this,cell <= 26 ? 1 : 2);
                if (cell <= 26) {
                    int x = cell == 25 ? 24 : 448;
                    source.set(x,48,x+407,418);
                    bounds.set(0,5,100,95);
                } else {
                    int x = cell == 29 ? 0 : 444;
                    source.set(x,267,x+440,430);
                    bounds.set(0,31,100,69);
                }
            } else if (cell >= 0) {
                bitmap = atlas(this,0);
                paint.setFilterBitmap(true);
                int[] x = {0,251,cell >= 20 ? 465 : 490,cell < 5 ? 745 : 731,994,1254};
                int[] y = {0,266,512,763,1000,1254};
                int col = cell % 5, row = cell / 5;
                source.set(x[col],y[row],x[col+1],y[row+1]);
            }
            invalidate();
        }
        private final android.graphics.RectF bounds = new android.graphics.RectF(0,0,100,100);

        final boolean toggle, sound;
        Action(View root, int index, String name, boolean toggle, boolean sound) {
            super(root.getContext());
            slot = index;
            action = input(index);
            this.toggle = toggle;
            this.sound = sound;
            setSoundEffectsEnabled(false);
            setContentDescription(name);
            setClickable(true);
            if (index >= 9 && DEFAULT[index] < 0) {
                plate = null;
                paint.setStrokeJoin(Paint.Join.ROUND);
                if (index == 13) {
                    glyph = polygon(6,32,32,20,32,79,6,91);
                    glyph.addPath(polygon(38,20,62,32,62,91,38,79));
                    glyph.addPath(polygon(68,32,94,20,94,79,68,91));
                } else if (index == 19) {
                    glyph = polygon(16,21,55,48,8,80,24,50);
                    glyph.addPath(polygon(55,16,92,45,44,80,61,48));
                } else if (index == 20 || index == 25 || index == 32) {
                    glyph = null;
                    return;
                } else if (index == 22) {
                    glyph = polygon(35,6,65,6,65,16,59,16,59,27,70,33,70,87,66,93,34,93,30,87,30,33,41,27,41,16,35,16);
                    glyph.addRect(36,36,64,86,Path.Direction.CW);
                    glyph.addPath(polygon(39,62,61,52,61,83,39,83));
                    glyph.addCircle(46,47,4,Path.Direction.CW);
                } else if (index == 23) {
                    glyph = polygon(10,21,50,6,90,21,86,58,74,76,50,94,26,76,14,58);
                    glyph.addPath(polygon(20,28,50,17,80,28,76,55,66,70,50,82,34,70,24,55));
                    glyph.addPath(polygon(50,23,73,32,70,54,62,65,50,74));
                } else if (index == 28) {
                    glyph = new Path();
                    glyph.addCircle(42,42,32,Path.Direction.CW);
                    glyph.addCircle(42,42,22,Path.Direction.CW);
                    glyph.addCircle(42,42,8,Path.Direction.CW);
                    glyph.addPath(polygon(60,70,70,60,93,83,83,93));
                } else {
                    glyph = new Path();
                    glyph.addPath(ActionInk.AUTO);
                }
                glyph.setFillType(Path.FillType.EVEN_ODD);
                return;
            }
            if (index >= 9) {
                glyph = plate = null;
                sprite(DEFAULT[index]);
                return;
            }
            if (index >= 3) {
                plate = null;
                paint.setStrokeJoin(Paint.Join.ROUND);
                if (index < 7) {
                    glyph = ActionInk.UP;
                } else {
                    glyph = ActionInk.LEFT;
                }
                return;
            }
            if (index==1) { glyph=plate=null; return; }
            glyph = icon(index);
            if (index == 2) glyph.addPath(polygon(61,42,75,40,74,55,62,56));
            plate = polygon(3,82,28,31,92,9,74,69);
            paint.setStrokeJoin(Paint.Join.ROUND);
        }

        private void outlined(Canvas canvas, Path path, int ink, float stroke) {
            paint.setStyle(Paint.Style.FILL_AND_STROKE);
            paint.setStrokeJoin(Paint.Join.ROUND);
            paint.setStrokeWidth(stroke);
            paint.setColor(Color.BLACK);
            canvas.drawPath(path, paint);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(ink);
            canvas.drawPath(path, paint);
        }

        private View runLayer;
        private long runStart;
        private void drawRunner(Canvas c) {
            boolean pulse=active || isPressed();
            if (pulse && !isPressed() && !compressing) {
                long t=(android.os.SystemClock.uptimeMillis()-runStart)%200;
                float size=1+.32f*Math.max(0, t<34 ? t/34f : (100-t)/66f);
                c.scale(size,size,50,50);
                if (t>=90) c.rotate(5f*(float)Math.sin((t-90)*Math.PI/50),50,50);
                if (runLayer!=null) runLayer.postInvalidateOnAnimation();
            }
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(0x60000000);
            c.drawPath(ActionInk.SHADOW,paint);
            outlined(c,ActionInk.RUN,pulse ? RED : Color.WHITE,5);
        }

        private void drawCommand(Canvas c,int ink) {
            if (bitmap==null) return;
            boolean next=cell==25;
            paint.setColor(Color.BLACK);
            c.drawPath(next ? ActionInk.NEXT_JOIN : ActionInk.BACK_JOIN,paint);
            c.save();
            if (next) c.translate(0,3);
            else c.rotate(180,50,30.5f);
            outlined(c,ActionInk.ARROW,ink,10);
            c.restore();
            c.save();
            c.clipPath(next ? ActionInk.NEXT_TYPE : ActionInk.BACK_TYPE);
            c.drawBitmap(bitmap,source,bounds,paint);
            c.restore();
        }

        private void drawSun(Canvas c,boolean swap) {
            c.save();
            c.translate(swap ? 44 : 52,swap ? 43 : 48);
            c.rotate(swap ? 10 : -8);
            if (swap) c.scale(.9f,.84f);
            paint.setColor(Color.BLACK);
            c.drawPath(ActionInk.SUN,paint);
            c.restore();
        }

        private void drawWeapon(Canvas c,int ink) {
            if (action==20) {
                outlined(c,ActionInk.CARD,ink,9);
                drawSun(c,false);
                outlined(c,ActionInk.SPARK,ink,5);
            } else {
                c.save();
                if (action==25) {
                    c.rotate(-10,50,50);
                    paint.setStrokeJoin(Paint.Join.MITER);
                    paint.setStrokeMiter(2);
                    paint.setStyle(Paint.Style.FILL_AND_STROKE);
                    paint.setColor(Color.BLACK);
                    paint.setStrokeWidth(3);
                    c.drawPath(ActionInk.GUN,paint);
                    paint.setStyle(Paint.Style.FILL);
                    paint.setColor(ink);
                    c.drawPath(ActionInk.STEEL,paint);
                } else {
                    paint.setStyle(Paint.Style.STROKE);
                    paint.setStrokeCap(Paint.Cap.BUTT);
                    paint.setColor(Color.BLACK);
                    paint.setStrokeWidth(10);
                    c.drawPath(ActionInk.CABLE,paint);
                    paint.setColor(ink);
                    paint.setStrokeWidth(4);
                    c.drawPath(ActionInk.CABLE,paint);
                    outlined(c,ActionInk.HOOK,ink,6);
                    outlined(c,ActionInk.COLLAR,ink,5);
                    paint.setColor(Color.BLACK);
                    c.drawPath(ActionInk.FACET,paint);
                }
                c.restore();
            }
        }
        private void drawRush(Canvas canvas,long now) {
            float angle=auto.angle(now,BattleMotion.RUSH_PERIOD);
            canvas.save();
            canvas.translate(36,42);
            canvas.save();
            canvas.rotate(211+angle);
            paint.setColor(Color.BLACK);
            canvas.drawPath(ActionInk.RUSH_SWEEP,paint);
            paint.setColor(RED);
            canvas.drawPath(ActionInk.RUSH_GLINT,paint);
            for (int i=0;i<4;i++) {
                paint.setAlpha(100-24*i);
                canvas.drawPath(ActionInk.RUSH_WAKE,paint);
                canvas.rotate(8);
            }
            canvas.restore();
            canvas.rotate(-4+auto.angle(now,540));
            paint.setColor(Color.BLACK);
            canvas.drawPath(ActionInk.RUSH_GLINT,paint);
            canvas.restore();
            canvas.rotate(angle,36,42);
            outlined(canvas,glyph,RED,6);
        }

        @Override protected void onDraw(Canvas canvas) {
            canvas.translate(0,(getHeight()-getWidth())*.5f);
            canvas.scale(getWidth()/100f, getWidth()/100f);
            paint.setStyle(Paint.Style.FILL);
            if (action==1) {
                if (runLayer==null) drawRunner(canvas);
                return;
            }
            if (action==24 || action==31) {
                // Keep the arrow tip and label outline inside the view for a full turn.
                canvas.scale(.94f,.94f,66,45);
                boolean spinning = auto!=null && auto.running;
                canvas.save();
                if (spinning && action==31) {
                    drawRush(canvas,android.os.SystemClock.uptimeMillis());
                } else {
                    if (spinning) canvas.rotate(auto.angle(android.os.SystemClock.uptimeMillis(),1050),36,42);
                    outlined(canvas,glyph,spinning ? RED : Color.WHITE,6);
                }
                if (spinning) postInvalidateOnAnimation();
                canvas.restore();
                outlined(canvas,ActionInk.AUTO_LABEL,Color.WHITE,5);
                return;
            }
            boolean red = running || active || isPressed() || flashing;
            int ink = red ? RED : Color.WHITE;
            if (action==20 || action==25 || action==32) {
                drawWeapon(canvas,ink);
                return;
            }
            switch (cell) {
                case 25: case 26:
                    drawCommand(canvas,ink);
                    return;
                case 5:
                    outlined(canvas,ActionInk.REPLY,ink,10);
                    outlined(canvas,ActionInk.BUBBLE,ink,10);
                    paint.setColor(Color.BLACK);
                    for (int i=0;i<3;i++) canvas.drawCircle(26+15*i,43-2*i,4,paint);
                    return;
                case 7:
                    outlined(canvas,ActionInk.HINT,ink,9);
                    paint.setColor(Color.BLACK);
                    canvas.drawPath(ActionInk.QUESTION,paint);
                    outlined(canvas,ActionInk.FLASH,ink,5);
                    return;
                case 31:
                    outlined(canvas,ActionInk.STATUS,ink,9);
                    return;
                case 32:
                    outlined(canvas,ActionInk.SKILL,ink,9);
                    drawSun(canvas,true);
                    outlined(canvas,ActionInk.RETURN,ink,7);
                    outlined(canvas,ActionInk.SWAP,ink,7);
                    return;
                case 37: case 39: {
                    canvas.rotate(-9,50,50);
                    paint.setTextAlign(Paint.Align.CENTER);
                    paint.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
                    paint.setTextSkewX(-.14f);
                    paint.setTextSize(48);
                    String label = cell==37 ? "Aa" : "±";
                    float y = 66;
                    if (cell==39) {
                        paint.setStyle(Paint.Style.STROKE);
                        paint.setColor(Color.BLACK);
                        paint.setStrokeWidth(20);
                        canvas.drawLine(65,65,87,92,paint);
                        canvas.drawCircle(45,45,33,paint);
                        paint.setColor(ink);
                        paint.setStrokeWidth(8);
                        canvas.drawLine(65,65,87,92,paint);
                        canvas.drawCircle(45,45,33,paint);
                    }
                    paint.setStyle(Paint.Style.FILL_AND_STROKE);
                    paint.setStrokeWidth(10);
                    paint.setColor(Color.BLACK);
                    canvas.drawText(label,cell==39 ? 43 : 46,y,paint);
                    paint.setStyle(Paint.Style.FILL);
                    paint.setColor(ink);
                    canvas.drawText(label,cell==39 ? 43 : 46,y,paint);
                    return;
                }
                case 38:
                case 33:
                    paint.setColor(0x60000000);
                    canvas.drawPath(ActionInk.SHADOW,paint);
                    paint.setColor(RED);
                    canvas.drawPath(ActionInk.STRIPE,paint);
                    outlined(canvas,cell==38 ? EXIT : ActionInk.HIDE,ink,5);
                    return;
            }
            if (cell >= 0) {
                canvas.save();
                if (cell==27) {
                    // Widen perpendicular to the blade without changing tip-to-pommel length.
                    canvas.rotate(46,50,50);
                    canvas.scale(1,1.32f,50,50);
                    canvas.rotate(-46,50,50);
                }
                paint.setColorFilter(red ? RED_INK : null);
                if (bitmap != null) canvas.drawBitmap(bitmap,source,bounds,paint);
                paint.setColorFilter(null);
                canvas.restore();
                return;
            }
            canvas.save();
            if (running) {
                long now = android.os.SystemClock.uptimeMillis();
                canvas.translate(2f*(float)Math.sin(now*.042),-1f*(float)Math.sin(now*.042));
                postInvalidateOnAnimation();
            }
            if (action == 8) canvas.scale(-1,1,50,50);
            if (action == 22) canvas.rotate(36,50,50);
            if (action == 4) canvas.rotate(180,50,50);
            if (action == 5) canvas.rotate(-90,50,50);
            if (action == 6) canvas.rotate(90,50,50);
            if (plate != null) {
                paint.setColor(0x77000000);
                canvas.drawPath(plate, paint);
            }
            paint.setStyle(Paint.Style.FILL_AND_STROKE);
            paint.setStrokeWidth(action>=3 && action<=8 ? 10 : 6);
            paint.setColor(Color.BLACK);
            canvas.drawPath(glyph, paint);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(red ? RED : Color.WHITE);
            canvas.drawPath(glyph, paint);
            if (action == 19 && running) {
                paint.setColor(Color.BLACK);
                long now = android.os.SystemClock.uptimeMillis();
                for (int i=0; i<4; ++i) {
                    float y=33+10*i, x=84-(now+i*67)%260*.34f;
                    paint.setStrokeWidth(i==1 ? 4 : 2.5f);
                    canvas.drawLine(x-31,y+3,x,y,paint);
                }
            } else if (action == 13) {
                paint.setColor(Color.BLACK);
                paint.setStyle(Paint.Style.FILL_AND_STROKE);
                paint.setStrokeWidth(7);
                canvas.drawPath(PIN,paint);
                paint.setStyle(Paint.Style.FILL);
                paint.setColor(red ? RED : Color.WHITE);
                canvas.drawPath(PIN,paint);
                paint.setColor(Color.BLACK);
                canvas.drawCircle(55,28,8,paint);
            }
            canvas.restore();
        }

        private static final Path EXIT = new Path();
        static {
            EXIT.moveTo(18,48);
            EXIT.lineTo(24,18);
            EXIT.lineTo(34,27);
            EXIT.cubicTo(85,4,94,65,35,86);
            EXIT.cubicTo(67,56,62,32,43,42);
            EXIT.lineTo(51,51);
            EXIT.close();
        }
        private static final Path PIN = new Path();
        static {
            PIN.moveTo(55,61);
            PIN.cubicTo(49,51,35,40,35,28);
            PIN.arcTo(35,8,75,48,180,180,false);
            PIN.cubicTo(75,40,61,51,55,61);
            PIN.close();
        }

        private boolean compressing;
        private void compress() {
            View art=runLayer!=null ? runLayer : this;
            art.animate().cancel();
            compressing=true;
            art.invalidate();
            art.animate().scaleX(.79f).scaleY(.79f).rotation(auto==null && runLayer==null ? -7 : 0)
                    .setDuration(50).setInterpolator(null).withEndAction(()->{
                        compressing=false;
                        if (!isPressed()) rebound();
                    }).start();
        }

        private void rebound() {
            View art=runLayer!=null ? runLayer : this;
            art.invalidate();
            art.animate().scaleX(1).scaleY(1).rotation(0).setDuration(190)
                    .setInterpolator(new OvershootInterpolator(1.8f)).start();
        }

        private boolean insideBanner(MotionEvent e) {
            if (bitmap == null || (action != 26 && action != 27)) return true;
            int x = source.left + (int)(e.getX()*source.width()/getWidth());
            int y = source.top + (int)(e.getY()*source.height()/getHeight());
            return source.contains(x,y) && Color.alpha(bitmap.getPixel(x,y)) >= 64;
        }

        @Override public boolean onTouchEvent(MotionEvent e) {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    if (!insideBanner(e)) return false;
                    if (auto instanceof BattleMotion && auto.running)
                        ((BattleMotion)auto).cancel(android.os.SystemClock.uptimeMillis());
                    else if (auto instanceof AutoMotion) ((AutoMotion)auto).press();
                    setPressed(true);
                    removeCallbacks(endFlash);
                    flashing = true;
                    postDelayed(endFlash,125);
                    if (sound) P5Feedback.actionSound();
                    if (!toggle && action != 2 && action != 16) {
                        active = true;
                        setAction(action, true);
                    }
                    if (runLayer!=null) runStart=android.os.SystemClock.uptimeMillis();
                    compress();
                    invalidate();
                    break;
                case MotionEvent.ACTION_CANCEL:
                case MotionEvent.ACTION_UP:
                    setPressed(false);
                    if (e.getActionMasked() == MotionEvent.ACTION_CANCEL) flashing = false;
                    if (!toggle && active) {
                        active = false;
                        setAction(action, false);
                    }
                    if (e.getActionMasked() == MotionEvent.ACTION_UP && e.getX() >= 0 && e.getY() >= 0
                            && e.getX() < getWidth() && e.getY() < getHeight()) performClick();
                    // Input is released immediately. A short tap still completes the downstroke.
                    if (!compressing) rebound();
                    invalidate();
                    break;
            }
            return true;
        }

        @Override public boolean performClick() {
            super.performClick();
            if (action == 16) {
                setAction(slot == 44 ? 33 : 16, true);
                if (swap!=null) swap.run();
                return true;
            }
            if (action == 11 && swap!=null) swap.run();
            if (toggle) active = !active;
            if (toggle || action == 2) setAction(action, active || action == 2);
            invalidate();
            return true;
        }
    }
}
