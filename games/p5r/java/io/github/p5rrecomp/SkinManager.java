package io.github.p5rrecomp;

import android.content.*;
import android.graphics.*;
import android.net.Uri;
import android.view.View;
import android.widget.*;
import java.io.*;
import java.util.*;
import java.util.zip.*;

final class SkinManager {
    static final int IMPORT=81, EXPORT=82;
    private final Launcher host;

    SkinManager(Launcher host) { this.host=host; }

    static String tr(String zh,String es,String en) {
        return Lang.current().equals("es") ? es : Lang.current().equals("en") ? en : zh;
    }

    static String title() { return tr("虚拟按键皮肤","Aspecto de botones","Button skins"); }

    private static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences("button-skins",Context.MODE_PRIVATE);
    }

    static String selected(Context c) { return prefs(c).getString("active",""); }

    private static File file(Context c,String id) {
        return new File(c.getFilesDir(),"skin-"+UUID.fromString(id)+".zip");
    }

    static ButtonSkin load(Context c,String id) throws IOException {
        try (FileInputStream in=new FileInputStream(file(c,id))) {
            return new ButtonSkin(SkinPack.read(in),prefs(c).getString(id,""));
        }
    }

    private static void entry(ZipOutputStream out,String name,byte[] data) throws IOException {
        if (data==null) return;
        out.putNextEntry(new ZipEntry(name));
        out.write(data);
        out.closeEntry();
    }

    private void install(Uri uri) throws IOException {
        SkinPack pack;
        try (InputStream in=host.getContentResolver().openInputStream(uri)) {
            if (in==null) throw new IOException("ZIP");
            pack=SkinPack.read(in);
        }
        ButtonSkin skin=new ButtonSkin(pack,host.displayName(uri).replaceFirst("(?i)\\.zip$",""));
        String id=UUID.randomUUID().toString();
        File dest=file(host,id);
        // Retain only validated images and metadata. Never apply a bundled layout.
        try (ZipOutputStream out=new ZipOutputStream(new FileOutputStream(dest))) {
            entry(out,"skin.json",pack.manifest);
            entry(out,"preview.png",pack.preview);
            for (int i=0;i<SkinPack.NAMES.length;++i) {
                String name=SkinPack.NAMES[i]+".png";
                entry(out,"buttons/"+name,pack.normal[i]);
                entry(out,"pressed/"+name,pack.down[i]);
            }
        } catch (IOException e) {
            dest.delete();
            throw e;
        }
        prefs(host).edit().putString(id,skin.name).apply();
        ui(()->preview(id,skin));
    }

    private void ui(Runnable action) {
        host.runOnUiThread(()->{ if (!host.isFinishing() && !host.isDestroyed()) action.run(); });
    }

    private interface Work { void run() throws IOException; }
    private void background(Work work) {
        new Thread(()->{
            try { work.run(); }
            catch (IOException | RuntimeException e) {
                ui(()->host.tell(title(),tr("无法处理皮肤文件，请检查格式和文件名。","Comprueba el archivo.","Check the skin file.")+"\n"+e.getMessage()));
            }
        },"button-skins").start();
    }

    void result(int request,Uri uri) {
        if (request==IMPORT) background(()->install(uri));
        else if (request==EXPORT) background(()->{
            try (InputStream in=host.getAssets().open("controls/button-template.zip");
                 OutputStream out=host.getContentResolver().openOutputStream(uri,"wt")) {
                if (out==null) throw new IOException("ZIP");
                byte[] buf=new byte[16384];
                for (int n; (n=in.read(buf))!=-1;) out.write(buf,0,n);
            }
            ui(()->host.tell(title(),tr("制作模板已导出","Plantilla exportada","Template exported")));
        });
    }

    void open() {
        SharedPreferences p=prefs(host);
        String active=selected(host);
        List<String> ids=new ArrayList<>(p.getAll().keySet());
        ids.remove("active");
        Collections.sort(ids,(a,b)->p.getString(a,"").compareToIgnoreCase(p.getString(b,"")));
        List<String> rows=new ArrayList<>();
        rows.add((active.isEmpty()?"✓ ":"")+tr("默认皮肤","Predeterminado","Default skin"));
        for (String id:ids) rows.add((active.equals(id)?"✓ ":"")+p.getString(id,""));
        new DeckPanel.Builder(host).setTitle(title()).setItems(rows.toArray(new String[0]),(dialog,index)->{
            if (index==0) { p.edit().remove("active").apply(); open(); return; }
            String id=ids.get(index-1);
            background(()->{
                ButtonSkin skin=load(host,id);
                ui(()->preview(id,skin));
            });
        }).setNegativeButton(tr("导出制作模板","Exportar plantilla","Export template"),(dialog,i)->
            host.startActivityForResult(new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
                .setType("application/zip").putExtra(Intent.EXTRA_TITLE,"P5R-Shift-Buttons-v1.zip"),EXPORT))
          .setPositiveButton(tr("导入 ZIP","Importar ZIP","Import ZIP"),(dialog,i)->host.pick(IMPORT,"*/*",false)).show();
    }

    private void preview(String id,ButtonSkin skin) {
        int dp=Math.round(host.getResources().getDisplayMetrics().density);
        LinearLayout box=new LinearLayout(host);
        box.setOrientation(LinearLayout.VERTICAL);
        TextView info=new TextView(host);
        info.setTextColor(Color.WHITE);
        info.setText(skin.name+(skin.author.isEmpty()?"":" · "+skin.author)+"   "+Integer.bitCount(skin.mask)+"/18\n"+
                tr("仅替换手柄图案，保留布局和改键。缺图沿用默认。","Solo cambia los gráficos del mando.","Gamepad artwork only. Missing icons keep their defaults."));
        box.addView(info);
        if (skin.preview!=null) {
            ImageView image=new ImageView(host);
            image.setImageBitmap(skin.preview);
            box.addView(image,-1,90*dp);
        }
        box.addView(new View(host) {
            { setClickable(true); }
            @Override protected void drawableStateChanged() {
                super.drawableStateChanged();
                invalidate();
            }
            @Override protected void onDraw(Canvas canvas) {
                float w=getWidth()/6f,h=getHeight()/3f;
                for (int i=0;i<18;++i)
                    skin.draw(canvas,i,(i%6+.5f)*w,(i/6+.5f)*h,.45f*Math.min(w,h),1,isPressed());
            }
        },-1,150*dp);
        ScrollView scroll=new ScrollView(host);
        scroll.addView(box);
        new DeckPanel.Builder(host).setTitle(title()).setView(scroll)
            .setNegativeButton(tr("删除","Eliminar","Delete"),(dialog,i)->
                new DeckPanel.Builder(host).setTitle(tr("删除这套皮肤？","¿Eliminar?","Delete this skin?"))
                    .setNegativeButton(tr("取消","Cancelar","Cancel"),(d,k)->open())
                    .setPositiveButton(tr("删除","Eliminar","Delete"),(d,k)->{
                        SharedPreferences.Editor edit=prefs(host).edit().remove(id);
                        if (id.equals(selected(host))) edit.remove("active");
                        edit.apply();
                        file(host,id).delete();
                        open();
                    }).show())
            .setPositiveButton(tr("应用","Aplicar","Apply"),(dialog,i)->{
                prefs(host).edit().putString("active",id).apply();
                open();
            }).show();
    }
}
