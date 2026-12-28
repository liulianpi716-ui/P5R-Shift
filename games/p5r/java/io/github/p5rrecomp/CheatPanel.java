package io.github.p5rrecomp;

import android.app.AlertDialog;
import android.graphics.Color;
import android.graphics.Canvas;
import android.graphics.Path;
import android.graphics.Paint;
import android.text.Editable;
import android.text.TextWatcher;
import android.view.Gravity;
import android.view.View;
import android.widget.*;
import org.json.JSONArray;
import java.io.*;
import java.util.*;

// Only the data compiled for this build is exposed. No scripts or arbitrary addresses.
final class CheatPanel {
    private final PauseActivity a;
    private static native byte[] field(int id, byte[] before, byte[] next);
    private static native double effect(int id, double enable);
    static boolean stopEffects() {
        boolean ok = true;
        for (int id=0;id<FEATURES.length;id++) ok &= effect(id,0)==0;
        return ok;
    }

    private JSONArray load(String name) {
        try (InputStream in = a.getAssets().open("ct45/" + name + ".json");
             ByteArrayOutputStream out = new ByteArrayOutputStream()) {
            byte[] b = new byte[8192];
            for (int n; (n = in.read(b)) > 0;) out.write(b, 0, n);
            return new JSONArray(out.toString("UTF-8"));
        } catch (IOException | org.json.JSONException e) {
            a.runOnUiThread(()->message("无法读取此版本的作弊表"));
            return new JSONArray();
        }
    }

    private void message(String s) { Toast.makeText(a, s, Toast.LENGTH_LONG).show(); }

    private static final String[] TABS = {"日常","角色","战斗","道具","名册","我的殿堂","功能"};
    private static final String[] FEATURES = {"无限子弹","钓鱼浮标居中","无限 HP","无限 SP","物理技能不消耗 HP",
            "物品不减","无限经验","经验倍率","游戏速度","超级伤害 / 一击必杀","伤害倍率","防御倍率"};
    private static final int[][] GROUPS = {
        {0,1,2,3,4,5,8,16,17,6,7,23,25}, {10,11,12,9,14,24}, {13,20,22}, {15},
        {18,19,21}, {26,27,28,29,30,31,32}, {-3,-4,-1,-5,-6,-13,-7,-8,-9,-10,-11,-12,-2}
    };
    private static boolean multiplier(int id) { return id==7 || id==8 || id==10 || id==11; }
    private int tab;
    private final JSONArray groups;
    private static final class Node {
        final String name;
        final int group;
        final Map<String,Node> children = new LinkedHashMap<>();
        Node parent;
        int presetIndex = -1;
        boolean open;
        // Motion belongs to a node so recycling a row cannot carry its state to a sibling.
        float start, end=-1;
        long began;
        float progress() {
            if (start==end) return end;
            float left=Math.max(0f,1f-(android.os.SystemClock.uptimeMillis()-began)/160f);
            if(left==0) start=end;
            return end+(start-end)*left*left*left;
        }
        void aim(boolean active) {
            float next=active?1f:0f;
            if(end==next)return;
            start=end<0 || !android.animation.ValueAnimator.areAnimatorsEnabled() ? next : progress();
            end=next;
            began=android.os.SystemClock.uptimeMillis();
        }
        int depth;
        JSONArray row;
        Node(String name, int group) { this.name = name; this.group = group; }
    }

    CheatPanel(PauseActivity activity) {
        a = activity;
        groups = load("groups");
    }

    private Node branch(int group) {
        if (group == -13) {
            Node alert = new Node("警戒度",6);
            alert.row = load("6").optJSONArray(0);
            return alert;
        }
        if (group < 0) return new Node(FEATURES[-1-group],group);
        String title = groups.optJSONArray(group).optString(0);
        if (group==0) title="金钱";
        if (group==21) title="全人格面具登录名册";
        if (group==22) title="解析全部敌人资料";
        Node node = new Node(title.split("（仅")[0].replace("Risky Flags [for testing purposes]","测试事件"),group);
        if (groups.optJSONArray(group).optInt(1) == 1) node.row = load(""+group).optJSONArray(0);
        if (group==21) {
            for (String name : new String[]{"基础能力","基础能力＋力量委托技能"}) {
                Node child=new Node(name,group);
                child.presetIndex=node.children.size();
                child.row=node.row;
                node.children.put(name,child);
            }
        }
        return node;
    }

