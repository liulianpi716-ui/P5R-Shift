package io.github.p5rrecomp;

import android.app.Dialog;
import android.content.ClipData;
import android.content.Intent;
import android.net.Uri;
import android.view.Gravity;
import android.view.View;
import android.view.Window;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.*;
import java.util.*;
import java.util.concurrent.Executors;
import java.util.concurrent.Executor;

final class PatchManager {
    private static final Executor worker = Executors.newSingleThreadExecutor();
    private final Launcher host;
    private final Dialog dialog;
    private final P5Views.DialogFrameLayout frame;
    private final boolean zh = Lang.current().startsWith("zh");
    private int scrollY;
    private ScrollView scroll;
    private String t(String cn,String en) { return zh ? cn : en; }
    private int dp(int n) { return P5Theme.dpx(host,n); }

    PatchManager(Launcher host) {
        this.host=host;
        dialog=new Dialog(host);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        P5Views.styleDialogWindow(dialog);
        frame=new P5Views.DialogFrameLayout(host);
        dialog.setContentView(frame);
    }

    private TextView label(String text, int size, int color) {
        TextView v=new TextView(host);
        v.setText(text); v.setTextColor(color); v.setTextSize(size);
        v.setTypeface(P5Theme.condensedBold());
        v.setPadding(dp(6),dp(3),dp(6),dp(3));
        return v;
    }

    private void button(LinearLayout row,String name,boolean primary,Runnable action) {
        P5Views.SlashButton b=new P5Views.SlashButton(host,name,primary,40);
        b.setContentDescription(name);
        b.setFocusable(true);
        if(action==null) { b.setEnabled(false); b.setAlpha(.32f); }
        else b.setOnClickListener(v -> action.run());
        row.addView(b,new LinearLayout.LayoutParams(0,dp(40),1));
    }

    interface Change { void run(PatchMods mods) throws IOException; }

    void open(Intent picked) {
        if(picked==null) { update(null); return; }
        List<Uri> uris=new ArrayList<>();
        ClipData clip=picked.getClipData();
        if(clip!=null) for(int i=0;i<clip.getItemCount();i++) uris.add(clip.getItemAt(i).getUri());
        else if(picked.getData()!=null) uris.add(picked.getData());
        update(mods -> {
            for(Uri uri:uris) {
                String name=host.displayName(uri);
                if(name==null || name.isEmpty()) name="PATCH1.CPK";
                final String base=name;
                int suffix=1;
                Set<String> names=new HashSet<>();
                for(PatchMods.Mod m:mods.list) names.add(m.name);
                while(names.contains(name)) name=base+" ("+(++suffix)+")";
                try(InputStream in=host.getContentResolver().openInputStream(uri)) { mods.add(name,in); }
            }
        });
    }

    private void update(Change change) {
        if(scroll!=null) scrollY=scroll.getScrollY();
        frame.removeAllViews();
        frame.addView(label(t("正在读取模组目录…","Reading mod index…"),16,P5Theme.PAPER_WHITE));
        dialog.setCancelable(false);
        if(!dialog.isShowing()) dialog.show();
        worker.execute(() -> {
            try {
                PatchMods mods=new PatchMods(Launcher.dataDir());
                if(change!=null) {
                    List<PatchMods.Mod> before=new ArrayList<>(mods.list);
                    try {
                        change.run(mods);
                        mods.save();
                    } catch(IOException | RuntimeException e) {
                        for(PatchMods.Mod m:mods.list) if(!before.contains(m)) mods.file(m.id).delete();
                        throw e;
                    }
                    for(PatchMods.Mod m:before) if(!mods.list.contains(m) && m.id!=0) {
                        File f=mods.file(m.id);
                        if(f.exists()&&!f.delete()) throw new IOException(t("已移出列表，文件删除失败","Removed from list, file deletion failed"));
                    }
                }
                host.runOnUiThread(() -> {
                    if(!host.isFinishing()&&!host.isDestroyed()) show(mods);
                });
            } catch(IOException | RuntimeException e) {
                host.runOnUiThread(() -> {
                    if(host.isFinishing()||host.isDestroyed()) return;
                    dialog.dismiss();
                    host.tell(t("模组操作失败","Mod operation failed"),
                            t("请检查文件是否完整，并使用带文件目录的明文 CPK。\n","Use a complete CPK with a plain file table.\n")+e.getMessage());
                });
            }
        });
    }

