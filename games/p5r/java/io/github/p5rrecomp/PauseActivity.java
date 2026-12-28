package io.github.p5rrecomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.os.Bundle;
import android.view.Gravity;
import android.hardware.input.InputManager;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** Pause overlay for the native game; options share the launcher config and controls. */
public final class PauseActivity extends Activity {
    static { System.loadLibrary("p5r"); }

    static final int RED = P5Theme.P5_RED;
    static final int YELLOW = P5Theme.ACID_YELLOW;
    static final int WHITE = P5Theme.PAPER_WHITE;
    static final int MUTED = P5Theme.MUTED_TEXT;
    final List<Launcher.Option> choices = new ArrayList<>();
    int subPage;
    CheatPanel cheats;
    final Map<String, String> original = new LinkedHashMap<>();
    P5Views.ControllerHintBar hints;
    final Map<String, String> config = new LinkedHashMap<>();
    final Map<String, View> optionButtons = new LinkedHashMap<>();
    final List<Button> categoryButtons = new ArrayList<>();
    final List<View> verticalNavigation = new ArrayList<>();
    final String[] categories = {
            t("Video", "Video"), t("Rendimiento", "Performance"), t("Efectos", "Effects"),
            t("TÁCTIL", "TOUCH"), t("Juego", "Game"), t("Mandos", "Controllers")
    };
    LinearLayout settingsPanel;
    ScrollView categoryScroll, optionScroll;
    SectionBar sectionBar;
    SaveKey saveButton;
    android.widget.ImageButton back;
    View highlighted;

    boolean controllerMode() {
        return hints != null && hints.getVisibility() == View.VISIBLE;
    }

    private void updateHighlight() {
        View target = controllerMode() ? getCurrentFocus() : null;
        if (target instanceof OptionStrip) {
            OptionStrip strip = (OptionStrip) target;
            target = strip.getChildAt(currentChoiceIndex(strip.choice));
        }
        if (highlighted == target) return;
        if (highlighted != null) highlighted.setActivated(false);
        highlighted = target;
        if (target != null) target.setActivated(true);
    }

    private View heldKey;
    private int heldCode;

    private void releaseKey(boolean canceled) {
        View key = heldKey;
        heldKey = null;
        P5Feedback.Press press = (P5Feedback.Press)key.getTag();
        if (canceled) press.reset();
        else {
            press.end();
            key.performClick();
        }
    }

    private void activate(View v) {
        if (v == null || !v.isEnabled()) return;
        if (v.getTag() instanceof P5Feedback.Press) ((P5Feedback.Press)v.getTag()).pulse();
        if (v != back && v != saveButton) P5Feedback.confirm(this);
        v.performClick();
    }
    Button bookmarkButton;
    View firstOptionButton;
    int selectedCategory;
    @Override protected void attachBaseContext(android.content.Context base) {
        android.util.DisplayMetrics metrics = base.getResources().getDisplayMetrics();
        android.content.res.Configuration config = new android.content.res.Configuration();
        int shortSide = Math.min(metrics.widthPixels, metrics.heightPixels);
        int longSide = Math.max(metrics.widthPixels, metrics.heightPixels);
        config.densityDpi = Math.min(metrics.densityDpi,
                Math.round(160f * Math.min(shortSide / 510f, longSide / 900f)));
        super.attachBaseContext(base.createConfigurationContext(config));
    }

    static String t(String es, String en) { return Lang.t(es, en); }

    int dp(float value) { return P5Theme.dpx(this, value); }

    @Override
    protected void onCreate(Bundle state) {
        Launcher.initDataDir(this);
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
        getWindow().setNavigationBarColor(Color.TRANSPARENT);
        getWindow().setStatusBarColor(Color.TRANSPARENT);
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        loadOptions();
        config.putAll(Launcher.readConfig(new File(Launcher.dataDir(), "config.txt")));
        if (Launcher.normalizeRemovedResolutionOptions(config)) {
            Launcher.applyResolutionConfig(config);
            if (Launcher.syncNative3DBootConfig(config))
                Launcher.writeConfig(new File(Launcher.dataDir(), "config.txt"), config);
        }
        original.putAll(config);
        buildScreen();
    }

    private final ControllerStyles.Listener controllerListener = new ControllerStyles.Listener(() -> {
        if (selectedCategory == 5) showCategory();
        else refreshLayout();
    });

    @Override protected void onResume() {
        super.onResume();
        getSystemService(InputManager.class).registerInputDeviceListener(controllerListener, null);
        refreshLayout();
    }

    @Override protected void onPause() {
        if (heldKey != null) releaseKey(true);
        getSystemService(InputManager.class).unregisterInputDeviceListener(controllerListener);
        showHints(false);
        super.onPause();
    }

    private void refreshLayout() {
        if (ControllerStyles.connected(this).isEmpty()) showHints(false);
        P5Views.setXboxGamepadLayout("1".equals(original.get("NX_GAMEPAD_LAYOUT")));
    }

    void loadOptions() {
        Launcher.initOptions(choices);
        choices.removeIf(o -> o.tab == Launcher.TAB_FILES || o.key.equals("NX_REPLAY_THREAD")
                || o.key.equals("NX_ASYNC_PIPELINES"));
    }

    boolean visible(Launcher.Option o) {
        if (o.key.startsWith("NX_TOUCH_ACTION_") && !TouchDeck.TOUCH.equals(TouchDeck.active(config))) return false;
        switch (o.key) {
            case "language": case "NX_P5R_SKIP_INTRO": case CHEATS: return selectedCategory == 4;
            case "NX_DISABLE_BLOOM": case "NX_NO_CROWD": return selectedCategory == 2;
            case "NX_GAMEPAD_LAYOUT": case "NX_P5R_PROMPT_STYLE": return selectedCategory == 5;
            case "NX_FXAA": case "NX_COLOR_PROFILE": return selectedCategory == 0 && subPage == 1;
            case "NX_ULTRAWIDE": case "NX_UW_STRETCH_UI": case "NX_STRETCH":
                return selectedCategory == 0 && subPage == 2;
            case "NX_CAMERA_MODE": case "NX_STICK_SENSITIVITY": case "NX_CAMERA_SENSITIVITY":
            case "NX_TOUCH_HIDE_MOUSE": case "NX_TOUCH_CAMERA_SENS": return selectedCategory == 3 && subPage == 1;
            default:
                if (o.tab == Launcher.TAB_DISPLAY) return selectedCategory == 0 && subPage == 0;
                if (o.tab == Launcher.TAB_PERFORMANCE) return selectedCategory == 1;
                return o.tab == Launcher.TAB_CONTROLS && selectedCategory == 3 && subPage == 0;
        }
    }

    private static android.graphics.Bitmap backgroundArt, backArt;

    private android.graphics.Bitmap menuArt(boolean back) {
        android.graphics.Bitmap cached = back ? backArt : backgroundArt;
        if (cached != null) return cached;
        String path = back ? "controls/settings-back.png" : "controls/settings-paper.png";
        try (java.io.InputStream in = getAssets().open(path)) {
            android.graphics.BitmapFactory.Options opts = new android.graphics.BitmapFactory.Options();
            opts.inSampleSize = back ? 4 : 1;
            android.graphics.Bitmap bitmap = android.graphics.BitmapFactory.decodeStream(in, null, opts);
            if (back) backArt = bitmap;
            else backgroundArt = bitmap;
            return bitmap;
        } catch (java.io.IOException e) {
            android.util.Log.e("P5R", "Missing settings art", e);
            return null;
        }
    }

