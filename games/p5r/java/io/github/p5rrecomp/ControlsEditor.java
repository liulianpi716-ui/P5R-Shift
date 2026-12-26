package io.github.p5rrecomp;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import org.json.JSONObject;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;

public final class ControlsEditor extends Activity {
    private static final int OPEN = 4101, CREATE = 4102;
    private TouchDeck deck;
    private DeckArt art;
    private EditorView canvas;
    private FrameLayout root;
    private LinearLayout tool, selectedTools;
    private TextView collapse;
    private int selected = -1;
    private static final int GEAR = 128; // outside the native layout's 128 slots
    private TouchDeck.Key gear;
    static TouchDeck.Key gear(Context c, String id) {
        android.content.SharedPreferences p = c.getSharedPreferences("settings-button", MODE_PRIVATE);
        return new TouchDeck.Key(0, 0, p.getFloat(id+".x", .5f), p.getFloat(id+".y", .112f),
                p.getFloat(id+".r", .051f), p.getInt(id+".alpha", 100), 0);
    }
    private TouchDeck.Key keyAt(int i) { return i == GEAR ? gear : deck.keys.get(i); }
    private void saveGear() {
        getSharedPreferences("settings-button", MODE_PRIVATE).edit()
                .putFloat(deck.id+".x",gear.x).putFloat(deck.id+".y",gear.y)
                .putFloat(deck.id+".r",gear.r).putInt(deck.id+".alpha",gear.alpha).apply();
    }
    private int opacity = 85;
    private boolean dirty;
    private boolean toolsCollapsed;
    private String pendingDelete;
    private float sizeScale = 1f;
    private float toolX=-1, toolY=-1;
    private int selectedGroup;
    private TouchDeck pendingImport;