    private void expand(Node root) {
        if (!root.children.isEmpty()) return;
        JSONArray items = load(""+root.group);
        if (root.group==3) {
            for (int i:new int[]{0,9,19}) {
                Node part=new Node(i==0?"主角姓":i==9?"主角名":"怪盗团名称",3);
                part.row=items.optJSONArray(i);
                root.children.put(part.name,part);
            }
            return;
        }
        for (int i=0; i<items.length(); i++) {
            JSONArray row = items.optJSONArray(i);
            if (row.optString(5).equals("bytes") && row.optInt(6)<0) continue;
            String[] parts = row.optString(0).split(" › ");
            String last=parts[parts.length-1];
            if (last.equals("???") || last.contains("其他物品?")) continue;
            Node node = root;
            for (int j=1; j<parts.length; j++) {
                String key = parts[j];
                if (root.group==2) key=key.replace("游戏难度改为","");
                if (root.group==5) key=key.replace("将当前天气设置改写为","");
                if (root.group==14) key=key.replace("人格面具槽上限","")+" 槽";
                if (j == parts.length-1 && node.children.containsKey(key) && node.children.get(key).row != null)
                    key += " #"+(i+1);
                node = node.children.computeIfAbsent(key, name -> new Node(name,root.group));
            }
            if (node != root) node.row = row;
        }
    }

    private final List<Node> visible = new ArrayList<>();
    private final List<Node> roots = new ArrayList<>();
    private ListView list;
    private LinearLayout panel;
    private final Map<Node,String> captions = new HashMap<>();
    private int cursor;
    private static final int INK=0xff100e12, RED=0xffdb0024;

    private Line editing;
    private android.graphics.drawable.GradientDrawable frame(boolean active) {
        android.graphics.drawable.GradientDrawable box=new android.graphics.drawable.GradientDrawable();
        box.setColor(Color.WHITE);
        box.setStroke(a.dp(active?2:1),active?RED:INK);
        return box;
    }

    private final class Line extends LinearLayout {
        final TextView name=a.text("",INK,19,true);
        final TextView times=a.text(" ×",INK,19,true);
        final TextView number=a.text("",INK,19,true);
        final Paint pen=new Paint(Paint.ANTI_ALIAS_FLAG);
        final Path shape=new Path();
        EditText input;
        Node node;
        boolean parent, toggle, focused;
        Line() {
            super(a);
            setGravity(Gravity.CENTER_VERTICAL);
            setWillNotDraw(false);
            name.setSingleLine();
            name.setEllipsize(android.text.TextUtils.TruncateAt.END);
            number.setGravity(Gravity.END|Gravity.CENTER_VERTICAL);
            number.setSingleLine();
            addView(name,new LinearLayout.LayoutParams(0,-2,1));
            addView(number,-2,-1);
            addView(times,-2,-2);
            setLayoutParams(new AbsListView.LayoutParams(-1,a.dp(47)));
        }
        void bind(Node n,int position) {
            if (editing==this && node!=n) closeEditor();
            node=n;
            parent=n.group>=0 && (n.row==null || !n.children.isEmpty());
            String val=parent ? "" : captions.computeIfAbsent(n,CheatPanel.this::value);
            toggle=(n.group<0 && !multiplier(-1-n.group)) || (!parent && n.row!=null && n.row.optInt(4)==1);
            focused=a.controllerMode() ? cursor==position : n==located;
            n.aim(parent ? n.open : toggle && "开".equals(val));
            setPadding(a.dp(34+Math.min(n.depth,5)*23),0,a.dp(17),0);
            name.setText(n.name);
            name.setTextColor(INK);
            name.setTypeface(android.graphics.Typeface.DEFAULT,parent || n.depth==0 ? 1 : 0);
            boolean numeric=!parent && !toggle && n.row!=null && n.presetIndex<0 &&
                    (n.group==3 || !"bytes".equals(n.row.optString(5))) && !"—".equals(val);
            boolean factor=n.group<0 && multiplier(-1-n.group) && !"—".equals(val);
            times.setVisibility(factor ? View.VISIBLE : View.GONE);
            numeric |= factor;
            number.setBackground(numeric?frame(false):null);
            number.setGravity(numeric?Gravity.CENTER:Gravity.END|Gravity.CENTER_VERTICAL);
            number.setLayoutParams(new LinearLayout.LayoutParams(numeric?a.dp(162):-2,numeric?a.dp(36):-1));
            number.setText(toggle ? "" : factor ? val.substring(0,val.length()-1) : val);
            number.setTextColor(INK);
            number.setTypeface(android.graphics.Typeface.DEFAULT_BOLD,android.graphics.Typeface.BOLD_ITALIC);
            setContentDescription(n.name+" "+(parent ? n.open?"收起":"展开" : val));
            invalidate();
        }
        private void quad(Canvas c,int color,float l,float t,float r,float b,float skew) {
            P5Theme.setSlantedQuad(shape,l,t,r,b,skew,skew);
            pen.setColor(color);
            c.drawPath(shape,pen);
        }
        @Override protected void onDraw(Canvas c) {
            if(node==null)return;
            float y=getHeight()*.5f, w=getWidth(), x=getPaddingLeft()-a.dp(18);
            float f=node.progress();
            if(focused) quad(c,0xffffdf34,0,0,w,getHeight(),a.dp(9));
            if(parent) {
                if(node.open) quad(c,INK,getPaddingLeft(),getHeight()-a.dp(4),getPaddingLeft()+name.getPaint().measureText(node.name)+a.dp(9),getHeight()-a.dp(1),a.dp(4));
                c.save();
                c.translate(x,y);
                c.rotate(90*f);
                shape.reset();
                shape.moveTo(-a.dp(5),-a.dp(8));
                shape.lineTo(a.dp(8),0);
                shape.lineTo(-a.dp(5),a.dp(8));
                shape.close();
                pen.setColor(INK);
                c.drawPath(shape,pen);
                c.restore();
            }
            if(toggle) {
                float r=w-a.dp(11), l=r-a.dp(82), t=y-a.dp(14), b=y+a.dp(14);
                quad(c,INK,l,t,r,b,a.dp(9));
                if(f>0) quad(c,RED,l+a.dp(2),t+a.dp(2),r-a.dp(2),b-a.dp(2),a.dp(8));
                float tab=l+a.dp(5)+a.dp(42)*f;
                quad(c,Color.WHITE,tab,t+a.dp(3),tab+a.dp(30),b-a.dp(3),a.dp(7));
                pen.setColor(Color.WHITE);
                pen.setTextAlign(Paint.Align.CENTER);
                pen.setTextSize(a.dp(15));
                pen.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
                pen.setAlpha((int)(255*Math.abs(2*f-1)));
                c.drawText(f>.5f?"开":"关",f>.5f?l+a.dp(27):r-a.dp(27),y-(pen.ascent()+pen.descent())/2,pen);
                pen.setAlpha(255);
            }
            if (f!=node.end) postInvalidateOnAnimation();
        }
    }