    void buildScreen() {
        FrameLayout frame = new FrameLayout(this);
        frame.getViewTreeObserver().addOnGlobalFocusChangeListener((oldView,newView) -> updateHighlight());
        frame.setBackgroundColor(0xffcc0018);
        android.widget.ImageView wallpaper = new android.widget.ImageView(this);
        wallpaper.setScaleType(android.widget.ImageView.ScaleType.CENTER_CROP);
        wallpaper.setImageBitmap(menuArt(false));
        frame.addView(wallpaper, new FrameLayout.LayoutParams(-1, -1));
        // A single cut-paper silhouette connects navigation and the options sheet.
        frame.addView(new View(this) {
            final Paint ink = new Paint(Paint.ANTI_ALIAS_FLAG);
            final Path cut = new Path();
            @Override protected void onDraw(Canvas c) {
                int w = getWidth(), h = getHeight(), edge = dp(302);
                // Full-height rail, with the paper surface extending beyond the right edge.
                ink.setColor(0xff110e13);
                P5Theme.setCallingCardQuad(cut,edge-dp(16),0,w,h,dp(24),0,0,0,0,0,-dp(12),0);
                c.drawPath(cut,ink);
                ink.setColor(0xfff6f3eb);
                P5Theme.setCallingCardQuad(cut,edge,0,w,h,dp(26),0,0,0,0,0,-dp(12),0);
                c.drawPath(cut,ink);
                ink.setColor(0xff171419);
                cut.reset(); cut.moveTo(0,0); cut.lineTo(dp(177),0); cut.lineTo(0,dp(92)); cut.close();
                c.drawPath(cut,ink);

            }
        }, new FrameLayout.LayoutParams(-1, -1));
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(42), dp(7), dp(36), dp(12));