    private void show(PatchMods mods) {
        frame.removeAllViews();
        dialog.setCancelable(true);
        android.util.DisplayMetrics dm=host.getResources().getDisplayMetrics();
        int width=Math.min(dp(540),dm.widthPixels-dp(82));
        int enabled=0;
        for(PatchMods.Mod m:mods.list) if(m.on) enabled++;
        frame.addView(new P5Views.SectionHeaderView(host,t("模组管理器","CPK MODS"),enabled+" / "+mods.list.size()),width,dp(38));
        frame.addView(label(t("上方优先覆盖同路径资源，重启游戏生效。","Top entries win conflicts. Restart the game to apply."),13,P5Theme.ACID_YELLOW),width,-2);
        scroll=new ScrollView(host);
        LinearLayout list=new LinearLayout(host);
        list.setOrientation(LinearLayout.VERTICAL);
        scroll.addView(list);
        if(mods.list.isEmpty()) {
            TextView empty=label(t("尚未安装模组\n可一次选择多个 PATCH1.CPK","No mods installed\nSelect one or more PATCH1.CPK files"),16,P5Theme.PAPER_WHITE);
            empty.setGravity(Gravity.CENTER);
            list.addView(empty,-1,dp(98));
        }
        for(int i=0;i<mods.list.size();i++) {
            final int pos=i;
            PatchMods.Mod m=mods.list.get(i);
            LinearLayout item=new LinearLayout(host);
            item.setOrientation(LinearLayout.VERTICAL);
            item.setBackgroundColor(P5Theme.INK_ELEVATED);
            item.setPadding(dp(4),dp(4),dp(4),dp(6));
            TextView title=label(String.format(Locale.ROOT,"%02d   ",i+1)+m.name,16,m.on?P5Theme.PAPER_WHITE:P5Theme.MUTED_TEXT);
            title.setSingleLine(); title.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
            item.addView(title);
            String summary=m.on?t("已启用","On"):t("已停用","Off");
            if(m.count>0) summary+="   ·   "+m.count+t(" 项资源"," entries");
            if(m.wins>0) summary+="   ·   "+t("覆盖 ","Overrides ")+m.wins;
            if(m.lost>0) summary+="   ·   "+t("被覆盖 ","Overridden ")+m.lost+"\n"+m.example;
            if(m.id==0) summary+=t("   ·   旧版补丁","   ·   Legacy patch");
            item.addView(label(summary,13,m.lost>0||m.wins>0?P5Theme.ACID_YELLOW:P5Theme.MUTED_TEXT));
            LinearLayout row=new LinearLayout(host);
            button(row,m.on?t("停用","Off"):t("启用","On"),!m.on,()->update(x->x.list.get(pos).on=!m.on));
            button(row,t("上移","Up"),false,i==0?null:()->update(x->Collections.swap(x.list,pos,pos-1)));
            button(row,t("下移","Down"),false,i+1==mods.list.size()?null:()->update(x->Collections.swap(x.list,pos,pos+1)));
            if(m.id!=0) button(row,t("卸载","Remove"),false,()->P5Views.showMessageDialog(host,
                    t("卸载模组","Remove mod"),m.name+t("\n仅删除管理器导入的副本。","\nOnly the imported copy will be deleted."),
                    t("卸载","Remove"),()->update(x->x.list.remove(pos)),null,null,t("取消","Cancel")));
            item.addView(row);
            LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(-1,-2);
            lp.bottomMargin=dp(7);
            list.addView(item,lp);
        }
        frame.addView(scroll,width,Math.min(dp(300),Math.max(dp(96),dm.heightPixels-dp(204))));
        LinearLayout footer=new LinearLayout(host);
        button(footer,t("导入 CPK","Import CPK"),true,()->{ dialog.dismiss(); host.pick(Launcher.PICK_CPK,"*/*",true); });
        button(footer,t("完成","Done"),false,dialog::dismiss);
        frame.addView(footer,width,dp(40));
        scroll.post(()->scroll.scrollTo(0,scrollY));
    }
}