    private final BaseAdapter adapter = new BaseAdapter() {
        public int getCount(){return visible.size();}
        public Node getItem(int pos){return visible.get(pos);}
        public long getItemId(int pos){return pos;}
        public View getView(int pos, View view, android.view.ViewGroup parent) {
            Line line = view instanceof Line ? (Line)view : new Line();
            line.bind(getItem(pos),pos);
            return line;
        }
    };

    private void append(Node n,int depth) {
        n.depth=depth;
        visible.add(n);
        if (n.open) for (Node child:n.children.values()) append(child,depth+1);
    }

    private void redraw() {
        int first = list.getFirstVisiblePosition();
        int top = list.getChildCount()==0 ? 0 : list.getChildAt(0).getTop();
        visible.clear();
        captions.clear();
        for (Node n:roots) append(n,0);
        adapter.notifyDataSetChanged();
        list.setSelectionFromTop(first,top);
    }

    private PlayerName codec;
    private String playerText(byte[] data) {
        if (codec==null) codec=new PlayerName(load("name_chs"));
        return data==null?null:codec.decode(data);
    }

    // Keep the cached display name in its original regional order and separator.
    private boolean saveName(int id,byte[] old,byte[] next) {
        if (id==26) return Arrays.equals(next,field(id,old,next));
        byte[] other=field(id==7?16:7,null,null), full=field(25,null,null);
        if (other==null || full==null) return false;
        byte[] replacement=null;
        for (boolean reverse:new boolean[]{false,true}) {
            for (boolean space:new boolean[]{true,false}) {
                byte[] before=PlayerName.join(reverse?other:old,reverse?old:other,space);
                if (Arrays.equals(before,full))
                    replacement=PlayerName.join(reverse?other:next,reverse?next:other,space);
            }
        }
        if (replacement==null && !Arrays.equals(full,new byte[33])) return false;
        if (!Arrays.equals(next,field(id,old,next))) return false;
        if (replacement!=null && !Arrays.equals(replacement,field(25,full,replacement))) {
            field(id,next,old);
            return false;
        }
        return true;
    }

    private static final class Hit {
        final int page;
        final Node node;
        final String path, key;
        Hit(int page,Node node,String path) {
            this.page=page;
            this.node=node;
            this.path=path;
            String aliases=node.group==3 && node.row==null ? " 主角姓名 修改名字" : "";
            key=node.name.toLowerCase(Locale.ROOT).replace(" ","")+aliases;
        }
    }
    private EditText query;
    private ArrayList<Hit> index;
    private final ArrayList<Hit> matches=new ArrayList<>();
    private boolean searching;
    private Node located;

    private void collect(List<Hit> out,int page,Node n,String path) {
        out.add(new Hit(page,n,path));
        for (Node child:n.children.values()) {
            child.parent=n;
            collect(out,page,child,path+" › "+n.name);
        }
    }