    private File configFile() { return new File(GameActionEditor.dataRoot(this), "config.txt"); }
    private String tr(String zh, String es, String en) { return Lang.current().equals("es") ? es : Lang.current().equals("en") ? en : zh; }
    private int dp(float v) { return Math.round(v * getResources().getDisplayMetrics().density); }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
        if (Build.VERSION.SDK_INT >= 28) {
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            getWindow().setAttributes(lp);
        }
        Map<String,String> c = Launcher.readConfig(configFile());
        deck = state != null && state.getString("deck") != null
                ? TouchDeck.parse(state.getString("id"), state.getString("name"), state.getString("deck"))
                : TouchDeck.load(c, TouchDeck.active(c));
        if (state != null) { toolX=state.getFloat("tx",-1);toolY=state.getFloat("ty",-1);selectedGroup=state.getInt("group");selected = state.getInt("selected", -1); dirty = state.getBoolean("dirty"); pendingDelete = state.getString("deleted"); }
        try { opacity = Math.max(0, Math.min(100, Integer.parseInt(c.get("NX_TOUCH_OPACITY")))); } catch (Exception ignored) { }
        try { sizeScale = Math.max(50, Math.min(160, Integer.parseInt(c.get("NX_TOUCH_SIZE")))) / 100f; } catch (Exception ignored) { }
        gear = gear(this, deck.id);
        if (state != null && state.containsKey("gear")) {
            float[] g = state.getFloatArray("gear");
            gear = new TouchDeck.Key(0,0,g[0],g[1],g[2],(int)g[3],0);
        }
        art = new DeckArt(this);
        root = new FrameLayout(this);
        root.setBackgroundColor(P5Theme.INK_BLACK);
        android.graphics.Bitmap frame = GameActivity.editorFrame;
        if (getIntent().getBooleanExtra("use_game_frame", false) && frame != null) {
            android.graphics.drawable.BitmapDrawable backdrop =
                    new android.graphics.drawable.BitmapDrawable(getResources(), frame);
            backdrop.setGravity(Gravity.FILL);
            root.setBackground(backdrop);
        }
        canvas = new EditorView(this); canvas.globalOpacity = opacity; root.addView(canvas, new FrameLayout.LayoutParams(-1,-1));
        buildTools(); setContentView(root); hideBars();
        canvas.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob)->{if(r-l!=or-ol||b-t!=ob-ot)refreshSelected();});
    }

    private void hideBars() {
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_FULLSCREEN);
    }
    @Override public void onWindowFocusChanged(boolean focus) { super.onWindowFocusChanged(focus); if (focus) hideBars(); else stopRepeat(); }

    @Override protected void onDestroy(){art.close();super.onDestroy();}
    private LinearLayout row() {
        LinearLayout r=new LinearLayout(this);r.setGravity(Gravity.CENTER_VERTICAL);return r;
    }
    private void add(LinearLayout line,String text,Runnable action,boolean red){
        int width=line.getChildCount()==1&&line.getChildAt(0)==collapse?dp(98):Math.min(dp(142),Math.max(dp(62),dp(28)+dp(text.matches(".*[一-龥].*")?text.length()*14:text.length()*8)));
        P5Views.SlashButton v=new P5Views.SlashButton(this,text,red,34);
        v.setPrimaryLabelSizeDp(14);v.setPrimarySlashVisible(false);
        v.setContentDescription(text);
        v.setOnClickListener(b->action.run());
        line.addView(v,new LinearLayout.LayoutParams(width,dp(36)));
    }
    private void placeTools(){
        if(root.getWidth()==0)return;
        if(toolX<0){toolX=root.getWidth()*.19f;toolY=root.getHeight()*.18f;}
        float x=Math.max(0,Math.min(root.getWidth()-tool.getWidth(),toolX));
        float y=Math.max(0,Math.min(root.getHeight()-tool.getHeight(),toolY));
        tool.setX(x);tool.setY(y);
        float top=y+tool.getHeight()+dp(4);
        if(top+selectedTools.getHeight()>root.getHeight())top=y-dp(4)-selectedTools.getHeight();
        int cardWidth=selectedTools.getWidth();
        float right=root.getWidth()-cardWidth;
        float left=Math.max(0,Math.min(x,right));
        top=Math.max(0,top);
        if(selectedTools.getVisibility()==View.VISIBLE && cardWidth>0){
            RectF card=new RectF(left,top,left+cardWidth,top+selectedTools.getHeight());
            for(int i=0;i<=deck.keys.size();i++){
                TouchDeck.Key key=i==deck.keys.size()?gear:deck.keys.get(i);
                if((key==gear?GEAR:i)!=selected && (selectedGroup==0 || key.group!=selectedGroup))continue;
                float cx=key.x*root.getWidth(), cy=key.y*root.getHeight();
                float rx=halfWidthNorm(key)*root.getWidth()+dp(14),ry=radiusPx(key)+dp(14);
                if(card.intersects(cx-rx,cy-ry,cx+rx,cy+ry)){
                    left=cx<root.getWidth()/2f?Math.max(0,right-dp(12)):dp(12);
                    break;
                }
            }
        }
        selectedTools.setX(left);
        selectedTools.setY(top);
    }
    private void buildTools() {
        tool = new P5Views.DialogFrameLayout(this); tool.setOrientation(LinearLayout.VERTICAL); tool.setPadding(dp(5),dp(4),dp(5),dp(4));
         tool.setElevation(dp(8));
        HorizontalScrollView firstScroll = new HorizontalScrollView(this); firstScroll.setHorizontalScrollBarEnabled(false);
        LinearLayout first = row();
        collapse = new TextView(this);
        collapse.setText("☰"); collapse.setTextColor(Color.WHITE); collapse.setGravity(Gravity.CENTER);
        collapse.setBackgroundColor(P5Theme.P5_RED); collapse.setPadding(dp(9),dp(3),dp(9),dp(3));
        collapse.setContentDescription(tr("点按折叠，拖动移动工具栏","Mover barra","Move toolbar"));
        collapse.setOnClickListener(v -> toggleTools());
        collapse.setOnTouchListener(new View.OnTouchListener() {
            float x,y,ox,oy;
            boolean moving;
            public boolean onTouch(View v,MotionEvent e) {
                switch (e.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN:
                        v.getParent().requestDisallowInterceptTouchEvent(true);
                        x=e.getRawX(); y=e.getRawY(); ox=tool.getX(); oy=tool.getY(); moving=false;
                        break;
                    case MotionEvent.ACTION_MOVE:
                        float dx=e.getRawX()-x, dy=e.getRawY()-y;
                        moving |= Math.hypot(dx,dy)>dp(5);
                        if (moving) {
                            toolX=Math.max(0,Math.min(root.getWidth()-tool.getWidth(),ox+dx));
                            toolY=Math.max(0,Math.min(root.getHeight()-tool.getHeight(),oy+dy));
                            placeTools();
                        }
                        break;
                    case MotionEvent.ACTION_UP:
                        if (!moving) v.performClick();
                        break;
                }
                return true;
            }
        });
        first.addView(collapse, new LinearLayout.LayoutParams(-2, dp(36)));
        add(first, ("keyboard".equals(deck.id)?tr("键盘","Teclado","Keyboard"):deck.name) + " ▾", this::chooseDeck, false);
        add(first,tr("移动轮盘","Palanca","Stick"),this::openStick,false);
        add(first, tr("更多按键","Más teclas","More keys"), this::chooseSource, false);
        add(first, tr("配置导入或导出","Importar / exportar","Import / export"), this::more, false); add(first,tr("重置","Restablecer","Reset"),this::confirmReset,false);
        add(first,tr("取消","Cancelar","Cancel"),this::cancel,false); add(first,tr("保存","Guardar","Save"),this::save,true);
        firstScroll.addView(first); tool.addView(firstScroll);
        selectedTools=new P5Views.DialogFrameLayout(this);
        selectedTools.setOrientation(LinearLayout.HORIZONTAL);
        selectedTools.setPadding(dp(12),dp(7),dp(12),dp(7));
        selectedTools.setElevation(dp(7));
        selectedTools.setClickable(true);
        root.addView(tool,new FrameLayout.LayoutParams(-2,-2));
        root.addView(selectedTools,new FrameLayout.LayoutParams(-2,-2));
        tool.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob)->placeTools());
        selectedTools.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob)->placeTools());
        refreshSelected();
    }
    private void toggleTools(){
        toolsCollapsed=!toolsCollapsed;
        LinearLayout first=(LinearLayout)((HorizontalScrollView)tool.getChildAt(0)).getChildAt(0);
        for(int i=1;i<first.getChildCount();i++)first.getChildAt(i).setVisibility(toolsCollapsed?View.GONE:View.VISIBLE);
        refreshSelected();
    }
    private TextView label(String text){
        TextView v=new TextView(this);v.setText(text);v.setTextSize(13);v.setTextColor(Color.WHITE);
        v.setTypeface(P5Theme.condensedBold());v.setGravity(Gravity.CENTER);return v;
    }
    private static final int SIZE=0, ALPHA=1, AXIS_X=2, AXIS_Y=3, MOVE=-1;
    private final android.widget.SeekBar[] bars=new android.widget.SeekBar[4];
    private final TextView[] values=new TextView[4], captions=new TextView[4];
    private TextView leftArrow,rightArrow,modeLabel;
    private int fineMode=MOVE;
    private TouchDeck.Key anchor;

    private float coordinate(boolean x){
        if(selectedGroup==0)return x?anchor.x:anchor.y;
        float sum=0;int count=0;
        for(TouchDeck.Key k:deck.keys)if(k.group==selectedGroup){sum+=x?k.x:k.y;count++;}
        return sum/count;
    }
    private void syncBars(){
        if(anchor==null)return;
        int[] levels={Math.round(anchor.r*1000)-15,anchor.alpha,
                Math.round(coordinate(true)*canvas.getWidth()),Math.round(coordinate(false)*canvas.getHeight())};
        for(int i=0;i<4;i++){
            bars[i].setProgress(levels[i]);
            values[i].setText(i==SIZE?((levels[i]+15)/10f)+"%":i==ALPHA?levels[i]+"%":String.valueOf(levels[i]));
        }
    }
    private void applyLevel(int type,int n){
        if(type==AXIS_X||type==AXIS_Y){
            float dx=type==AXIS_X?n/(float)canvas.getWidth()-coordinate(true):0;
            float dy=type==AXIS_Y?n/(float)canvas.getHeight()-coordinate(false):0;
            if(selectedGroup>0)moveTogether(selectedGroup,dx,dy);else moveKey(anchor,dx,dy);
        }else{
            if(anchor==gear){
                if(type==SIZE){gear.r=(n+15)/1000f;moveKey(gear,0,0);}
                else gear.alpha=Math.max(10,n);
            }
            for(TouchDeck.Key k:deck.keys)if(k==anchor||selectedGroup>0&&k.group==selectedGroup){
                if(type==SIZE){k.r=(n+15)/1000f;moveKey(k,0,0);}else k.alpha=n;
            }
        }
        dirty=true;canvas.invalidate();syncBars();
    }
    private void slider(LinearLayout col,int type,String name,int max){
        LinearLayout line=row();
        TextView caption=captions[type]=label(name);
        caption.setOnClickListener(v->{stopRepeat();setMode(fineMode==type?MOVE:type);});
        line.addView(caption,dp(50),dp(30));
        android.widget.SeekBar bar=bars[type]=new android.widget.SeekBar(this);
        bar.setMax(max);bar.setContentDescription(name);
        bar.setProgressTintList(android.content.res.ColorStateList.valueOf(P5Theme.P5_RED));
        bar.setThumbTintList(android.content.res.ColorStateList.valueOf(Color.WHITE));
        bar.setOnSeekBarChangeListener(new android.widget.SeekBar.OnSeekBarChangeListener(){
            public void onStartTrackingTouch(android.widget.SeekBar b){setMode(type);}
            public void onStopTrackingTouch(android.widget.SeekBar b){placeTools();}
            public void onProgressChanged(android.widget.SeekBar b,int n,boolean user){
                if(!user||b!=bars[type]||anchor==null)return;
                setMode(type);
                applyLevel(type,n);
            }
        });
        line.addView(bar,dp(125),dp(30));line.addView(values[type]=label(""),dp(48),dp(30));
        values[type].setOnClickListener(v->caption.performClick());
        col.addView(line);
    }
    private void setMode(int mode){
        fineMode=mode;
        for(int i=0;i<captions.length;i++)captions[i].setBackgroundColor(i==mode?P5Theme.P5_RED:Color.TRANSPARENT);
        for(TextView v:new TextView[]{leftArrow,rightArrow}){
            v.setBackgroundColor(mode==MOVE?P5Theme.PAPER_WHITE:P5Theme.P5_RED);
            v.setTextColor(mode==MOVE?P5Theme.INK_BLACK:Color.WHITE);
        }
        leftArrow.setText(mode==MOVE?"←":"−");
        rightArrow.setText(mode==MOVE?"→":"+");
        modeLabel.setText(mode==MOVE?tr("移动","XY","Move"):captions[mode].getText());
        modeLabel.setTextColor(mode==MOVE?P5Theme.PAPER_WHITE:Color.WHITE);
        modeLabel.setBackgroundColor(mode==MOVE?0xff35333a:P5Theme.P5_RED);
    }
    private View heldArrow;
    private int heldX,heldY,ticks;
    private final Runnable repeatStep=new Runnable(){
        @Override public void run(){
            if(heldArrow==null)return;
            if(!heldArrow.isShown()||!heldArrow.hasWindowFocus()||anchor==null){stopRepeat();return;}
            ticks++;
            int step=(fineMode==SIZE||fineMode==ALPHA)&&heldX!=0?1:ticks<6?2:ticks<16?8:ticks<30?18:32;
            nudge(heldX*step,heldY*step);
            heldArrow.postDelayed(this,40);
        }
    };
    private void stopRepeat(){
        if(heldArrow==null)return;
        heldArrow.removeCallbacks(repeatStep);heldArrow.setAlpha(1f);heldArrow=null;
    }
    @Override protected void onPause(){stopRepeat();super.onPause();}
    private void arrow(LinearLayout line,String glyph,int dx,int dy){
        TextView v=label(glyph);v.setTextSize(20);
        if(dx<0)leftArrow=v;
        if(dx>0)rightArrow=v;
        v.setBackgroundColor(P5Theme.PAPER_WHITE);v.setTextColor(P5Theme.INK_BLACK);v.setRotation(-3f);
        v.setOnClickListener(b->{nudge(dx,dy);placeTools();});
        v.setOnTouchListener((b,e)->{
            switch(e.getActionMasked()){
                case MotionEvent.ACTION_DOWN:
                    stopRepeat();heldArrow=b;heldX=dx;heldY=dy;ticks=0;
                    b.setAlpha(.65f);b.postDelayed(repeatStep,320);break;
                case MotionEvent.ACTION_MOVE:
                    if(heldArrow==b&&(e.getX()<0||e.getY()<0||e.getX()>b.getWidth()||e.getY()>b.getHeight()))stopRepeat();
                    break;
                case MotionEvent.ACTION_UP:
                    if(heldArrow==b){
                        boolean click=ticks==0;stopRepeat();
                        if(click)b.performClick();else placeTools();
                    }
                    break;
                case MotionEvent.ACTION_CANCEL:if(heldArrow==b)stopRepeat();break;
            }
            return true;
        });
        LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(dp(34),dp(34));
        lp.setMargins(dp(2),dp(2),dp(2),dp(2));line.addView(v,lp);
    }
    private void refreshSelected(){
        stopRepeat();anchor=null;
        selectedTools.removeAllViews();selectedTools.setVisibility(View.GONE);
        if(toolsCollapsed)return;
        TouchDeck.Key k=selected==GEAR?gear:selected>=0&&selected<deck.keys.size()?deck.keys.get(selected):null;
        if(selectedGroup>0)for(TouchDeck.Key member:deck.keys)if(member.group==selectedGroup){k=member;break;}
        if(k==null)return;
        LinearLayout col=new LinearLayout(this);col.setOrientation(LinearLayout.VERTICAL);
        LinearLayout header=row();
        String name=k==gear?tr("设置","Ajustes","Settings"):selectedGroup>0?tr("整组调整","Grupo","Group")+"  /  "+(k.source==4?(selectedGroup==1?"WASD":"IJKL"):selectedGroup==1?sourceName(k.source):tr("方向键","Cruceta","D-pad")):sourceName(k.source)+"  /  "+(k.source<4&&k.code==14?tr("移动摇杆","Palanca","Stick"):k.label());
        TextView title=label(name);title.setBackgroundColor(P5Theme.P5_RED);
        header.addView(title,new LinearLayout.LayoutParams(0,dp(28),1));
        if(k!=gear&&selectedGroup==0&&(k.source==4||k.code!=14))add(header,tr("删除","Borrar","Delete"),this::deleteKey,false);
        col.addView(header,dp(223),dp(36));
        anchor=k;
        slider(col,SIZE,tr("大小","Tamaño","Size"),225);
        slider(col,ALPHA,tr("透明度","Opacidad","Opacity"),100);
        slider(col,AXIS_X,"X",canvas.getWidth());
        slider(col,AXIS_Y,"Y",canvas.getHeight());
        syncBars();
        selectedTools.addView(col);
        LinearLayout pad=new LinearLayout(this);pad.setOrientation(LinearLayout.VERTICAL);
        pad.setGravity(Gravity.CENTER);pad.setPadding(dp(7),0,0,0);
        LinearLayout up=row(),mid=row(),down=row();
        up.setGravity(Gravity.CENTER);down.setGravity(Gravity.CENTER);
        arrow(up,"↑",0,-1);arrow(mid,"←",-1,0);modeLabel=label("");modeLabel.setTextSize(11);
        mid.addView(modeLabel,dp(42),dp(30));
        arrow(mid,"→",1,0);arrow(down,"↓",0,1);
        pad.addView(up);pad.addView(mid);pad.addView(down);
        setMode(MOVE);
        selectedTools.addView(pad,new LinearLayout.LayoutParams(-2,dp(156)));
        selectedTools.setVisibility(View.VISIBLE);placeTools();
    }
    private void change(){selectedGroup=0;dirty=true;canvas.invalidate();refreshSelected();}
    private void nudge(int dx,int dy){
        if(canvas.getWidth()==0||anchor==null)return;
        if(dx!=0&&fineMode!=MOVE){
            android.widget.SeekBar bar=bars[fineMode];
            int n=Math.max(0,Math.min(bar.getMax(),bar.getProgress()+dx));
            if(n!=bar.getProgress())applyLevel(fineMode,n);
            return;
        }
        if(fineMode!=MOVE)setMode(MOVE);
        float x=dx/(float)canvas.getWidth(),y=dy/(float)canvas.getHeight();
        if(selectedGroup>0)moveTogether(selectedGroup,x,y);else moveKey(keyAt(selected),x,y);
        dirty=true;canvas.invalidate();syncBars();
    }
    private void deleteKey(){int controls=0;for(TouchDeck.Key k:deck.keys)if(k.source==4||k.code!=14)controls++;if(controls<=1||deck.keys.get(selected).source<4&&deck.keys.get(selected).code==14){toast(tr("至少保留一个按键","Debe quedar una tecla","Keep one non-stick key"));return;}deck.keys.remove(selected);selected=-1;change();}

    private void chooseDeck() {
        Map<String,String> c = Launcher.readConfig(configFile());
        List<String> ids = TouchDeck.ids(c);
        String[] labels = new String[ids.size()+1];
        for (int i=0;i<ids.size();i++) {
            String id=ids.get(i);
            String name=TouchDeck.load(c,id).name;
            if ("keyboard".equals(id)) name=tr("键盘","Teclado","Keyboard");
            labels[i]=(id.equals(deck.id) ? "✓  " : "")+name;
        }
        labels[ids.size()]=tr("自定义…","Personalizar…","Custom…");
        new DeckPanel.Builder(this).setTitle(tr("布局预设","Diseño","Layout presets"))
                .setItems(labels,(d,n)->{
                    if (n==ids.size()) { duplicate(); return; }
                    if (ids.get(n).equals(deck.id)) return;
                    confirmDiscard(()->{
                        deck=TouchDeck.load(c,ids.get(n)); gear=gear(this,deck.id);
                        selected=-1;
                        pendingDelete=null;
                        dirty=false;
                        updateUi();
                    });
                }).show();
    }
    private void confirmDiscard(Runnable yes){if(!dirty){yes.run();return;}new DeckPanel.Builder(this).setMessage(tr("放弃未保存的更改？","¿Descartar cambios?","Discard unsaved changes?")).setNegativeButton(tr("继续编辑","Seguir","Keep editing"),null).setPositiveButton(tr("放弃","Descartar","Discard"),(d,w)->yes.run()).show();}
    private void updateUi() {
        toolsCollapsed=false;
        buildToolsReset();
        canvas.globalOpacity = opacity;
        canvas.invalidate();
    }
    private void buildToolsReset(){selectedGroup=0;root.removeView(tool);root.removeView(selectedTools);buildTools();}
    private void more(){String[] items=deck.custom()?new String[]{tr("另存为自定义","Guardar copia","Save as custom"),tr("重命名","Renombrar","Rename"),tr("删除自定义","Eliminar","Delete custom"),tr("导入","Importar","Import"),tr("导出","Exportar","Export")}:
            new String[]{tr("另存为自定义","Guardar copia","Save as custom"),tr("导入","Importar","Import"),tr("导出","Exportar","Export")};new DeckPanel.Builder(this).setTitle(tr("配置导入或导出","Configuración","Layout files")).setItems(items,(d,n)->{if(deck.custom()){if(n==0)duplicate();else if(n==1)rename();else if(n==2)deleteDeck();else if(n==3)openImport();else export();}else{if(n==0)duplicate();else if(n==1)openImport();else export();}}).show();}
    private void duplicate(){nameDialog(tr("自定义名称","Nombre","Custom name"),name->{TouchDeck next=TouchDeck.parse(deck.id,deck.name,deck.pack());next.duplicate(name);next.keys=new ArrayList<>(deck.keys);deck=next;selected=-1;dirty=true;updateUi();});}
    private void rename(){nameDialog(tr("重命名","Renombrar","Rename"),name->{deck.name=name;dirty=true;updateUi();});}
    private void nameDialog(String title,java.util.function.Consumer<String> done){EditText input=new EditText(this);input.setSingleLine(true);input.setHint(tr("1–30个字符","1–30 caracteres","1–30 characters"));new DeckPanel.Builder(this).setTitle(title).setView(input).setNegativeButton(tr("取消","Cancelar","Cancel"),null).setPositiveButton(tr("确定","Aceptar","OK"),(d,w)->{try{done.accept(TouchDeck.validateName(input.getText().toString()));}catch(Exception e){toast(tr("名称无效","Nombre no válido","Invalid name"));}}).show();}
    private void deleteDeck(){new DeckPanel.Builder(this).setMessage(tr("删除这个自定义布局？","¿Eliminar este diseño?","Delete this custom layout?")).setNegativeButton(tr("取消","Cancelar","Cancel"),null).setPositiveButton(tr("删除","Eliminar","Delete"),(d,w)->{Map<String,String> c=Launcher.readConfig(configFile());c.remove("NX_DECK_NAME_"+deck.id);c.remove("NX_TOUCH_LAYOUT_"+deck.id);pendingDelete=deck.id;deck=TouchDeck.load(c,"switch");selected=-1;dirty=true;updateUi();}).show();}
    private void confirmReset(){new DeckPanel.Builder(this).setMessage(tr("恢复此布局的原始位置？","¿Restaurar posiciones?","Restore preset positions?")).setNegativeButton(tr("取消","Cancelar","Cancel"),null).setPositiveButton(tr("重置","Restablecer","Reset"),(d,w)->{gear=new TouchDeck.Key(0,0,.5f,.112f,.051f,100,0);deck.reset("1".equals(Launcher.readConfig(configFile()).get("NX_TOUCH_MIRROR")));dirty=true;selected=-1;updateUi();}).show();}
    private void chooseSource(){String[] source={"Switch","Xbox","PS4","PS5",tr("键盘","Teclado","Keyboard")};new DeckPanel.Builder(this).setTitle(tr("选择设备","Elige dispositivo","Choose device")).setItems(source,(d,n)->showKeys(n)).show();}
    private void showKeys(int src){
        String[] names=src==4?TouchDeck.KEYS:PadStyle.NAMES;
        ScrollView scroll=new ScrollView(this); LinearLayout grid=new LinearLayout(this); grid.setOrientation(LinearLayout.VERTICAL); scroll.addView(grid);
        DeckPanel dialog=new DeckPanel.Builder(this).setTitle(sourceName(src)+" · "+tr("更多按键","Más teclas","More keys")).setView(scroll).setNegativeButton(tr("关闭","Cerrar","Close"),null).create();
        int columns=src==4?7:4;
        for(int base=0;base<names.length;base+=columns){
            LinearLayout line=row();
            for(int j=base;j<Math.min(names.length,base+columns);j++){
                final int code=j;
                if(src<4&&code==14)continue;
                FrameLayout cell=new FrameLayout(this);
                cell.setBackgroundColor(Color.rgb(25,29,37));
                KeyCell label=new KeyCell(this,new TouchDeck.Key(src,code,.5f,.5f,.18f,100,0));
                cell.addView(label,new FrameLayout.LayoutParams(-1,-1));
                cell.setOnClickListener(v->{addKey(src,code);dialog.dismiss();});
                LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(0,dp(50),1);
                lp.setMargins(dp(2),dp(2),dp(2),dp(2));line.addView(cell,lp);
            }
            grid.addView(line,new LinearLayout.LayoutParams(-1,dp(54)));
        }
        dialog.show();
    }
    private boolean defaultKeyboard(String s){for(String x:PadStyle.KEYBOARD)if(x.equals(s))return true;return false;}
    private String sourceName(int n){return PadStyle.LABELS[n];}
    private void addKey(int source,int code){if(deck.keys.size()>=128){toast(tr("最多128个按键","Máximo 128 teclas","128 key limit"));return;}TouchDeck.Key k=new TouchDeck.Key(source,code,.5f,.5f,.05f,100,0);float best=Float.MAX_VALUE;for(int y=1;y<8;y++)for(int x=1;x<16;x++){float px=x/16f,py=y/8f,dist=0;for(TouchDeck.Key old:deck.keys){float dx=(px-old.x)*canvas.getWidth(),dy=(py-old.y)*canvas.getHeight();dist+=1f/(1+dx*dx+dy*dy);}if(dist<best){best=dist;k.x=px;k.y=py;}}deck.keys.add(k);selected=deck.keys.size()-1;change();}
    private void export(){Intent i=new Intent(Intent.ACTION_CREATE_DOCUMENT);i.addCategory(Intent.CATEGORY_OPENABLE);i.setType("application/json");i.putExtra(Intent.EXTRA_TITLE,deck.name+".json");startActivityForResult(i,CREATE);}
    private void openImport(){Intent i=new Intent(Intent.ACTION_OPEN_DOCUMENT);i.addCategory(Intent.CATEGORY_OPENABLE);i.setType("application/json");startActivityForResult(i,OPEN);}
    @Override protected void onActivityResult(int requestCode,int resultCode,Intent data){super.onActivityResult(requestCode,resultCode,data);if(resultCode!=RESULT_OK||data==null||data.getData()==null)return;Uri uri=data.getData();try{if(requestCode==CREATE){JSONObject o=new JSONObject();o.put("format","p5r-layout");o.put("version",1);o.put("name",deck.name);o.put("layout",deck.pack());byte[] bytes=o.toString().getBytes(StandardCharsets.UTF_8);if(bytes.length>65536)throw new IllegalArgumentException();try(OutputStream out=getContentResolver().openOutputStream(uri)){out.write(bytes);}return;}if(requestCode==OPEN){byte[] bytes=readLimited(uri);JSONObject o=new JSONObject(new String(bytes,StandardCharsets.UTF_8));if(o.length()!=4||!"p5r-layout".equals(o.getString("format"))||o.getInt("version")!=1)throw new IllegalArgumentException();String name=TouchDeck.validateName(o.getString("name"));pendingImport=TouchDeck.parse("switch",name,o.getString("layout"));PreviewView preview = new PreviewView(this, pendingImport);
                new DeckPanel.Builder(this).setTitle(name).setView(preview)
                        .setNegativeButton(tr("取消","Cancelar","Cancel"),null)
                        .setPositiveButton(tr("保存副本","Guardar copia","Save copy"),(d,w)->{
                            pendingImport.duplicate(pendingImport.name);
                            deck=pendingImport; selected=-1; dirty=true; pendingDelete=null; updateUi();
                        }).show();}}catch(Exception e){toast(tr("布局文件无效","Archivo de diseño no válido","Invalid layout file"));}}
    private byte[] readLimited(Uri uri)throws Exception{try(InputStream in=getContentResolver().openInputStream(uri);ByteArrayOutputStream out=new ByteArrayOutputStream()){byte[] b=new byte[4096];int n;while((n=in.read(b))>0){if(out.size()+n>65536)throw new IllegalArgumentException();out.write(b,0,n);}return out.toByteArray();}}
    @Override protected void onSaveInstanceState(Bundle out){super.onSaveInstanceState(out);out.putFloatArray("gear",new float[]{gear.x,gear.y,gear.r,gear.alpha});out.putFloat("tx",toolX);out.putFloat("ty",toolY);out.putInt("group",selectedGroup);out.putString("deck",deck.pack());out.putString("id",deck.id);out.putString("name",deck.name);out.putInt("selected",selected);out.putBoolean("dirty",dirty);out.putString("deleted",pendingDelete);}
    private void save(){Map<String,String> c=Launcher.readConfig(configFile());deck.save(c);if(pendingDelete!=null){c.remove("NX_DECK_NAME_"+pendingDelete);c.remove("NX_TOUCH_LAYOUT_"+pendingDelete);}if(Launcher.writeConfig(configFile(),c)){saveGear();dirty=false;pendingDelete=null;toast(tr("布局已保存","Diseño guardado","Layout saved"));finish();}else toast(tr("无法保存配置","No se pudo guardar","Could not save"));}
    private void cancel(){if(dirty)new DeckPanel.Builder(this).setMessage(tr("放弃更改？","¿Descartar cambios?","Discard changes?")).setNegativeButton(tr("继续编辑","Seguir","Keep editing"),null).setPositiveButton(tr("放弃","Descartar","Discard"),(d,w)->finish()).show();else finish();}
    private void toast(String s){Toast.makeText(this,s,Toast.LENGTH_SHORT).show();}
    private float radiusPx(TouchDeck.Key k){return k.r*canvas.getHeight()*sizeScale;}
    private float halfWidthNorm(TouchDeck.Key k){return (k.source==4&&k.label().equals("Space")?2.5f:1f)*k.r*sizeScale*canvas.getHeight()/Math.max(1,canvas.getWidth());}
    private void moveKey(TouchDeck.Key k,float dx,float dy){float half=halfWidthNorm(k),ry=k.r*sizeScale;k.x=Math.max(half,Math.min(1-half,k.x+dx));k.y=Math.max(ry,Math.min(1-ry,k.y+dy));}

    private final class PreviewView extends View {
        private final TouchDeck preview;
        private final Paint grid = new Paint(Paint.ANTI_ALIAS_FLAG);
        PreviewView(Context context, TouchDeck preview) { super(context); this.preview = preview; }
        @Override protected void onMeasure(int ws,int hs) { setMeasuredDimension(MeasureSpec.getSize(ws),dp(180)); }
        @Override protected void onDraw(Canvas c) {
            c.drawColor(P5Theme.INK_BLACK);
            grid.setColor(0x24ffffff); c.drawLine(getWidth()/2f,0,getWidth()/2f,getHeight(),grid);
            for(TouchDeck.Key key:preview.keys) art.draw(c,key,key.x*getWidth(),key.y*getHeight(),key.r*getHeight()*sizeScale,opacity,false);
        }
    }

    private final class KeyCell extends View {
        private final TouchDeck.Key key;
        KeyCell(Context context, TouchDeck.Key key) { super(context); this.key = key; }
        @Override protected void onDraw(Canvas c) {
            float w=getWidth(), h=getHeight();
            float r = Math.min(h * .26f, w * (key.source == 4 && key.label().equals("Space") ? .18f : .42f));
            art.draw(c, key, getWidth() * .5f, getHeight() * .38f, r, 85, false);
            Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
            text.setColor(Color.WHITE); text.setTextSize(dp(10)); text.setTextAlign(Paint.Align.CENTER);
            String label = key.label();
            c.drawText(label, w * .5f, h - dp(3), text);
        }
    }

    private void moveTogether(int drag,float dx,float dy){float minX=-1,minY=-1,maxX=1,maxY=1;for(TouchDeck.Key k:deck.keys)if(k.group==drag){float half=halfWidthNorm(k),ry=k.r*sizeScale;minX=Math.max(minX,half-k.x);maxX=Math.min(maxX,1-half-k.x);minY=Math.max(minY,ry-k.y);maxY=Math.min(maxY,1-ry-k.y);}dx=Math.max(minX,Math.min(maxX,dx));dy=Math.max(minY,Math.min(maxY,dy));for(TouchDeck.Key k:deck.keys)if(k.group==drag){k.x+=dx;k.y+=dy;}}

    private StickEditor stickEditor;
    @Override public void onBackPressed(){
        if(stickEditor!=null)stickEditor.close();else cancel();
    }
    private void openStick(){
        stickEditor=new StickEditor();
        root.addView(stickEditor,new FrameLayout.LayoutParams(-1,-1));
    }
    private final class StickEditor extends FrameLayout {
        final Paint pen=new Paint(Paint.ANTI_ALIAS_FLAG);
        final RectF rect=new RectF();
        final int[] z=deck.zone==null?new int[]{0,0,350,1000,0,0,120}:deck.zone.clone();
        final LinearLayout panel=new P5Views.DialogFrameLayout(ControlsEditor.this);
        TouchDeck.Key key;
        float radius;
        int[] start;
        int edges;
        float downX,downY;
        StickEditor(){
            super(ControlsEditor.this);
            for(TouchDeck.Key k:deck.keys)if(k.source<4&&k.code==14)key=k;
            radius=key==null?.12f:key.r;
            setElevation(dp(18));setBackgroundColor(P5Theme.INK_BLACK);
            setWillNotDraw(false);setClickable(true);
            panel.setOrientation(LinearLayout.VERTICAL);
            panel.setPadding(dp(10),dp(8),dp(10),dp(8));
            panel.setClickable(true);
            TextView title=label(tr("⠿  移动轮盘","⠿  Palanca","⠿  Movement stick"));
            title.setBackgroundColor(P5Theme.P5_RED);
            panel.addView(title,-1,dp(32));
            title.setOnTouchListener(new View.OnTouchListener(){
                float x,y;
                public boolean onTouch(View v,MotionEvent e){
                    if(e.getActionMasked()==0){x=e.getRawX()-panel.getX();y=e.getRawY()-panel.getY();}
                    if(e.getActionMasked()==2){
                        panel.setX(Math.max(0,Math.min(getWidth()-panel.getWidth(),e.getRawX()-x)));
                        panel.setY(Math.max(0,Math.min(getHeight()-panel.getHeight(),e.getRawY()-y)));
                    }
                    return true;
                }
            });
            panel.addView(label(tr("拖框移动 · 拖边角缩放","Arrastra el área o sus bordes","Drag area to move · edges to resize")),-1,dp(28));
            choices(4,tr("浮动","Flotante","Floating"),tr("固定","Fija","Fixed"));
            choices(5,tr("常驻","Siempre","Always"),tr("操作时","Al usar","In use"),tr("隐藏","Oculta","Hidden"));
            scale(true,tr("大小","Radio","Size"),Math.round(radius*1000),15);
            scale(false,tr("推满行程","Recorrido","Travel"),z[6],50);
            LinearLayout actions=row();
            add(actions,tr("取消","Cancelar","Cancel"),this::close,false);
            add(actions,tr("完成","Listo","Done"),this::apply,true);
            actions.setGravity(Gravity.CENTER);
            panel.addView(actions,-1,dp(38));
            FrameLayout.LayoutParams lp=new FrameLayout.LayoutParams(dp(254),-2,Gravity.TOP|Gravity.RIGHT);
            lp.setMargins(0,dp(8),dp(12),0);
            addView(panel,lp);
        }
        void close(){
            root.removeView(this);stickEditor=null;
        }
        void apply(){
            if(key==null){
                if(deck.keys.size()>=128){toast(tr("按键已满","Sin espacio","Layout full"));return;}
                key=new TouchDeck.Key(1,14,.15f,.72f,radius,100,0);
                deck.keys.add(key);
            }
            key.r=radius;deck.zone=z;
            dirty=true;close();refreshSelected();canvas.invalidate();
        }
        void choices(int slot,String... names){
            LinearLayout line=row();
            for(int i=0;i<names.length;i++){
                final int index=i;
                TextView v=label(names[i]);
                v.setBackgroundColor(i==z[slot]?P5Theme.P5_RED:Color.TRANSPARENT);
                v.setOnClickListener(b->{
                    line.getChildAt(z[slot]).setBackgroundColor(Color.TRANSPARENT);
                    z[slot]=index;b.setBackgroundColor(P5Theme.P5_RED);invalidate();
                });
                line.addView(v,new LinearLayout.LayoutParams(0,dp(31),1));
            }
            panel.addView(line,-1,dp(35));
        }
        void scale(boolean size,String name,int value,int min){
            LinearLayout line=row();
            TextView caption=label(name+" "+value/10f+"%");
            line.addView(caption,dp(112),dp(32));
            android.widget.SeekBar bar=new android.widget.SeekBar(getContext());
            bar.setContentDescription(name);bar.setMax(240-min);bar.setProgress(value-min);
            bar.setProgressTintList(android.content.res.ColorStateList.valueOf(P5Theme.P5_RED));
            bar.setThumbTintList(android.content.res.ColorStateList.valueOf(Color.WHITE));
            bar.setOnSeekBarChangeListener(new android.widget.SeekBar.OnSeekBarChangeListener(){
                public void onStartTrackingTouch(android.widget.SeekBar b){}
                public void onStopTrackingTouch(android.widget.SeekBar b){}
                public void onProgressChanged(android.widget.SeekBar b,int p,boolean user){
                    if(size)radius=(p+min)/1000f;else z[6]=p+min;
                    caption.setText(name+" "+(p+min)/10f+"%");invalidate();
                }
            });
            line.addView(bar,new LinearLayout.LayoutParams(0,dp(34),1));
            panel.addView(line,-1,dp(34));
        }
        @Override protected void onDraw(Canvas c){
            int w=getWidth(),h=getHeight();
            rect.set(z[0]*w/1000f,z[1]*h/1000f,z[2]*w/1000f,z[3]*h/1000f);
            for(TouchDeck.Key k:deck.keys)if(k!=key)
                art.draw(c,k,k.x*w,k.y*h,radiusPx(k),canvas.globalOpacity,false);
            pen.setStyle(Paint.Style.FILL);pen.setColor(0x33ff1536);c.drawRect(rect,pen);
            pen.setStyle(Paint.Style.STROKE);pen.setStrokeWidth(dp(4));pen.setColor(P5Theme.P5_RED);
            c.drawRect(rect,pen);
            float x=(key==null?.15f:key.x)*w,y=(key==null?.72f:key.y)*h;
            pen.setColor(Color.WHITE);pen.setStrokeWidth(dp(1));
            c.drawCircle(x,y,radius*h*sizeScale,pen);
            pen.setStyle(Paint.Style.FILL);pen.setColor(0x66ffffff);
            c.drawCircle(x,y,radius*h*sizeScale*.46f,pen);
            for(int i=0;i<3;i++)for(int m=0;m<3;m++){
                if(i==1&&m==1)continue;
                float px=rect.left+rect.width()*i/2,py=rect.top+rect.height()*m/2;
                px=Math.max(dp(6),Math.min(w-dp(6),px));py=Math.max(dp(6),Math.min(h-dp(6),py));
                pen.setColor(P5Theme.P5_RED);c.drawCircle(px,py,dp(7),pen);
                pen.setColor(Color.WHITE);c.drawCircle(px,py,dp(4),pen);
            }
        }
        @Override public boolean onTouchEvent(MotionEvent e){
            float x=e.getX(),y=e.getY();
            switch(e.getActionMasked()){
                case MotionEvent.ACTION_DOWN:
                    downX=x;downY=y;edges=0;start=null;
                    int pad=dp(16);
                    if(x<rect.left-pad||x>rect.right+pad||y<rect.top-pad||y>rect.bottom+pad)return true;
                    start=z.clone();
                    if(Math.abs(x-rect.left)<=pad)edges|=1;
                    else if(Math.abs(x-rect.right)<=pad)edges|=2;
                    if(Math.abs(y-rect.top)<=pad)edges|=4;
                    else if(Math.abs(y-rect.bottom)<=pad)edges|=8;
                    break;
                case MotionEvent.ACTION_MOVE:
                case MotionEvent.ACTION_UP:
                    if(start==null)break;
                    int dx=Math.round((x-downX)*1000/getWidth()),dy=Math.round((y-downY)*1000/getHeight());
                    if(edges==0){
                        dx=Math.max(-start[0],Math.min(1000-start[2],dx));
                        dy=Math.max(-start[1],Math.min(1000-start[3],dy));
                        z[0]=start[0]+dx;z[2]=start[2]+dx;
                        z[1]=start[1]+dy;z[3]=start[3]+dy;
                    }
                    if((edges&1)!=0)z[0]=Math.max(0,Math.min(start[2]-100,start[0]+dx));
                    if((edges&2)!=0)z[2]=Math.min(1000,Math.max(start[0]+100,start[2]+dx));
                    if((edges&4)!=0)z[1]=Math.max(0,Math.min(start[3]-150,start[1]+dy));
                    if((edges&8)!=0)z[3]=Math.min(1000,Math.max(start[1]+150,start[3]+dy));
                    invalidate();break;
                case MotionEvent.ACTION_POINTER_UP:
                case MotionEvent.ACTION_CANCEL:start=null;break;
            }
            return true;
        }
    }

    private final class EditorView extends View {
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        private int drag = -1;
        private boolean groupDrag;
        private float lastX, lastY;
        int globalOpacity = 85;

        private android.graphics.Bitmap icon;
        EditorView(Context c) {
            super(c);
            try(java.io.InputStream in=c.getAssets().open("controls/settings.png")){
                android.graphics.BitmapFactory.Options opts=new android.graphics.BitmapFactory.Options();
                opts.inSampleSize=4;
                icon=android.graphics.BitmapFactory.decodeStream(in,null,opts);
            }catch(java.io.IOException ex){android.util.Log.e("P5R","Settings icon",ex);}
        }

        private float[] groupHandle(int group) {
            float sx=0, sy=0; int count=0;
            for (TouchDeck.Key k : deck.keys) if (k.group==group) { sx+=k.x; sy+=k.y; count++; }
            if (count < 2) return null;
            sx/=count; sy/=count;
            boolean blocked=false;
            for (TouchDeck.Key k : deck.keys) {
                float dx=(sx-k.x)*getWidth(), dy=(sy-k.y)*getHeight();
                float rx=radiusPx(k), half=halfWidthNorm(k)*getWidth();
                if (k.source==4 ? Math.abs(dx)<half+dp(12)&&Math.abs(dy)<rx+dp(12) : Math.hypot(dx,dy)<rx+dp(12)) { blocked=true; break; }
            }
            if (blocked) {
                float best=Float.MAX_VALUE, bx=sx, by=sy;
                for(int yy=1;yy<10;yy++) for(int xx=1;xx<20;xx++) {
                    float x=xx/20f,y=yy/10f, score=(x-sx)*(x-sx)+(y-sy)*(y-sy); boolean free=true;
                    for(TouchDeck.Key k:deck.keys){float dx=(x-k.x)*getWidth(),dy=(y-k.y)*getHeight(),r=radiusPx(k);if(k.source==4?Math.abs(dx)<halfWidthNorm(k)*getWidth()+dp(12)&&Math.abs(dy)<r+dp(12):Math.hypot(dx,dy)<r+dp(12)){free=false;break;}}
                    if(free&&score<best){best=score;bx=x;by=y;}
                }
                sx=bx;sy=by;
            }
            return new float[]{sx,sy};
        }

        @Override protected void onDraw(Canvas c) {
            super.onDraw(c); float w=getWidth(),h=getHeight();
            p.setColor(0x20ffffff);p.setStrokeWidth(dp(1));
            for(int x=0;x<w;x+=dp(64))c.drawLine(x,0,x,h,p);
            for(int y=0;y<h;y+=dp(64))c.drawLine(0,y,w,y,p);
            p.setColor(0x3affffff);c.drawLine(w/2,0,w/2,h,p);c.drawLine(0,h/2,w,h/2,p);
            for(int g=1;g<=2;g++){float[] hnd=groupHandle(g);if(hnd==null)continue;p.setColor(0x66ffffff);p.setStrokeWidth(dp(1));for(TouchDeck.Key k:deck.keys)if(k.group==g)c.drawLine(hnd[0]*w,hnd[1]*h,k.x*w,k.y*h,p);if(selectedGroup==g){p.setColor(Color.WHITE);c.drawCircle(hnd[0]*w,hnd[1]*h,dp(14),p);p.setColor(Color.BLACK);c.drawCircle(hnd[0]*w,hnd[1]*h,dp(12),p);}p.setColor(P5Theme.P5_RED);c.drawCircle(hnd[0]*w,hnd[1]*h,dp(9),p);p.setColor(Color.WHITE);c.drawLine(hnd[0]*w-dp(5),hnd[1]*h,hnd[0]*w+dp(5),hnd[1]*h,p);c.drawLine(hnd[0]*w,hnd[1]*h-dp(5),hnd[0]*w,hnd[1]*h+dp(5),p);}
            for(int i=0;i<deck.keys.size();i++){TouchDeck.Key k=deck.keys.get(i);art.draw(c,k,k.x*w,k.y*h,radiusPx(k),globalOpacity,i==selected||selectedGroup>0&&k.group==selectedGroup);}
            float gx=gear.x*w,gy=gear.y*h,gr=radiusPx(gear);
            p.setStyle(Paint.Style.FILL);
            if(selected==GEAR){p.setColor(P5Theme.P5_RED);c.drawCircle(gx,gy,gr,p);}
            p.setAlpha(Math.max(55,gear.alpha*255/100));
            p.setFilterBitmap(true);
            if(icon!=null)c.drawBitmap(icon,null,new RectF(gx-gr,gy-gr,gx+gr,gy+gr),p);
            p.setAlpha(255);
        }

        @Override public boolean onTouchEvent(MotionEvent e) {
            float x=e.getX(), y=e.getY(), w=getWidth(), h=getHeight();
            if(e.getActionMasked()==MotionEvent.ACTION_DOWN){
                drag=-1;groupDrag=false;float best=Float.MAX_VALUE;
                for(int g=1;g<=2;g++){float[] hnd=groupHandle(g);if(hnd!=null&&Math.hypot(x-hnd[0]*w,y-hnd[1]*h)<dp(17)){drag=g;groupDrag=true;break;}}
                if(!groupDrag)for(int i=0;i<deck.keys.size();i++){
                    TouchDeck.Key k=deck.keys.get(i);float r=radiusPx(k),half=halfWidthNorm(k)*w;
                    float d=k.source==4?Math.max(Math.abs(x-k.x*w)/half,Math.abs(y-k.y*h)/r):(float)(Math.hypot(x-k.x*w,y-k.y*h)/r);
                    if(d<1.15f&&d<best){best=d;drag=i;}
                }
                if(Math.hypot(x-gear.x*w,y-gear.y*h)<radiusPx(gear)){drag=GEAR;groupDrag=false;}
                selectedGroup=groupDrag?drag:0;
                selected=groupDrag?-1:drag;
                refreshSelected();
                lastX=x;lastY=y;invalidate();return true;
            }
            if(e.getActionMasked()==MotionEvent.ACTION_MOVE&&drag>=0){
                float dx=(x-lastX)/w,dy=(y-lastY)/h;
                if(groupDrag)moveTogether(drag,dx,dy);
                else moveKey(keyAt(drag),dx,dy);
                lastX=x;lastY=y;dirty=true;syncBars();invalidate();return true;
            }
            if(e.getActionMasked()==MotionEvent.ACTION_UP||e.getActionMasked()==MotionEvent.ACTION_CANCEL){drag=-1;groupDrag=false;placeTools();return true;}
            return true;
        }
    }

}