        LinearLayout header = new LinearLayout(this);
        header.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
        boolean bookmarkMode = getIntent().getBooleanExtra("p5r_bookmark_mode", false);
        back = new android.widget.ImageButton(this) {
            final Paint rim = new Paint(Paint.FILTER_BITMAP_FLAG);
            { rim.setColorFilter(new android.graphics.PorterDuffColorFilter(YELLOW, android.graphics.PorterDuff.Mode.SRC_IN)); }
            @Override protected void onDraw(Canvas c) {
                if (isActivated() && backArt != null) {
                    c.save();
                    c.concat(getImageMatrix());
                    android.graphics.Rect bounds = getDrawable().getBounds();
                    float r = dp(3) * bounds.width() / (float)getWidth();
                    for (int i = 0; i < 12; i++) {
                        double a = i * Math.PI / 6;
                        c.save();
                        c.translate(r*(float)Math.cos(a), r*(float)Math.sin(a));
                        c.drawBitmap(backArt, null, bounds, rim);
                        c.restore();
                    }
                    c.restore();
                }
                super.onDraw(c);
            }
        };
        back.setBackground(null);
        back.setPadding(0,0,0,0);
        back.setScaleType(android.widget.ImageView.ScaleType.FIT_CENTER);
        back.setImageBitmap(menuArt(true));
        back.setContentDescription(t("Volver", "Back"));
        back.setFocusableInTouchMode(true);
        P5Feedback.tintPress(back);
        back.setTag(new P5Feedback.Press(back, true));
        back.setOnClickListener(v -> back.postDelayed(this::leaveSettings,105));
        if (bookmarkMode && getIntent().getBooleanExtra("p5r_bookmark_save", false)) {
            bookmarkButton = actionButton(t("Guardar marcador", "Save bookmark"), false);
            bookmarkButton.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) { confirmBookmark(); }
            });
            header.addView(bookmarkButton, buttonParams(158, 48));
        }
        header.addView(back, buttonParams(97, 49));
        root.addView(header);
        if (bookmarkMode) root.addView(text(t("Solo botones y palancas. La repetición puede desviarse. Los controles manuales la detienen.",
                "Buttons and sticks only. Replay may diverge. Manual input can stop it."), MUTED, 12, false));

        LinearLayout body = new LinearLayout(this);
        body.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams bodyParams = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1);
        bodyParams.topMargin = dp(8);
        bodyParams.bottomMargin = dp(19);
        root.addView(body, bodyParams);

        categoryScroll = new ScrollView(this);
        categoryScroll.setFillViewport(true);
        categoryScroll.setVerticalScrollBarEnabled(false);
        categoryScroll.setScrollbarFadingEnabled(false);
        LinearLayout side = new LinearLayout(this);
        categoryScroll.setClipToPadding(false);
        categoryScroll.setRotation(-1.5f);
        side.setPadding(dp(11), dp(6), dp(11), dp(6));
        side.setOrientation(LinearLayout.VERTICAL);
        side.setGravity(Gravity.CENTER_VERTICAL);
        categoryScroll.addView(side, new ScrollView.LayoutParams(
                ScrollView.LayoutParams.MATCH_PARENT, ScrollView.LayoutParams.WRAP_CONTENT));
        LinearLayout.LayoutParams categoryParams = new LinearLayout.LayoutParams(dp(248), LinearLayout.LayoutParams.MATCH_PARENT);
        body.addView(categoryScroll, categoryParams);
        settingsPanel = new LinearLayout(this);
        settingsPanel.setOrientation(LinearLayout.VERTICAL);
        settingsPanel.setPadding(dp(12), 0, dp(12), 0);
        LinearLayout.LayoutParams panelParams = new LinearLayout.LayoutParams(0,
                LinearLayout.LayoutParams.MATCH_PARENT, 1);
        panelParams.leftMargin = dp(16);
        body.addView(settingsPanel, panelParams);

        for (int i = 0; i < categories.length; i++) {
            final int index = i;
            Button category = new Button(this) {
                final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
                final Path shape = new Path();
                @Override protected void onDraw(Canvas c) {
                    super.onDraw(c);
                    c.save();
                    c.translate(dp(31), (getHeight()-dp(31))/2f);
                    c.scale(dp(29)/32f, dp(29)/32f);
                    c.skew(-.09f, 0);
                    p.setColor(isSelected() ? RED : Color.WHITE);
                    p.setStyle(Paint.Style.FILL);
                    shape.reset();
                    switch (index) {
                        case 0:
                            p.setStyle(Paint.Style.STROKE);
                            p.setStrokeWidth(3.5f);
                            c.drawRect(1, 4, 31, 24, p);
                            c.drawLine(8, 30, 24, 30, p);
                            break;
                        case 1:
                            for (int j=0; j<3; j++) c.drawRect(2+j*11, 18-j*8, 10+j*11, 30, p);
                            break;
                        case 2:
                            shape.moveTo(13,0); shape.lineTo(17,12); shape.lineTo(29,16);
                            shape.lineTo(17,20); shape.lineTo(13,32); shape.lineTo(9,20);
                            shape.lineTo(-2,16); shape.lineTo(9,12); shape.close();
                            c.drawPath(shape,p);
                            c.drawCircle(27,4,3,p);
                            break;
                        case 3:
                            for (int j=0;j<4;j++) {
                                int l = (j%2)*17, t = (j/2)*17;
                                c.drawRect(l,t,l+13,t+13,p);
                            }
                            break;
                        case 4:
                            shape.moveTo(5,1); shape.lineTo(31,16); shape.lineTo(5,31);
                            shape.close(); c.drawPath(shape,p);
                            break;
                        case 5:
                            c.drawRoundRect(-2,5,34,27,8,8,p);
                            p.setColor(isSelected() ? Color.WHITE : Color.BLACK);
                            c.drawRect(3,14,15,18,p); c.drawRect(7,10,11,22,p);
                            c.drawCircle(22,18,2.4f,p); c.drawCircle(27,13,2.4f,p);
                            break;
                    }
                    c.restore();
                }
            };
            category.setText(categories[i]);
            category.setAllCaps(false);
            category.setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX, dp(27));
            category.setTypeface(android.graphics.Typeface.DEFAULT_BOLD, android.graphics.Typeface.BOLD_ITALIC);
            category.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
            category.setPadding(dp(80), 0, dp(14), dp(3));
            category.setSingleLine(true);
            category.setTextScaleX(Math.min(1f, dp(118)/category.getPaint().measureText(categories[i])));
            category.setFocusable(false);
            new P5Feedback.Press(category);
            category.setOnClickListener(v -> {
                if (selectedCategory == index && cheats == null) return;
                selectCategory(index);
            });
            LinearLayout.LayoutParams catParams = new LinearLayout.LayoutParams(-1, dp(50));
            catParams.bottomMargin = dp(9);
            side.addView(category, catParams);
            categoryButtons.add(category);
        }

        LinearLayout footer = new LinearLayout(this);
        footer.setGravity(Gravity.CENTER_VERTICAL);
        hints = new P5Views.ControllerHintBar(this);
        hints.setSplitHints(new String[]{"L1/R1", "◀▶"}, new String[]{t("Categorías", "Categories"), t("AJUSTAR", "ADJUST")},
                new String[]{"↑↓"}, new String[]{t("Opciones", "Options")});
        hints.setVisibility(View.INVISIBLE);
        P5Views.setControllerModeActive(false);
        footer.addView(hints, new LinearLayout.LayoutParams(0, dp(36), 1));
        saveButton = new SaveKey();
        saveButton.setRotation(-1.5f);
        saveButton.setTag(new P5Feedback.Press(saveButton, true));
        saveButton.setOnClickListener(v -> saveSettings(false));
        footer.addView(saveButton, buttonParams(212, 66));
        root.addView(footer);

        FrameLayout.LayoutParams full = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT);
        frame.addView(root, full);
        sectionBar=new SectionBar();
        FrameLayout.LayoutParams nav=new FrameLayout.LayoutParams(-1,dp(51));
        nav.setMargins(dp(342),dp(10),dp(44),0);
        frame.addView(sectionBar,nav);
        setContentView(frame);
        refreshCategories();
        showCategory();
        focusWhenReady(saveButton);
    }

    final class SaveKey extends Button {
        final Paint ink = new Paint(Paint.ANTI_ALIAS_FLAG);
        final Path path = new Path();
        float down;

        SaveKey() {
            super(PauseActivity.this);
            setAllCaps(false);
            setText(t("Guardar", "Save"));
            setAccessibilityLiveRegion(ACCESSIBILITY_LIVE_REGION_POLITE);
            setTypeface(android.graphics.Typeface.DEFAULT_BOLD, android.graphics.Typeface.BOLD_ITALIC);
            setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX, dp(24));
            setTextColor(Color.WHITE);
            setBackground(null);
            setStateListAnimator(null);
            setGravity(Gravity.CENTER);
            setPadding(0,dp(2),dp(7),dp(14));
        }

        void refreshLabel() {
            setText(original.equals(config) ? t("Guardar", "Save") : t("Sin guardar", "Unsaved"));
        }

        @Override public boolean performClick() {
            android.animation.ValueAnimator press = android.animation.ValueAnimator.ofFloat(1f, 0f);
            press.setDuration(135);
            press.addUpdateListener(a -> { down = (float)a.getAnimatedValue(); invalidate(); });
            press.start();
            return super.performClick();
        }

        @Override protected void drawableStateChanged() { super.drawableStateChanged(); invalidate(); }

        @Override protected void onDraw(Canvas c) {
            int w = getWidth(), h = getHeight(), skew = dp(15);
            float push = isPressed() ? 1f : down;
            // The foot stays planted. The face and label travel together.
            P5Theme.setSlantedQuad(path, dp(3), dp(10), w, h, skew, skew);
            ink.setColor(0xff100c12);
            c.drawPath(path, ink);
            P5Theme.setSlantedQuad(path, dp(4), dp(9), w-dp(4), h-dp(4), skew, skew);
            ink.setColor(0xff8d0015);
            c.drawPath(path, ink);
            c.save();
            c.translate(dp(3)*push, dp(9)*push);
            P5Theme.setSlantedQuad(path, dp(2), dp(2), w-dp(9), h-dp(14), skew, skew);
            ink.setColor(push > .5f ? 0xffcd001d : 0xfff0062a);
            c.drawPath(path, ink);
            ink.setStyle(Paint.Style.STROKE);
            ink.setStrokeWidth(dp(3));
            ink.setColor(isActivated() ? YELLOW : 0xff110b12);
            c.drawPath(path, ink);
            ink.setStyle(Paint.Style.FILL);
            ink.setColor(0xffff7885);
            c.drawRect(skew+dp(2),dp(4),w-dp(12),dp(6),ink);
            super.onDraw(c);
            c.restore();
        }
    }

    static final String CHEATS = "NX_P5R_CHEATS";
    boolean cheatsEnabled() { return "1".equals(config.get(CHEATS)); }

    boolean setCheatMode(String value) {
        File file = new File(Launcher.dataDir(), "config.txt");
        Map<String,String> disk = Launcher.readConfig(file);
        if ("0".equals(value) && !CheatPanel.stopEffects()) {
            Toast.makeText(this, "未能关闭效果，请稍后重试", Toast.LENGTH_LONG).show();
            return false;
        }
        disk.put(CHEATS, value);
        if (!Launcher.writeConfig(file, disk)) {
            Toast.makeText(this, t("Error", "Could not save settings"), Toast.LENGTH_SHORT).show();
            return false;
        }
        original.put(CHEATS, value);
        config.put(CHEATS, value);
        if (cheatEntry != null) cheatEntry.setBackground(keyFace(cheatsEnabled()));
        refreshCategories();
        return true;
    }

    void selectCategory(int index) {
        cheats = null;
        subPage = 0;
        P5Feedback.tab(this);
        selectedCategory = index;
        refreshCategories();
        showCategory();
        scrollCategoryIntoView(categoryButtons.get(index));
        focusFirstSetting();
    }

    void refreshCategories() {
        for (int i = 0; i < categoryButtons.size(); i++) {
            Button tab = categoryButtons.get(i);
            boolean selected = i == selectedCategory;
            tab.setSelected(selected);
            tab.setTextColor(selected ? Color.BLACK : Color.WHITE);
            tab.setBackground(selected ? slab(Color.WHITE, true) : slab(0xe5110e13, false));
            if (selected) tab.setShadowLayer(0,0,0,0);
            else tab.setShadowLayer(1, dp(2), dp(3), Color.BLACK);
            tab.setRotation(selected ? -2.5f : 0f);
            tab.animate().translationX(selected ? dp(6) : 0).setDuration(120).start();
        }
    }

    void showCategory() {
        categoryScroll.setVisibility(View.VISIBLE);
        ((View) saveButton.getParent()).setVisibility(cheats == null ? View.VISIBLE : View.GONE);
        sectionBar.removeAllViews();
        sectionBar.setVisibility(View.GONE);
        settingsPanel.setPadding(dp(12),0,dp(12),0);
        settingsPanel.removeAllViews();
        optionScroll = new ScrollView(this);
        optionScroll.setFillViewport(true);
        LinearLayout rows = new LinearLayout(this);
        rows.setOrientation(LinearLayout.VERTICAL);
        boolean hasTabs = selectedCategory==0 || selectedCategory==3;
        rows.setGravity(hasTabs ? Gravity.TOP : Gravity.CENTER_VERTICAL);
        if (hasTabs) rows.setPadding(0,dp(10),0,0);
        rows.setTranslationX(dp(15));
        rows.setAlpha(.5f);
        rows.animate().translationX(0).alpha(1).setDuration(135)
                .setInterpolator(new android.view.animation.DecelerateInterpolator()).start();
        verticalNavigation.clear();
        if (cheats == null) verticalNavigation.add(saveButton);

        if (bookmarkButton != null) verticalNavigation.add(bookmarkButton);
        optionButtons.clear();
        firstOptionButton = null;
        if (cheats != null) {
            optionScroll = null;
            cheats.populate(settingsPanel);
            return;
        } else {
            if (selectedCategory == 0) tabs(t("ESCALADO","SCALING"), t("MEJORA","ENHANCE"), t("ENCUADRE","FRAMING"));
            if (selectedCategory == 3) tabs("按键布局", "视角与灵敏度");
            if (selectedCategory == 5) controllerRows(rows);
        }
        for (final Launcher.Option choice : choices) if (cheats == null && visible(choice)) {
            if (choice.key.equals(CHEATS)) addCheatEntry(rows);
            if (choice.key.equals("NX_TOUCH_HIDE")) addControlsPositionRow(rows);
            LinearLayout row = new LinearLayout(this);
            row.setGravity(Gravity.CENTER_VERTICAL);
            divider(rows);
            row.setPadding(dp(24), 0, dp(7), 0);
            LinearLayout labelBox = new LinearLayout(this);
            labelBox.setOrientation(LinearLayout.VERTICAL);
            TextView label = text(t(choice.es, choice.en), Color.BLACK, 20, true);
            label.setTypeface(P5Theme.condensedBold());
            labelBox.addView(label);
            if ("NX_CAMERA_SENSITIVITY".equals(choice.key) || "NX_TOUCH_CAMERA_SENS".equals(choice.key)) {
                labelBox.addView(text(t(choice.descEs, choice.descEn), 0xff615b60, 11, false));
            } else if (restartsOnLaunch(choice)) {
                labelBox.addView(text(t("REINICIAR PARA APLICAR", "RESTART TO APPLY"), 0xff615b60, 11, false));
            }
            row.addView(labelBox, new LinearLayout.LayoutParams(0, -2, 0.38f));
            View value = optionControl(choice);
            value.setContentDescription(t(choice.es, choice.en) + " " + choiceLabel(choice));
            if ("NX_MALI_LOW_SHADOWS".equals(choice.key) && !"1".equals(config.get("NX_SHADOWS"))) {
                value.setEnabled(false);
                value.setAlpha(0.4f);
            }
            optionButtons.put(choice.key, value);
            if (firstOptionButton == null && value.isEnabled()) firstOptionButton = value;
            verticalNavigation.add(value);
            row.addView(value, new LinearLayout.LayoutParams(0, dp(48), 0.62f));
            LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(-1, dp(selectedCategory == 3 || selectedCategory == 1 ? 51 : 63));

            rows.addView(row, params);
            if ("NX_CAMERA_SENSITIVITY".equals(choice.key) || "NX_TOUCH_CAMERA_SENS".equals(choice.key)) refreshWheel();
        }
        if (selectedCategory == 4) {
            Button logs = actionButton(t("EXPORTAR", "EXPORT LOGS"), false);
            logs.setOnClickListener(v -> Launcher.exportGameLogs(this, original));
            actionRow(rows, t("Registros de depuración", "Debug Logs"), logs);
        }
        Button reset = actionButton(t("Restaurar valores", "Restore defaults"), false);
        reset.setOnClickListener(v -> Launcher.confirmPageReset(this, this::resetPage));
        actionRow(rows, t("Página actual", "Current page"), reset);
        refreshLayout();
        optionScroll.addView(rows);
        settingsPanel.addView(optionScroll, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1));
    }

    void register(View button) {
        if (firstOptionButton == null) firstOptionButton = button;
        verticalNavigation.add(button);
    }

    // Navigation stays on the header layer, independent from both scrolling panes.
    final class SectionBar extends LinearLayout {
        final Paint ink = new Paint(Paint.ANTI_ALIAS_FLAG);
        final Path paper = new Path();
        SectionBar() {
            super(PauseActivity.this);
            setWillNotDraw(false);
            setGravity(Gravity.CENTER_VERTICAL);
            setPadding(dp(17),dp(3),dp(19),dp(6));
        }
        @Override protected void onDraw(Canvas c) {
            float w=getWidth(), h=getHeight();
            ink.setColor(0xffda0029);
            P5Theme.setSlantedQuad(paper,dp(13),dp(6),w,h,dp(17),dp(12));
            c.drawPath(paper,ink);
            ink.setColor(0xff100e12);
            P5Theme.setSlantedQuad(paper,0,0,w-dp(6),h-dp(4),dp(16),dp(15));
            c.drawPath(paper,ink);
        }
        int current;
        void setIndex(int selected) {
            current=selected;
            invalidate();
        }
        @Override protected void dispatchDraw(Canvas c) {
            for (int i=0;i<getChildCount();i++) {
                View key=getChildAt(i);
                if (i!=current && !key.isPressed() && !key.isActivated()) continue;
                ink.setColor(key.isActivated()?YELLOW:0xffdf0029);
                P5Theme.setSlantedQuad(paper,key.getLeft(),key.getTop(),key.getRight(),key.getBottom(),dp(11),dp(11));
                c.drawPath(paper,ink);
            }
            super.dispatchDraw(c);
        }
    }

    final class SectionKey extends TextView {
        SectionKey(String title) {
            super(PauseActivity.this);
            setGravity(Gravity.CENTER);
            setTypeface(android.graphics.Typeface.DEFAULT_BOLD,android.graphics.Typeface.BOLD_ITALIC);
            setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX,dp(20));
            setText(title);
            setTextColor(Color.WHITE);
            setSingleLine();
            setIncludeFontPadding(false);
            setFocusable(true);
            setFocusableInTouchMode(false);
        }
        @Override protected void onSizeChanged(int w,int h,int oldW,int oldH) {
            setTextScaleX(1f);
            if (w>0) setTextScaleX(Math.min(1f,Math.max(.5f,(w-dp(15))/getPaint().measureText(getText().toString()))));
        }
        @Override protected void drawableStateChanged() {
            super.drawableStateChanged();
            setTextColor(isActivated()?Color.BLACK:Color.WHITE);
            if (sectionBar!=null) sectionBar.invalidate();
        }
    }

    void sections(String[] names,int selected,java.util.function.IntConsumer choose) {
        sectionBar.setVisibility(View.VISIBLE);
        for (int i=0;i<names.length;i++) {
            int index=i;
            SectionKey tab=new SectionKey(names[i]);
            tab.setOnClickListener(v->choose.accept(index));
            if (cheats==null) register(tab);
            sectionBar.addView(tab,new LinearLayout.LayoutParams(0,-1,names.length>4 && names[i].length()>3?1.5f:1f));
        }
        sectionBar.setIndex(selected);
    }

    void tabs(String... names) {
        sections(names,subPage,index->{
            if (subPage==index) return;
            subPage=index;
            P5Feedback.tab(this);
            showCategory();
            if (controllerMode()) focusFirstSetting();
        });
    }

    void actionRow(LinearLayout rows, String title, Button button) {
        divider(rows);
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(24),0,dp(8),0);
        row.addView(text(title,Color.BLACK,18,true),new LinearLayout.LayoutParams(0,-2,1));
        row.addView(button,new LinearLayout.LayoutParams(dp(210),dp(44)));
        register(button);
        rows.addView(row,new LinearLayout.LayoutParams(-1,dp(55)));
    }

    Button cheatEntry;
    void addCheatEntry(LinearLayout rows) {
        cheatEntry=actionButton(t("Entrar","Enter"), cheatsEnabled());
        cheatEntry.setFocusableInTouchMode(false);
        actionRow(rows,t("Trucos","Cheats"),cheatEntry);
        rows.getChildAt(rows.getChildCount()-1).setOnClickListener(v->cheatEntry.performClick());
        cheatEntry.setOnClickListener(v -> {
            if (cheatsEnabled()) openCheats();
            else P5Views.showPickerDialog(this,t("¿Activar trucos?","Enable Cheat Mode?"),
                    new String[]{t("Aceptar","OK"), t("Cancelar","Cancel")},0,
                    i -> { if (i == 0 && setCheatMode("1")) openCheats(); });
        });
    }

    void openCheats() {
        P5Feedback.tab(this);
        cheats = new CheatPanel(this);
        showCategory();
        if (controllerMode()) focusFirstSetting();
    }

    void controllerRows(LinearLayout rows) {
        List<InputDevice> devices = ControllerStyles.connected(this);
        if (devices.isEmpty()) devices.add(null);
        String[] labels = {t("Automático","Automatic"),"Switch","Xbox","PS4","PS5",t("Teclado","Keyboard")};
        for (InputDevice device : devices) {
            String title = t("Tipo de mando","Controller Type");
            Button pick = actionButton(labels[ControllerStyles.preference(this,device)+1]+" ▾", false);
            pick.setOnClickListener(v -> P5Views.showPickerDialog(this,device == null ? title : device.getName(),
                    labels,ControllerStyles.preference(this,device)+1, index -> {
                        ControllerStyles.save(this,device,index-1);
                        pick.setText(labels[index]+" ▾");
                    }));
            actionRow(rows,title+(device == null ? "" : " · "+device.getName()),pick);
        }
    }

    void divider(LinearLayout rows) {
        if (rows.getChildCount() == 0) return;
        View line = new View(this);
        line.setBackgroundColor(0x48251b1d);
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(-1, dp(1));
        params.setMargins(dp(22),0,dp(9),0);
        rows.addView(line,params);
    }

    void addControlsPositionRow(LinearLayout rows) {
        divider(rows);
        LinearLayout row = new LinearLayout(this);

        row.setPadding(dp(22), 0, dp(14), 0);
        row.setGravity(Gravity.CENTER_VERTICAL);
        TextView label = text(t("Posición de controles táctiles", "On-Screen Controls Layout"), Color.BLACK, 20, true);
        row.addView(label, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        Button edit = actionButton(t("EDITAR", "EDIT LAYOUT"), true);
        edit.setOnClickListener(v -> {
            if (!controllerMode()) P5Feedback.confirm(this);
            edit.postDelayed(() -> startActivityForResult(new Intent(this, ControlsEditor.class)
                    .putExtra("edit_deck", TouchDeck.active(config))
                    .putExtra("camera_mode",config.get("NX_CAMERA_MODE")).putExtra("use_game_frame", true), EDIT_LAYOUT), 85);
        });
        register(edit);
        row.addView(edit, new LinearLayout.LayoutParams(dp(170), dp(40)));
        rows.addView(row, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(52)));
    }

    private static final int EDIT_LAYOUT = 101;
    private static native void refreshTouchLayout();

    private static boolean layoutKey(String key) {
        return key.equals("NX_P5R_PAD_STYLE") || key.equals("NX_DECK_ID") || key.startsWith("NX_DECK_NAME_")
                || key.equals("NX_TOUCH_LAYOUT") || key.startsWith("NX_TOUCH_LAYOUT_") || key.startsWith("NX_CAMERA_WHEEL_");
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != EDIT_LAYOUT || result != RESULT_OK) return;
        Map<String,String> disk = Launcher.readConfig(new File(Launcher.dataDir(), "config.txt"));
        // Keep unrelated edits pending, including changes to camera mode.
        config.keySet().removeIf(PauseActivity::layoutKey);
        original.keySet().removeIf(PauseActivity::layoutKey);
        for (Map.Entry<String,String> entry : disk.entrySet()) {
            if (!layoutKey(entry.getKey())) continue;
            config.put(entry.getKey(), entry.getValue());
            original.put(entry.getKey(), entry.getValue());
        }
        applyLayout();
        showCategory();
        saveButton.refreshLabel();
    }

    private void applyLayout() {
        String id = TouchDeck.active(config);
        String wheel = "NX_CAMERA_WHEEL_" + id;
        updateRuntimeOption("NX_DECK_ID", id);
        updateRuntimeOption("NX_P5R_PAD_STYLE", PadStyle.current(config));
        updateRuntimeOption(wheel, config.getOrDefault(wheel, ""));
        updateRuntimeOption("NX_TOUCH_LAYOUT", config.getOrDefault("NX_TOUCH_LAYOUT", ""));
        refreshTouchLayout();
    }

    boolean restartsOnLaunch(Launcher.Option choice) {
        String key = choice.key;
        return !(CHEATS.equals(key) || "NX_GAMEPAD_LAYOUT".equals(key) || "NX_SHOW_FPS".equals(key)
                || "NX_P5R_PAD_STYLE".equals(key) || key.startsWith("NX_TOUCH_") || "NX_STICK_SENSITIVITY".equals(key)
                || "NX_CAMERA_SENSITIVITY".equals(key) || "NX_CAMERA_MODE".equals(key) || "NX_FPS_CAP".equals(key)
                || "GRAPHICS".equals(key) || "NX_MAX_ANISO".equals(key)
                || "NX_SHADOWS".equals(key) || "NX_DISABLE_BLOOM".equals(key)
                || "NX_FXAA".equals(key) || "NX_COLOR_PROFILE".equals(key)
                || key.startsWith("SHARPEN_") || "NX_STRETCH".equals(key));
    }

    int currentChoiceIndex(Launcher.Option choice) {
        String current = config.get(choice.key);
        if (current == null && choice.key.equals("SHARPEN_MODE"))
            current = "1".equals(config.get("NX_FSR")) ? "fsr" : "1".equals(config.get("NX_CAS")) ? "cas" : "off";
        if (current == null && "NX_TOUCH_CAMERA_SENS".equals(choice.key)) current = "375";
        for (int i = 0; i < choice.values.length; i++) if (choice.values[i].equals(current)) return i;
        return choice.pick;
    }

    final class OptionStrip extends LinearLayout {
        final Launcher.Option choice;
        OptionStrip(Launcher.Option item, String[] labels) {
            super(PauseActivity.this);
            choice = item;
            setFocusable(true);
            setFocusableInTouchMode(true);
            setDescendantFocusability(FOCUS_BLOCK_DESCENDANTS);
            for (int i = 0; i < labels.length; i++) {
                int index = i;
                Button key = new Button(getContext());
                key.setText(labels[i]);
                key.setAllCaps(false);
                key.setSingleLine(true);
                key.setPadding(0, 0, dp(3), dp(4));
                key.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
                key.setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX, dp(labels.length >= 5 ? 14 : 16));
                key.setTag(new P5Feedback.Press(key));
                key.setOnClickListener(v -> {
                    if (index != currentChoiceIndex(choice)) {
                        P5Feedback.tick(getContext());
                        selectChoice(choice, index);
                    }
                });
                addView(key, new LinearLayout.LayoutParams(0, -1, 1));
            }

            update();
        }
        @Override public void setEnabled(boolean enabled) {
            super.setEnabled(enabled);
            for (int i = 0; i < getChildCount(); i++) getChildAt(i).setEnabled(enabled);
        }
        void update() {
            if (hasFocus()) updateHighlight();
            int active = currentChoiceIndex(choice);
            for (int i = 0; i < getChildCount(); i++) {
                Button b = (Button)getChildAt(i);
                b.setSelected(i == active);
                b.setTextColor(Color.WHITE);
                b.setBackground(keyFace(i == active));
            }
        }
        @Override protected void onSizeChanged(int w, int h, int oldW, int oldH) {
            super.onSizeChanged(w,h,oldW,oldH);
            for (int i=0; i<getChildCount(); i++) {
                Button b = (Button)getChildAt(i);
                b.setTextScaleX(1);
                b.setTextScaleX(Math.min(1f,(w/(float)getChildCount()-dp(14))/b.getPaint().measureText(b.getText().toString())));
            }
        }
        void step(int delta) {
            if (!isEnabled()) return;
            int next = (currentChoiceIndex(choice) + delta + getChildCount()) % getChildCount();
            P5Feedback.tick(getContext());
            selectChoice(choice, next);
            ((P5Feedback.Press)getChildAt(next).getTag()).pulse();
        }
        void cycle() { step(1); }
    }

    android.graphics.drawable.Drawable keyFace(boolean active) {
        return new android.graphics.drawable.Drawable() {
            final Paint ink = new Paint(Paint.ANTI_ALIAS_FLAG);
            final Path path = new Path();
            @Override public boolean isStateful() { return true; }
            @Override protected boolean onStateChange(int[] state) { invalidateSelf(); return true; }
            @Override public void draw(Canvas c) {
                boolean pressed = false;
                boolean focused = false;
                for (int s : getState()) {
                    if (s == android.R.attr.state_pressed) pressed = true;
                    if (s == android.R.attr.state_activated) focused = true;
                }
                int w = getBounds().width(), h = getBounds().height(), skew = dp(6);
                P5Theme.setSlantedQuad(path, dp(3), dp(6), w, h, skew, skew);
                ink.setColor(Color.BLACK);
                c.drawPath(path, ink);
                int y = pressed ? dp(4) : dp(1);
                P5Theme.setSlantedQuad(path, 0, y, w-dp(3), h-dp(5)+y, skew, skew);
                ink.setColor(focused ? YELLOW : active ? Color.BLACK : 0xff171419);
                c.drawPath(path, ink);
                int edge = focused ? dp(3) : active ? dp(2) : dp(1);
                P5Theme.setSlantedQuad(path, edge, y+edge, w-dp(3)-edge, h-dp(5)+y-edge, skew, skew);
                ink.setColor(active || pressed ? 0xffed0024 : 0xff302c32);
                c.drawPath(path, ink);
            }
            @Override public void setAlpha(int a) {}
            @Override public void setColorFilter(android.graphics.ColorFilter f) { ink.setColorFilter(f); }
            @Override public int getOpacity() { return android.graphics.PixelFormat.TRANSLUCENT; }
        };
    }

    View optionControl(Launcher.Option choice) {
        if ("NX_P5R_PAD_STYLE".equals(choice.key)) {
            Button b = actionButton(TouchDeck.displayName(config, TouchDeck.active(config)) + " ▾", false);
            b.setOnClickListener(v -> {
                List<String> ids = TouchDeck.ids(config);
                String[] names = new String[ids.size()];
                for (int i=0;i<ids.size();i++) names[i]=TouchDeck.displayName(config,ids.get(i));
                P5Views.showPickerDialog(this,t(choice.es,choice.en),names,ids.indexOf(TouchDeck.active(config)),i -> {
                    try {
                        TouchDeck.load(config, ids.get(i)).save(config);
                        showCategory();
                        saveButton.refreshLabel();
                    } catch (IllegalArgumentException e) { Toast.makeText(this,"布局数据无效",Toast.LENGTH_SHORT).show(); }
                }, 1 + choice.values.length);
            });
            return b;
        }
        String[] labels = new String[choice.values.length];
        int longest = 0;
        android.graphics.Paint measure = new android.graphics.Paint();
        measure.setTypeface(P5Theme.condensedBold());
        measure.setTextSize(dp(labels.length >= 5 ? 12 : 13));
        for (int i = 0; i < labels.length; ++i) {
            labels[i] = Lang.t(choice.labelsEs[i], choice.labelsEn[i]);
            longest = Math.max(longest, (int) measure.measureText(labels[i]));
        }
        int width = Math.round((getResources().getDisplayMetrics().widthPixels - dp(354)) * 0.62f);
        if (labels.length <= 7 && ("NX_FPS_CAP".equals(choice.key) || "RESOLUTION".equals(choice.key) || (longest + dp(9)) * labels.length <= width)) {
            return new OptionStrip(choice, labels);
        }
        Button picker = actionButton(choiceLabel(choice) + "   ▾", false);
        picker.setOnClickListener(v -> P5Views.showPickerDialog(this, t(choice.es, choice.en),
                labels, currentChoiceIndex(choice), index -> selectChoice(choice, index)));
        return picker;
    }

    void refreshValue(Launcher.Option choice) {
        View view = optionButtons.get(choice.key);
        if (view == null) return;
        if (view instanceof OptionStrip)
            ((OptionStrip) view).update();
        else ((Button) view).setText(choiceLabel(choice) + "   ▾");
        view.setContentDescription(t(choice.es, choice.en) + " " + choiceLabel(choice));
    }

    private void refreshWheel() {
        View wheel = optionButtons.get("NX_CAMERA_SENSITIVITY");
        if (wheel == null) return;
        String mode = config.get("NX_CAMERA_MODE");
        boolean enabled = "float".equals(mode) || "fixed".equals(mode);
        wheel.setEnabled(enabled);
        ((View)wheel.getParent()).setAlpha(enabled ? 1f : 0.4f);
        View touch = optionButtons.get("NX_TOUCH_CAMERA_SENS");
        if (touch != null) {
            touch.setEnabled(!enabled);
            ((View)touch.getParent()).setAlpha(enabled ? 0.4f : 1f);
        }
    }

    private void resetPage() {
        if (selectedCategory == 4 && cheatsEnabled() && !setCheatMode("0")) return;
        for (Launcher.Option choice : choices) {
            if (!visible(choice) || CHEATS.equals(choice.key)) continue;
            if ("NX_P5R_PAD_STYLE".equals(choice.key)) {
                TouchDeck.preset("xbox", false).save(config);
            } else {
                applyChoice(choice, choice.defaultPick);
            }
        }
        if (selectedCategory == 5) ControllerStyles.resetVisible(this);
        showCategory();
        saveButton.refreshLabel();
    }

    void selectChoice(Launcher.Option choice, int index) {
        if (("NX_CAMERA_SENSITIVITY".equals(choice.key) || "NX_TOUCH_CAMERA_SENS".equals(choice.key))
                && !optionButtons.get(choice.key).isEnabled()) return;
        if (index == currentChoiceIndex(choice)) return;
        if (CHEATS.equals(choice.key) && !setCheatMode(choice.values[index])) {
            refreshValue(choice);
            return;
        }
        applyChoice(choice, index);
    }

    private void applyChoice(Launcher.Option choice, int index) {
        config.put(choice.key, choice.values[index]);
        if ("NX_CAMERA_MODE".equals(choice.key)) refreshWheel();
        if (choice.key.startsWith("SHARPEN_")) {
            if (!config.containsKey("SHARPEN_MODE"))
                config.put("SHARPEN_MODE","1".equals(config.get("NX_FSR"))?"fsr":"1".equals(config.get("NX_CAS"))?"cas":"off");
            Launcher.applySharpening(config);
        }
        if ("NX_ULTRAWIDE".equals(choice.key) && "1".equals(config.get(choice.key))) {
            config.put("NX_STRETCH", "0");
        } else if ("NX_STRETCH".equals(choice.key) && "1".equals(config.get(choice.key))) {
            config.put("NX_ULTRAWIDE", "0");
        }
        if ("RESOLUTION".equals(choice.key)) {
            Launcher.applyResolutionConfig(config);
        } else if ("GRAPHICS".equals(choice.key)) {
            config.remove("NX_LOD_BIAS");
            String preset = config.get(choice.key);
            if ("low".equals(preset)) config.put("NX_LOD_BIAS", "1");
            else if ("medium".equals(preset)) config.put("NX_LOD_BIAS", "0.5");
            else if ("sharp".equals(preset)) config.put("NX_LOD_BIAS", "-0.5");
        }
        refreshValue(choice);
        if ("NX_STRETCH".equals(choice.key) || "NX_ULTRAWIDE".equals(choice.key)) {
            for (Launcher.Option sibling : choices)
                if ("NX_STRETCH".equals(sibling.key) || "NX_ULTRAWIDE".equals(sibling.key)) refreshValue(sibling);
        }
        if ("NX_SHADOWS".equals(choice.key)) {
            View quality = optionButtons.get("NX_MALI_LOW_SHADOWS");
            if (quality != null) {
                boolean enabled = "1".equals(config.get("NX_SHADOWS"));
                quality.setEnabled(enabled);
                quality.setAlpha(enabled ? 1f : 0.4f);
            }
        }
        saveButton.refreshLabel();
    }

    void leaveSettings() {
        if (cheats != null) { cheats.up(); return; }
        if (original.equals(config)) { finish(); return; }
        P5Views.showPickerDialog(this, t("Cambios sin guardar", "Unsaved changes"),
                new String[]{t("Guardar", "Save"), t("Descartar", "Discard changes"), t("Cancelar", "Cancel")}, 0,
                i -> { if (i == 0) saveSettings(true); else if (i == 1) finish(); });
    }

    void saveSettings(boolean leave) {
        if (!original.equals(config) && !persist()) return;
        // Legacy aliases may still be active in the native environment.
        if (!java.util.Objects.equals(original.get("NX_TOUCH_HIDE"), config.get("NX_TOUCH_HIDE"))) {
            updateRuntimeOption("NX_TOUCH_SHOW", config.getOrDefault("NX_TOUCH_SHOW","1"));
            updateRuntimeOption("NX_TOUCH_OPACITY", config.getOrDefault("NX_TOUCH_OPACITY","100"));
        }
        boolean sharpenChanged = false;
        for (Launcher.Option choice : choices) {
            if (java.util.Objects.equals(original.get(choice.key), config.get(choice.key))) continue;
            if (choice.key.startsWith("SHARPEN_")) { sharpenChanged = true; continue; }
            if (!restartsOnLaunch(choice)) applyRuntimeOption(choice.key);
        }
        for (String key : new String[]{"NX_DECK_ID", "NX_TOUCH_LAYOUT", "NX_P5R_PAD_STYLE", "NX_TOUCH_SIZE"}) {
            if (!java.util.Objects.equals(original.get(key), config.get(key))) {
                applyLayout();
                break;
            }
        }
        if (sharpenChanged) {
            for (String key : new String[]{"NX_CAS", "NX_FSR", "NX_CAS_STRENGTH", "NX_FSR_SHARP"})
                updateRuntimeOption(key, config.get(key));
        }
        original.clear();
        original.putAll(config);
        if (leave) { finish(); return; }
        saveButton.refreshLabel();
    }

    String choiceLabel(Launcher.Option choice) {
        int index = currentChoiceIndex(choice);
        return Lang.t(choice.labelsEs[index], choice.labelsEn[index]);
    }

    boolean persist() {
        File dir = Launcher.dataDir();
        if (!dir.exists()) dir.mkdirs();
        Map<String,String> disk = Launcher.readConfig(new File(dir, "config.txt"));
        for (Map.Entry<String,String> e : disk.entrySet())
            if (java.util.Objects.equals(original.get(e.getKey()),config.get(e.getKey())))
                config.put(e.getKey(),e.getValue());
        TouchDeck.setHidden(config, "1".equals(config.get("NX_TOUCH_HIDE")));
        boolean hasResolution = config.containsKey("RESOLUTION");
        if (hasResolution) Launcher.applyResolutionConfig(config);
        boolean saved = (!hasResolution || Launcher.syncNative3DBootConfig(config))
                && Launcher.writeConfig(new File(dir, "config.txt"), config);
        if (!saved) Toast.makeText(this, t("No se pudo guardar la configuración", "Could not save settings"),
                Toast.LENGTH_SHORT).show();
        return saved;
    }

    static native boolean saveBookmark();

    void confirmBookmark() {
        if (new File(getFilesDir(), "p5r-bookmark.bin").isFile()) {
            new AlertDialog.Builder(this)
                    .setMessage(t("¿Sobrescribir el marcador existente?", "Overwrite the existing bookmark?"))
                    .setNegativeButton(android.R.string.cancel, null)
                    .setPositiveButton(android.R.string.ok, new DialogInterface.OnClickListener() {
                        @Override public void onClick(DialogInterface dialog, int which) { writeBookmark(); }
                    })
                    .show();
        } else writeBookmark();
    }

    void writeBookmark() {
        boolean saved = saveBookmark();
        Toast.makeText(this, saved ? t("Marcador guardado", "Bookmark saved")
                : t("No se pudo guardar el marcador", "Could not save bookmark"), Toast.LENGTH_SHORT).show();
    }

    static native void updateRuntimeOption(String key, String value);

    void applyRuntimeOption(String key) {
        if ("NX_GAMEPAD_LAYOUT".equals(key)) P5Views.setXboxGamepadLayout("1".equals(config.get(key)));
        if ("GRAPHICS".equals(key)) {
            updateRuntimeOption("NX_LOD_BIAS", config.getOrDefault("NX_LOD_BIAS", "0"));
        } else {
            updateRuntimeOption(key, config.get(key));
        }
    }

    void showHints(boolean visible) {
        if (hints == null || controllerMode() == visible) return;
        hints.setVisibility(visible ? View.VISIBLE : View.INVISIBLE);
        updateHighlight();
        P5Views.setControllerModeActive(visible);
    }

    @Override public boolean dispatchTouchEvent(MotionEvent event) {
        if (event.getActionMasked() == MotionEvent.ACTION_DOWN) showHints(false);
        return super.dispatchTouchEvent(event);
    }

    @Override public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (event.isFromSource(InputDevice.SOURCE_JOYSTICK) && event.getDevice() != null
                && (Math.abs(event.getAxisValue(MotionEvent.AXIS_X)) > 0.55f
                || Math.abs(event.getAxisValue(MotionEvent.AXIS_Y)) > 0.55f
                || Math.abs(event.getAxisValue(MotionEvent.AXIS_HAT_X)) > 0.55f
                || Math.abs(event.getAxisValue(MotionEvent.AXIS_HAT_Y)) > 0.55f)) showHints(true);
        return super.dispatchGenericMotionEvent(event);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (getCurrentFocus() instanceof android.widget.EditText &&
                (event.getKeyCode()==KeyEvent.KEYCODE_ENTER || event.getKeyCode()==KeyEvent.KEYCODE_NUMPAD_ENTER))
            return super.dispatchKeyEvent(event);
        if (event.getAction() == KeyEvent.ACTION_DOWN && (event.isFromSource(InputDevice.SOURCE_GAMEPAD)
                || event.isFromSource(InputDevice.SOURCE_JOYSTICK) || (event.getDevice() != null
                && ControllerStyles.isController(event.getDevice())))) showHints(true);
        if (heldKey != null) {
            if (event.getKeyCode() == heldCode && event.getAction() == KeyEvent.ACTION_UP)
                releaseKey(event.isCanceled());
            return true;
        }
        if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
            View target = P5Views.isBackKey(this, event) ? back
                    : P5Views.isConfirmKey(this, event) ? getCurrentFocus() : null;
            if ((target == back || target == saveButton) && target.isEnabled()) {
                heldKey = target;
                heldCode = event.getKeyCode();
                ((P5Feedback.Press)target.getTag()).begin();
                return true;
            }
        }
        if (getCurrentFocus() instanceof OptionStrip) {
            OptionStrip control = (OptionStrip) getCurrentFocus();
            int code = event.getKeyCode();
            boolean arrow = code == KeyEvent.KEYCODE_DPAD_LEFT || code == KeyEvent.KEYCODE_DPAD_RIGHT;
            if (arrow || P5Views.isConfirmKey(this, event)) {
                if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
                    if (arrow) control.step(code == KeyEvent.KEYCODE_DPAD_LEFT ? -1 : 1);
                    else control.cycle();
                }
                return true;
            }
        }
        int key = event.getKeyCode();
        if (key == KeyEvent.KEYCODE_BUTTON_L1 || key == KeyEvent.KEYCODE_BUTTON_7
                || key == KeyEvent.KEYCODE_BUTTON_R1 || key == KeyEvent.KEYCODE_BUTTON_8) {
            if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
                int direction = key == KeyEvent.KEYCODE_BUTTON_L1 || key == KeyEvent.KEYCODE_BUTTON_7 ? -1 : 1;
                if (cheats != null) { cheats.switchTab(direction); return true; }
                int index = back.hasFocus() ? -1 : selectedCategory;
                int next = (index + direction + categories.length + 2) % (categories.length + 1) - 1;
                if (next == -1) {
                    P5Feedback.tab(this);
                    back.requestFocus();
                    return true;
                }
                selectCategory(next);
            }
            return true;
        }
        if (cheats != null && (key == KeyEvent.KEYCODE_DPAD_UP || key == KeyEvent.KEYCODE_DPAD_DOWN)) {
            if (event.getAction()==KeyEvent.ACTION_DOWN) cheats.move(key==KeyEvent.KEYCODE_DPAD_DOWN?1:-1);
            return true;
        }
        if (cheats != null && (key == KeyEvent.KEYCODE_DPAD_LEFT || key == KeyEvent.KEYCODE_DPAD_RIGHT)) {
            if (event.getAction() == KeyEvent.ACTION_DOWN) cheats.switchTab(key == KeyEvent.KEYCODE_DPAD_RIGHT ? 1 : -1);
            return true;
        }
        if (key == KeyEvent.KEYCODE_DPAD_UP || key == KeyEvent.KEYCODE_DPAD_DOWN) {
            if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0)
                moveVertical(key == KeyEvent.KEYCODE_DPAD_DOWN ? 1 : -1);
            return true;
        }
        if (P5Views.isConfirmKey(this, event)) {
            if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
                View focus = getCurrentFocus();
                if (cheats != null && focus instanceof android.widget.ListView) cheats.confirm();
                else activate(focus);
            }
            return true;
        }
        if (P5Views.isBackKey(this, event)) {
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override public void onBackPressed() { activate(back); }

    Button actionButton(String label, boolean red) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextColor(WHITE);
        b.setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX, dp(16));
        b.setTypeface(P5Theme.condensedBold());
        b.setMinHeight(dp(48));
        b.setPadding(dp(16), 0, dp(16), 0);
        b.setFocusable(true);
        b.setFocusableInTouchMode(true);
        b.setBackground(keyFace(red));
        b.setTag(new P5Feedback.Press(b));
        return b;
    }

    android.graphics.drawable.Drawable slab(int color, boolean sticker) {
        return new android.graphics.drawable.Drawable() {
            final Paint ink = new Paint(Paint.ANTI_ALIAS_FLAG);
            final Path path = new Path();
            @Override public boolean isStateful() { return true; }
            @Override protected boolean onStateChange(int[] state) { invalidateSelf(); return true; }
            @Override public void draw(Canvas c) {
                int w = getBounds().width(), h = getBounds().height();
                int skew = sticker ? dp(16) : dp(7);
                if (sticker) {
                    P5Theme.setSlantedQuad(path, dp(3), dp(5), w, h, skew, skew);
                    ink.setColor(Color.BLACK);
                    c.drawPath(path, ink);
                    P5Theme.setSlantedQuad(path, 0, 0, w-dp(6), h-dp(5), skew, skew);
                    ink.setColor(Color.WHITE);
                    c.drawPath(path, ink);
                }
                int pad = sticker ? dp(3) : 0;
                P5Theme.setSlantedQuad(path, pad, pad, w-3*pad, h-3*pad, skew, skew);
                ink.setColor(color);
                for (int s : getState()) if (s == android.R.attr.state_pressed) ink.setColor(RED);
                c.drawPath(path, ink);
            }
            @Override public void setAlpha(int alpha) {}
            @Override public void setColorFilter(android.graphics.ColorFilter filter) { ink.setColorFilter(filter); }
            @Override public int getOpacity() { return android.graphics.PixelFormat.TRANSLUCENT; }
        };
    }

    void focusFirstSetting() {
        View target = firstOptionButton != null ? firstOptionButton : saveButton;
        // Transfer focus immediately: posting this lets the previously focused header button
        // (often "Salir") remain highlighted for a frame after an L1/R1 category change.
        if (!target.requestFocus()) focusWhenReady(target);
    }

    void moveVertical(int direction) {
        if (verticalNavigation.isEmpty()) return;
        int current = verticalNavigation.indexOf(getCurrentFocus());
        int count = verticalNavigation.size();
        int next = current < 0 ? (direction > 0 ? 1 : 0) : (current + direction + count) % count;
        for (int i=0; i<count && !verticalNavigation.get(next).isEnabled(); i++)
            next = (next + direction + count) % count;
        final View target = verticalNavigation.get(next);
        if (!target.requestFocus()) return;
        P5Feedback.tick(this);
        if (optionScroll != null && target != saveButton && target != bookmarkButton && target.getParent()!=sectionBar) target.post(new Runnable() {
            @Override public void run() {
                if (!target.isAttachedToWindow() || !target.hasFocus()) return;
                android.graphics.Rect rect = new android.graphics.Rect();
                target.getDrawingRect(rect);
                optionScroll.offsetDescendantRectToMyCoords(target, rect);
                int top = optionScroll.getScrollY();
                int bottom = top + optionScroll.getHeight();
                if (rect.top < top) optionScroll.smoothScrollTo(0, rect.top);
                else if (rect.bottom > bottom) optionScroll.smoothScrollTo(0, rect.bottom - optionScroll.getHeight());
            }
        });
    }

    void scrollCategoryIntoView(final View target) {
        if (categoryScroll == null) return;
        target.post(new Runnable() {
            @Override public void run() {
                android.graphics.Rect rect = new android.graphics.Rect();
                target.getDrawingRect(rect);
                categoryScroll.offsetDescendantRectToMyCoords(target, rect);
                int top = categoryScroll.getScrollY();
                int bottom = top + categoryScroll.getHeight();
                if (rect.top < top) categoryScroll.smoothScrollTo(0, rect.top);
                else if (rect.bottom > bottom) categoryScroll.smoothScrollTo(0, rect.bottom - categoryScroll.getHeight());
            }
        });
    }

    LinearLayout.LayoutParams buttonParams(int width, int height) {
        return new LinearLayout.LayoutParams(dp(width), dp(height));
    }

    TextView text(String value, int color, int size, boolean bold) {
        TextView v = new TextView(this);
        v.setText(value);
        v.setTextColor(color);
        v.setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX, dp(size));
        v.setTypeface(bold ? P5Theme.condensedBold() : P5Theme.bodyRegular());
        return v;
    }

    void focusWhenReady(final View v) {
        v.setFocusable(true);
        v.setFocusableInTouchMode(true);
        v.post(new Runnable() { @Override public void run() { v.requestFocus(); } });
    }
}