    private final BaseAdapter results=new BaseAdapter() {
        public int getCount(){return matches.size();}
        public Hit getItem(int i){return matches.get(i);}
        public long getItemId(int i){return i;}
        public View getView(int i,View view,android.view.ViewGroup parent) {
            LinearLayout row=(LinearLayout)view;
            if (row==null) {
                row=new LinearLayout(a);
                row.setOrientation(LinearLayout.VERTICAL);
                row.setPadding(a.dp(18),a.dp(5),a.dp(12),a.dp(5));
                row.addView(a.text("",INK,18,true));
                row.addView(a.text("",0xff5c4244,14,false));
            }
            Hit hit=getItem(i);
            ((TextView)row.getChildAt(0)).setText(hit.node.name);
            ((TextView)row.getChildAt(1)).setText(hit.path);
            row.setBackgroundColor(i==cursor && a.controllerMode()?0xffffdf34:Color.TRANSPARENT);
            return row;
        }
    };

    private void filter() {
        if (!searching) return;
        matches.clear();
        String q=query.getText().toString().trim().toLowerCase(Locale.ROOT).replace(" ","");
        if (index!=null && !q.isEmpty()) {
            for (Hit h:index) if (h.key.startsWith(q)) matches.add(h);
            for (Hit h:index) if (!h.key.startsWith(q) && h.key.contains(q)) matches.add(h);
        }
        cursor=0;
        results.notifyDataSetChanged();
        list.setSelection(0);
    }

    private void search() {
        closeEditor();
        searching=true;
        a.sectionBar.setIndex(TABS.length);
        list.setAdapter(results);
        query.setVisibility(View.VISIBLE);
        query.requestFocus();
        query.selectAll();
        query.post(()->{
            if (searching) a.getSystemService(android.view.inputmethod.InputMethodManager.class).showSoftInput(query,0);
        });
        filter();
        if (index!=null) return;
        query.setHint("正在整理搜索目录…");
        index=new ArrayList<>();
        new Thread(()->{
            ArrayList<Hit> all=new ArrayList<>();
            for (int page=0;page<GROUPS.length;page++) {
                for (int group:GROUPS[page]) {
                    if (a.isDestroyed()) return;
                    Node root=branch(group);
                    if (root.row==null && root.group>=0) expand(root);
                    if (group==15) {
                        for (Node n:root.children.values()) collect(all,page,n,TABS[page]);
                    } else collect(all,page,root,TABS[page]);
                }
            }
            a.runOnUiThread(()->{
                if (a.cheats!=this) return;
                index=all;
                query.setHint("搜索全部功能和道具");
                filter();
            });
        },"P5R-search").start();
    }

    private void locate(Hit hit) {
        selectTab(hit.page);
        Node n=hit.node;
        while (n.parent!=null) {
            n=n.parent;
            n.open=true;
        }
        for (int i=0;i<roots.size();i++) {
            Node root=roots.get(i);
            if (root.group==n.group && root.name.equals(n.name)) {
                roots.set(i,n);
                break;
            }
        }
        located=hit.node;
        redraw();
        cursor=Math.max(0,visible.indexOf(located));
        list.setSelectionFromTop(cursor,a.dp(48));
        P5Feedback.tab(a);
    }

    void up() {
        if (searching) { selectTab(tab); return; }
        if (editing!=null) { closeEditor(); return; }
        a.cheats=null;
        a.showCategory();
        if (a.controllerMode()) a.focusFirstSetting();
    }

    void switchTab(int delta) { selectTab((tab+delta+TABS.length)%TABS.length); }
    private void selectTab(int index) {
        if (editing!=null) closeEditor();
        if (searching) {
            searching=false;
            a.getSystemService(android.view.inputmethod.InputMethodManager.class)
                    .hideSoftInputFromWindow(panel.getWindowToken(),0);
            query.setVisibility(View.GONE);
            list.setAdapter(adapter);
        }
        located=null;
        tab=index;
        cursor=0;
        a.sectionBar.setIndex(tab);
        roots.clear();
        for (int group:GROUPS[tab]) roots.add(branch(group));
        if (tab==3) {
            Node bag=roots.remove(0);
            expand(bag);
            roots.addAll(bag.children.values());
        }
        redraw();
        list.setSelectionFromTop(0,0);
    }

