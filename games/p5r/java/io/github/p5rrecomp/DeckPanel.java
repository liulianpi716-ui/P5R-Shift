package io.github.p5rrecomp;

import android.app.Dialog;
import android.content.Context;
import android.content.DialogInterface;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.view.View;
import android.view.Window;
import android.widget.*;

final class DeckPanel extends Dialog {
    DeckPanel(Context c) { super(c); }
    static final class Builder {
        final Context c;
        String title, message, ok, back;
        String[] items;
        DialogInterface.OnClickListener choose, positive, negative;
        View body;
        Builder(Context context){ c=context; }
        Builder setTitle(String t){ title=t;return this; }
        Builder setMessage(String t){ message=t;return this; }
        Builder setView(View v){ body=v;return this; }
        Builder setItems(String[] list,DialogInterface.OnClickListener f){ items=list;choose=f;return this; }
        Builder setPositiveButton(String t,DialogInterface.OnClickListener f){ok=t;positive=f;return this;}
        Builder setNegativeButton(String t,DialogInterface.OnClickListener f){back=t;negative=f;return this;}
        int dp(int n){return Math.round(n*c.getResources().getDisplayMetrics().density);}
        DeckPanel show(){DeckPanel dialog=create();dialog.show();return dialog;}
        DeckPanel create(){
            DeckPanel dialog=new DeckPanel(c);
            dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
            Window window=dialog.getWindow();
            window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            window.setDimAmount(.72f);
            P5Views.DialogFrameLayout frame=new P5Views.DialogFrameLayout(c);
            frame.setOrientation(LinearLayout.VERTICAL);
            frame.setPadding(dp(18),dp(12),dp(18),dp(14));
            String caption=title!=null?title:message!=null?message:"LAYOUT / DATA";
            frame.addView(new P5Views.SectionHeaderView(c,caption,""),new LinearLayout.LayoutParams(-1,dp(54)));
            if(items!=null){
                LinearLayout list=new LinearLayout(c);
                list.setOrientation(LinearLayout.VERTICAL);
                for(int i=0;i<items.length;i++){
                    int index=i;
                    View entry=new P5Views.SlashButton(c,items[i],items[i].startsWith("✓"),40);
                    entry.setOnClickListener(v->{dialog.dismiss();choose.onClick(dialog,index);});
                    list.addView(entry,new LinearLayout.LayoutParams(-1,dp(44)));
                }
                ScrollView scroll=new ScrollView(c);scroll.addView(list);body=scroll;
            }
            if(body!=null){
                if(body instanceof EditText){
                    EditText input=(EditText)body;input.setTextColor(Color.WHITE);
                    input.setHintTextColor(0xffbbbbbb);
                    input.setBackgroundTintList(android.content.res.ColorStateList.valueOf(P5Theme.P5_RED));
                }
                frame.addView(body,new LinearLayout.LayoutParams(-1,-2,1));
            }
            if(back!=null||ok!=null){
                LinearLayout actions=new LinearLayout(c);
                if(back!=null){
                    View button=new P5Views.SlashButton(c,back,false,40);
                    button.setOnClickListener(v->{dialog.dismiss();if(negative!=null)negative.onClick(dialog,-2);});
                    actions.addView(button,new LinearLayout.LayoutParams(0,dp(42),1));
                }
                if(ok!=null){
                    View button=new P5Views.SlashButton(c,ok,true,40);
                    button.setOnClickListener(v->{dialog.dismiss();if(positive!=null)positive.onClick(dialog,-1);});
                    actions.addView(button,new LinearLayout.LayoutParams(0,dp(42),1));
                }
                frame.addView(actions,new LinearLayout.LayoutParams(-1,dp(46)));
            }
            dialog.setContentView(frame);
            dialog.setCanceledOnTouchOutside(true);
            window.setLayout(Math.min(dp(body instanceof ScrollView&&items==null?610:410),c.getResources().getDisplayMetrics().widthPixels-dp(36)),-2);
            return dialog;
        }
    }
}