    void move(int direction) {
        if (searching) {
            if (!matches.isEmpty()) {
                cursor=Math.max(0,Math.min(matches.size()-1,cursor+direction));
                list.smoothScrollToPosition(cursor);
                results.notifyDataSetChanged();
            }
            return;
        }
        if (visible.isEmpty()) return;
        cursor=Math.max(0,Math.min(visible.size()-1,cursor+direction));
        list.smoothScrollToPosition(cursor);
        adapter.notifyDataSetChanged();
        P5Feedback.tick(a);
    }
    void confirm() {
        if (searching) {
            if (cursor>=0 && cursor<matches.size()) locate(matches.get(cursor));
            return;
        }
        located=null;
        if (cursor>=0 && cursor<visible.size()) enter(visible.get(cursor));
    }

    void populate(LinearLayout parent) {
        panel=parent;
        panel.setPadding(a.dp(20),a.dp(6),a.dp(12),a.dp(4));
        String[] headers=Arrays.copyOf(TABS,TABS.length+1);
        headers[TABS.length]="搜索";
        a.sections(headers,tab,index->{
            if (index==TABS.length) search();
            else if (searching || tab!=index) { P5Feedback.tab(a); selectTab(index); }
        });
        query=new EditText(a);
        query.setSingleLine();
        query.setTextColor(INK);
        query.setHintTextColor(0xff56464a);
        query.setBackground(frame(true));
        query.setPadding(a.dp(16),0,a.dp(16),0);
        query.setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX,a.dp(19));
        query.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_SEARCH |
                android.view.inputmethod.EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        query.setOnEditorActionListener((v,action,event)->{
            a.getSystemService(android.view.inputmethod.InputMethodManager.class)
                    .hideSoftInputFromWindow(v.getWindowToken(),0);
            return true;
        });
        query.addTextChangedListener(new TextWatcher() {
            public void beforeTextChanged(CharSequence s,int start,int count,int after) {}
            public void onTextChanged(CharSequence s,int start,int before,int count) {}
            public void afterTextChanged(Editable s) { filter(); }
        });
        query.setVisibility(View.GONE);
        panel.addView(query,new LinearLayout.LayoutParams(-1,a.dp(44)));
        list=new ListView(a);
        list.setDivider(new android.graphics.drawable.ColorDrawable(0x39241a1c));
        list.setDividerHeight(Math.max(1,a.dp(1)));
        list.setSelector(new android.graphics.drawable.ColorDrawable(0x18ffaa00));
        list.setScrollBarStyle(View.SCROLLBARS_INSIDE_OVERLAY);
        list.setOnScrollListener(new AbsListView.OnScrollListener() {
            public void onScroll(AbsListView v,int first,int count,int total) {}
            public void onScrollStateChanged(AbsListView v,int state) {
                if (state==SCROLL_STATE_TOUCH_SCROLL) closeEditor();
            }
        });
        list.setItemsCanFocus(true);
        list.setAdapter(adapter);
        list.setOnItemClickListener((p,v,pos,id)->{cursor=pos;confirm();});
        panel.addView(list,new LinearLayout.LayoutParams(-1,0,1));
        a.firstOptionButton=list;
        selectTab(0);
    }

    private void closeEditor() {
        if (editing==null) return;
        Line line=editing;
        editing=null;
        a.getSystemService(android.view.inputmethod.InputMethodManager.class)
                .hideSoftInputFromWindow(panel.getWindowToken(),0);
        line.removeView(line.input);
        line.input=null;
        line.number.setVisibility(View.VISIBLE);

        list.requestFocus();
    }

    private static String factorText(double value) {
        return java.math.BigDecimal.valueOf(value).toPlainString();
    }

    private String value(Node n) {
        if (n.group < 0) {
            int id = -1-n.group;
            double state = effect(id,-1);
            if (state < 0) return "—";
            if (multiplier(id)) return factorText(state)+"×";
            return state == 1 ? "开" : "关";
        }
        if (n.row == null || !n.children.isEmpty()) return "›";
        if (n.group==3) {
            String text=playerText(field(n.row.optInt(1),null,null));
            return text==null?"—":text.isEmpty()?"未设置":text;
        }
        if (n.row.optString(5).equals("bytes")) return n.group==21 ? "登录" : "选择";
        byte[] bytes = field(n.row.optInt(1),null,null);
        if (bytes == null) return "—";
        long val = 0;
        for (int i=bytes.length-1;i>=0;i--) val = (val<<8) | (bytes[i]&255);
        int bits = n.row.optInt(4);
        if (bits > 0) val = (val >> n.row.optInt(3)) & ((1L<<bits)-1);
        if (bits == 1) return val == 0 ? "关" : "开";
        if (n.group == 1) return String.format(Locale.US,"%d:%02d",val/108000,(val/1800)%60);
        if (bits == 0 && n.row.optString(5).equals("signed") && bytes[bytes.length-1]<0)
            val -= 1L << (8*bytes.length);
        return n.group==0 || n.group==26 ? String.format(Locale.US,"%,d",val) :
                Long.toString(val,n.row.optString(5).equals("hex") ? 16 : 10);
    }

    private void enter(Node n) {
        if (!a.cheatsEnabled()) return;
        closeEditor();
        P5Feedback.tick(a);
        if (n.presetIndex>=0) {
            byte[] old=field(n.row.optInt(1),null,null);
            if (old!=null) preset(n.row,old,n.presetIndex);
            else message("当前游戏状态不支持此项");
            return;
        }
        if (n.group < 0) {
            int id = -1-n.group;
            double state = effect(id,-1);
            if (state < 0) { message("当前游戏状态不支持此项"); return; }
            if (multiplier(id)) {
                Line line=(Line)list.getChildAt(cursor-list.getFirstVisiblePosition());
                if (line==null || line.node!=n) return;
                EditText input=beginInput(line, factorText(state),
                        android.text.InputType.TYPE_CLASS_NUMBER | android.text.InputType.TYPE_NUMBER_FLAG_DECIMAL);
                listen(input,()->{
                    if (!a.cheatsEnabled() || editing!=line || line.input!=input) return;
                    String text=input.getText().toString().trim().replace(',','.');
                    if (!text.matches("[0-9]*[.]?[0-9]*") || text.isEmpty() || text.equals(".")) return;
                    double rate=Math.min(Double.parseDouble(text),id==8 ? 10 : 9999);
                    if (rate<=0) return;
                    if (effect(id,rate)!=rate) { input.setError("当前游戏状态不支持此项"); return; }
                    closeEditor();
                    P5Feedback.confirm(a);
                    redraw();
                });
                return;
            }
            if (effect(id,1-state)!=1-state) message("当前游戏状态不支持此项");
            redraw();
        } else if (n.row != null && n.children.isEmpty()) edit(n.group,n.row);
        else {
            expand(n);
            if (n.children.isEmpty()) return;
            n.open=!n.open;
            redraw();
            if (n.open) {
                int pos=visible.indexOf(n);
                if (pos>=list.getLastVisiblePosition()-1) list.setSelectionFromTop(pos,a.dp(42));
            }
        }
    }

    interface Pick { void choose(int i); }
    private void pick(String title, List<String> labels, Pick onPick) {
        LinearLayout body = new LinearLayout(a);
        body.setOrientation(LinearLayout.VERTICAL);
        EditText search = new EditText(a);
        search.setHint("搜索名称或编号");
        search.setSingleLine();
        search.setTextColor(Color.WHITE);
        search.setBackgroundColor(0xff100e14);
        search.setHintTextColor(0xffdedbe0);
        search.setPadding(a.dp(14), a.dp(8), a.dp(14), a.dp(8));
        if (labels.size() > 10) body.addView(search);
        ListView list = new ListView(a);
        body.addView(list, new LinearLayout.LayoutParams(-1, 0, 1));
        ArrayList<Integer> ids = new ArrayList<>();
        ArrayAdapter<String> adapter = new ArrayAdapter<>(new android.view.ContextThemeWrapper(a, android.R.style.Theme_Material), android.R.layout.simple_list_item_1);
        adapter.setNotifyOnChange(false);
        list.setAdapter(adapter);
        search.addTextChangedListener(new TextWatcher() {
            public void beforeTextChanged(CharSequence s, int p, int c, int n) {}
            public void afterTextChanged(Editable s) {}
            public void onTextChanged(CharSequence s, int p, int b, int c) {
                String q = s.toString().trim().toLowerCase(Locale.ROOT);
                adapter.setNotifyOnChange(false);
                adapter.clear(); ids.clear();
                for (int i = 0; i < labels.size(); i++) {
                    String label = labels.get(i);
                    if (q.isEmpty() || label.toLowerCase(Locale.ROOT).contains(q)) {
                        ids.add(i);
                        adapter.add(label);
                    }
                }
                adapter.notifyDataSetChanged();
                list.setSelection(0);
            }
        });
        search.setText("");
        AlertDialog dialog = dialog(title, body).create();
        list.setOnItemClickListener((parent, view, pos, id) -> {
            dialog.dismiss();
            onPick.choose(ids.get(pos));
        });
        dialog.show();
        dialog.getWindow().setLayout(Math.min(a.dp(620), a.getResources().getDisplayMetrics().widthPixels - a.dp(36)),
                Math.min(a.dp(405), a.getResources().getDisplayMetrics().heightPixels - a.dp(24)));
    }

    private AlertDialog.Builder dialog(String title, View body) {
        TextView header = a.text(title, Color.WHITE, 17, true);
        header.setBackgroundColor(0xffce0024);
        header.setPadding(a.dp(18), a.dp(10), a.dp(18), a.dp(10));
        return new AlertDialog.Builder(a, android.R.style.Theme_Material_Dialog_Alert)
                .setCustomTitle(header).setView(body).setNegativeButton("取消", null);
    }

    private void preset(JSONArray row, byte[] old, int selected) {
        int id=row.optInt(1), link=row.optInt(6);
        if (link<0) return;
        JSONArray data=load("list"+link);
        List<String> names=new ArrayList<>(), values=new ArrayList<>();
        for (int i=0;i<data.length();i++) {
            String line=data.optString(i);
            int split=line.indexOf(':');
            if (split<0 || line.startsWith("*:")) continue;
            String raw=line.substring(0,split).replace(" ","");
            if (raw.length()!=old.length*2 || !raw.matches("[a-fA-F0-9]+")) continue;
            String label=line.substring(split+1);
            if (link==64 || link==65 || link==18) {
                if (i==0) continue;
                if (link==64) label=i==1?"基础能力":"基础能力并附带力量委托技能";
                if (link==65) label="解析全部敌人资料";
            }
            if (link>=66 && link<=71) label="全部解锁";
            values.add(raw);
            names.add(label);
        }
        if (names.isEmpty()) {message("没有匹配的预设");return;}
        String title=row.optString(0);
        if (link==64) title="全人格面具登录名册";
        final String caption=title;
        Pick apply=i->{
            String raw=values.get(i);
            byte[] update=new byte[old.length];
            for (int j=0;j<old.length;j++) update[j]=(byte)Integer.parseInt(raw.substring(j*2,j*2+2),16);
            String warning=link==64?"将覆盖现有名册和已培养的能力":caption;
            P5Views.showPickerDialog(a,warning,new String[]{"取消",names.get(i)},0,choice->{
                if (choice!=1 || !a.cheatsEnabled()) return;
                if (Arrays.equals(update,field(id,old,update))) { P5Feedback.confirm(a); redraw(); }
                else message("数据已变化，请重新打开此项");
            });
        };
        if (selected>=0 && selected<names.size()) apply.choose(selected);
        else if (names.size()==1) apply.choose(0);
        else if (names.size()<8) P5Views.showPickerDialog(a,caption,names.toArray(new String[0]),0,apply::choose);
        else pick(caption,names,apply);
    }


    private static long bounded(String value, int radix, long min, long max) {
        return new java.math.BigInteger(value,radix).min(java.math.BigInteger.valueOf(max))
                .max(java.math.BigInteger.valueOf(min)).longValue();
    }

    private static long limit(int group,int id,String label,long storage) {
        if (group==0) return 9999999;
        if (group==26) return 9999;
        if (group==15) return Math.min(storage,99);
        if (id==47) return 100;
        java.util.regex.Matcher bound=java.util.regex.Pattern.compile("(?i)max +([0-9]+)").matcher(label);
        if (bound.find()) return Math.min(storage,Long.parseLong(bound.group(1)));
        return storage;
    }

    private static long minutes(String value) {
        if (!value.matches("[0-9]+:[0-5][0-9]")) throw new NumberFormatException();
        String[] parts = value.split(":");
        return bounded(parts[0],10,0,100000)*60 + Long.parseLong(parts[1]);
    }

    private void edit(int group, JSONArray row) {
        if (!a.cheatsEnabled()) return;
        int id = row.optInt(1), len = row.optInt(2), bit = row.optInt(3), width = row.optInt(4);
        byte[] old = field(id, null, null);
        if (old == null || old.length != len) {
            message("当前版本或游戏状态不支持修改，请在游戏暂停后重试");
            return;
        }
        boolean name=group==3;
        if (name && playerText(old)==null) { message("当前姓名编码无法识别，保留原名"); return; }
        if (!name && "bytes".equals(row.optString(5))) { preset(row,old,-1); return; }
        if (width==1 && len==1) {
            int mask = 1<<bit;
            boolean on=(old[0]&mask)!=0;
            if (group==2 && on) return;
            int clear = on ? mask : group==2 ? 31 : group==5 ? 15 : group==14 ? 7 : mask;
            byte[] update={(byte)((old[0]&~clear) | (on ? 0 : mask))};
            if (Arrays.equals(update,field(id,old,update))) redraw();
            else message("数据已变化，请重新打开此项");
            return;
        }
        String style = row.optString(5);
        String[] names = row.optString(0).split(" › ");
        String title = group == 0 ? "金钱" : id == 47 ? "警戒度" : group == 1 ? "游戏时间 · 小时:分钟" :
                names[names.length-1].equals("entry") ? names[names.length-2] : names[names.length-1];
        boolean hex = style.equals("hex");
        boolean signed = style.equals("signed") && width == 0;
        int bits = name?0:width == 0 ? len * 8 : width;
        long storage=(1L << (signed?bits-1:bits))-1;
        long max=limit(group,id,title,storage);
        long min=signed ? -storage-1 : 0;
        long raw = 0;
        for (int i = name?-1:len-1; i >= 0; --i) raw = raw * 256 + (old[i] & 255);
        long initial = width == 0 ? raw : (raw >> bit) & ((1L << width)-1);
        if (signed && initial > storage) initial -= 1L << bits;
        String current = Long.toString(initial, hex ? 16 : 10);
        final long source = raw;
        final String shown = name?playerText(old):group == 1 ? String.format(Locale.US,"%d:%02d",raw/108000,(raw/1800)%60) : current;
        Line line=(Line)list.getChildAt(cursor-list.getFirstVisiblePosition());
        if (line==null || line.node.row!=row) return;
        EditText input=beginInput(line,shown,name || hex || group==1 ? 0 :
                android.text.InputType.TYPE_CLASS_NUMBER | (signed ? android.text.InputType.TYPE_NUMBER_FLAG_SIGNED : 0));
        Runnable submit=()->{
            if (!a.cheatsEnabled() || editing!=line || line.input!=input) return;
            String value = input.getText().toString().trim();
            if (name) {
                byte[] next=codec.encode(value,len);
                if (next==null) { input.setError("请填写 1 至 "+(len/2)+" 个游戏支持的字符"); return; }
                if (!value.equals(shown) && !saveName(id,old,next)) {
                    input.setError("姓名数据不匹配，请读档后再试");
                    return;
                }
                closeEditor();
                P5Feedback.confirm(a);
                redraw();
                return;
            }
            byte[] update = old.clone();
            try {
                long n = group == 1 ? (value.equals(shown) ? source : Math.min(max,minutes(value)*1800))
                        : bounded(value,hex ? 16 : 10,min,max);
                if (width>0) n = (source & ~(((1L<<width)-1)<<bit)) | (n<<bit);
                for (int i=0;i<len;i++) update[i]=(byte)(n>>(8*i));
            } catch (NumberFormatException e) {
                input.setError(group==1?"请输入小时:分钟":"请输入有效数字");
                return;
            }
            if (!Arrays.equals(old, update) && !Arrays.equals(update, field(id, old, update))) {
                message("数据已变化或不可写，请重新打开此项");
                return;
            }
            closeEditor();
            P5Feedback.confirm(a);
            redraw();
        };
        listen(input,submit);
        int link=row.optInt(6);
        if (link>=0) {
            input.setOnLongClickListener(v->{
                JSONArray data = load("list" + link);
                List<String> labels = new ArrayList<>();
                for (int i = 0; i < data.length(); i++) {
                    String entry = data.optString(i);
                    if (entry.indexOf(':') > 0 && !entry.startsWith("*:")) labels.add(entry);
                }
                pick(title,labels,i->{
                    input.setText(labels.get(i).split(":",2)[0].trim());
                    submit.run();
                });
                return true;
            });
        }
    }

    private void listen(EditText input, Runnable submit) {
        input.setOnEditorActionListener((v,action,event)->{
            boolean enter = event!=null && (event.getKeyCode()==android.view.KeyEvent.KEYCODE_ENTER
                    || event.getKeyCode()==android.view.KeyEvent.KEYCODE_NUMPAD_ENTER);
            if (!enter && action!=android.view.inputmethod.EditorInfo.IME_ACTION_DONE &&
                    action!=android.view.inputmethod.EditorInfo.IME_NULL) return false;
            if (event==null || event.getAction()==android.view.KeyEvent.ACTION_DOWN && event.getRepeatCount()==0)
                submit.run();
            return true;
        });
    }

    private EditText beginInput(Line line, String shown, int type) {
        editing=line;
        list.setDescendantFocusability(ListView.FOCUS_AFTER_DESCENDANTS);
        line.number.setVisibility(View.GONE);
        EditText input = new EditText(a);
        input.setTextColor(INK);
        input.setHighlightColor(0xffffafb9);
        input.setBackground(frame(true));
        input.setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX,a.dp(19));
        input.setGravity(Gravity.CENTER);
        input.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        input.setPadding(a.dp(5),0,a.dp(5),0);
        if (type!=0) input.setInputType(type);
        input.setSingleLine();
        input.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_DONE |
                android.view.inputmethod.EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        input.setText(shown);
        line.input=input;
        line.addView(input,line.indexOfChild(line.times),new LinearLayout.LayoutParams(a.dp(162),a.dp(36)));
        input.requestFocus();
        input.selectAll();
        input.post(()->{
            if (line.input==input && input.hasFocus())
                a.getSystemService(android.view.inputmethod.InputMethodManager.class)
                        .showSoftInput(input,0);
        });
        return input;
    }
}
