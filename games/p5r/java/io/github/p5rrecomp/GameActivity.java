package io.github.p5rrecomp;

import android.app.NativeActivity;
import android.content.Intent;
import android.os.Bundle;
import android.view.KeyEvent;

/** Native game window that routes Android Back to the in-game pause overlay. */
public final class GameActivity extends NativeActivity implements android.hardware.input.InputManager.InputDeviceListener {
    private static native void markBookmarkPoint();
    private static native int[] mouseCursorPixels();
    private static native void nativeControllerRemoved(int id);
    private android.widget.PopupWindow settingsButton;
    private android.graphics.Bitmap settingsIcon;
    private boolean pauseScreenOpening;
    private static native void hideDeckForCopy(boolean hide);
    private android.view.Surface gameSurface;
    static android.graphics.Bitmap editorFrame;
    private final android.os.Handler ui = new android.os.Handler(android.os.Looper.getMainLooper());
    private int copyId;

    @Override public void surfaceChanged(android.view.SurfaceHolder holder, int format, int w, int h) {
        super.surfaceChanged(holder, format, w, h);
        gameSurface = holder.getSurface();
    }

    @Override public void surfaceDestroyed(android.view.SurfaceHolder holder) {
        gameSurface = null;
        super.surfaceDestroyed(holder);
    }
    private boolean bookmarkMode;

    // Called only for a new effective controller input, on the native input thread.
    public int controllerPromptStyle(int deviceId) {
        android.view.InputDevice device = android.view.InputDevice.getDevice(deviceId);
        if (!ControllerStyles.isController(device)) return -1;
        int style = ControllerStyles.resolved(this, device);
        return style == ControllerStyles.AUTO ? -2 : style;
    }

    @Override public void onInputDeviceAdded(int id) {}
    @Override public void onInputDeviceChanged(int id) { nativeControllerRemoved(id); }
    @Override public void onInputDeviceRemoved(int id) { nativeControllerRemoved(id); }

    @Override protected void onCreate(Bundle state) {
        Launcher.initDataDir(this);
        int scene = getIntent().getIntExtra("p5r_scene_test", 0);
        bookmarkMode = scene == 11 || scene == 12 || scene == 13;
        boolean isolatedSaveMode = bookmarkMode || scene == 101 || scene == 150;
        try {
            android.system.Os.setenv("NX_P5R_TOUCH_SLOP",
                    Integer.toString(android.view.ViewConfiguration.get(this).getScaledTouchSlop()), true);
            android.system.Os.setenv("P5R_SCENE_TEST", Integer.toString(scene), true);
            android.system.Os.setenv("NX_P5R_ACTION_BINDINGS", isolatedSaveMode ? "0" : "1", true);
            if (isolatedSaveMode) android.system.Os.setenv("P5R_BOOKMARK_DIR", getFilesDir().getAbsolutePath(), true);
            else android.system.Os.unsetenv("P5R_BOOKMARK_DIR");
        } catch (android.system.ErrnoException e) {
            bookmarkMode = false;
            android.util.Log.e("P5R", "Cannot configure game environment", e);
            android.widget.Toast.makeText(this, Lang.t("No se pudo configurar la sesión", "Could not configure game session"),
                    android.widget.Toast.LENGTH_LONG).show();
            finish();
        }
        // NativeActivity opens the game library through the native loader. Java's JNI
        // method lookup also needs it registered with the VM before device callbacks.
        System.loadLibrary("p5r");
        super.onCreate(state);
        // Use Android's pointer plane so there is only one cursor, even without the touch overlay.
        android.graphics.Bitmap cursor = android.graphics.Bitmap.createBitmap(
                mouseCursorPixels(), 32, 50, android.graphics.Bitmap.Config.ARGB_8888);
        int height = Math.max(1, Math.round(getResources().getDisplayMetrics().heightPixels * 0.06f));
        cursor = android.graphics.Bitmap.createScaledBitmap(cursor, Math.max(1, height * 32 / 50), height, true);
        findViewById(android.R.id.content).setPointerIcon(android.view.PointerIcon.create(cursor, 0, 0));
        ((android.hardware.input.InputManager) getSystemService(INPUT_SERVICE)).registerInputDeviceListener(this, null);
    }

    @Override protected void onDestroy() {
        ++copyId;
        ui.removeCallbacksAndMessages(null);
        hideDeckForCopy(false);
        editorFrame = null;
        // PauseActivity covers the native window. Keep its gear attached beneath it.
        if (settingsButton != null) settingsButton.dismiss();
        settingsButton = null;
        ((android.hardware.input.InputManager) getSystemService(INPUT_SERVICE)).unregisterInputDeviceListener(this);
        super.onDestroy();
    }

    private void updateDisplayMode() {
        // Some Android builds cap the activity at 60 Hz despite a 120 Hz Surface request.
        java.util.Map<String, String> config = Launcher.readConfig(new java.io.File(Launcher.dataDir(), "config.txt"));
        TouchDeck.Key gear = ControlsEditor.gear(this, TouchDeck.active(config));
        float scale = 1;
        try { scale = Math.max(50, Math.min(160, Integer.parseInt(config.get("NX_TOUCH_SIZE")))) / 100f; }
        catch (NumberFormatException ignored) {}
        gearX = gear.x;
        gearY = gear.y;
        gearSize = 2 * gear.r * scale;
        gearAlpha = gear.alpha;
        if (settingsButton != null) {
            android.view.View root = getWindow().getDecorView();
            int size = Math.round(root.getHeight()*gearSize);
            settingsButton.update(Math.round(root.getWidth()*gearX)-size/2, Math.round(root.getHeight()*gearY)-size/2, size, size);
            settingsButton.getContentView().setAlpha(overlayAlpha*gearAlpha/10000f);
        }
        String fpsCap = config.get("NX_FPS_CAP");
        if (("90".equals(fpsCap) || "120".equals(fpsCap)) && !config.containsKey("NX_WINDOW_HZ")) {
            android.view.Display display = getWindowManager().getDefaultDisplay();
            android.view.Display.Mode current = display.getMode();
            android.view.Display.Mode best = current;
            for (android.view.Display.Mode mode : display.getSupportedModes()) {
                float hz = mode.getRefreshRate();
                if (mode.getPhysicalWidth() != current.getPhysicalWidth()
                        || mode.getPhysicalHeight() != current.getPhysicalHeight()) continue;
                if ("90".equals(fpsCap) && Math.abs(hz - 90.0f) < 0.5f) { best = mode; break; }
                else if (hz > best.getRefreshRate() && hz <= 120.5f
                        && (!"90".equals(fpsCap) || hz > 119.5f)) best = mode;
            }
            if (best.getRefreshRate() > 60.5f) {
                android.view.WindowManager.LayoutParams attrs = getWindow().getAttributes();
                attrs.preferredDisplayModeId = best.getModeId();
                getWindow().setAttributes(attrs);
            }
        } else if (!config.containsKey("NX_WINDOW_HZ")) {
            android.view.WindowManager.LayoutParams attrs = getWindow().getAttributes();
            if (attrs.preferredDisplayModeId != 0) {
                attrs.preferredDisplayModeId = 0;
                getWindow().setAttributes(attrs);
            }
        }
    }

    @Override protected void onResume() {
        super.onResume();
        ++copyId;
        hideDeckForCopy(false);
        editorFrame = null;
        updateDisplayMode();
        pauseScreenOpening = false;
        getWindow().getDecorView().post(this::showSettingsButton);
    }

    private int overlayAlpha, gearAlpha = 100;
    private float gearX=.5f, gearY=.112f, gearSize=.102f;

    public void setTouchOverlayAlpha(int percent) {
        overlayAlpha = percent;
        if (percent == 0) {
            if (settingsButton != null) settingsButton.dismiss();
            settingsButton = null;
        } else if (settingsButton != null) {
            settingsButton.getContentView().setAlpha(percent * gearAlpha / 10000f);
        } else showSettingsButton();
    }

    private void showSettingsButton() {
        if (overlayAlpha == 0) return;
        android.view.View root = getWindow().getDecorView();
        if (settingsButton != null || isFinishing() || !root.isAttachedToWindow() || !hasWindowFocus()) return;
        int size = Math.round(root.getHeight() * gearSize);
        if (size <= 0) return;
        android.widget.ImageButton button = new android.widget.ImageButton(this);
        if (settingsIcon == null) {
            try (java.io.InputStream in = getAssets().open("controls/settings.png")) {
                android.graphics.BitmapFactory.Options opts = new android.graphics.BitmapFactory.Options();
                opts.inSampleSize = 4;
                settingsIcon = android.graphics.BitmapFactory.decodeStream(in, null, opts);
            } catch (java.io.IOException e) {
                android.util.Log.e("P5R", "Settings icon unavailable", e);
                return;
            }
        }
        button.setBackground(null);
        button.setPadding(0, 0, 0, 0);
        button.setImageBitmap(settingsIcon);
        button.setAlpha(overlayAlpha * gearAlpha / 10000f);
        button.setScaleType(android.widget.ImageView.ScaleType.FIT_CENTER);
        P5Feedback.tintPress(button);
        new P5Feedback.Press(button, true);
        button.setContentDescription(Lang.t("Ajustes", "Settings"));
        button.setOnClickListener(v -> openPauseScreen());
        // A separate non-focusable window keeps the tap out of NativeActivity's input queue.
        settingsButton = new android.widget.PopupWindow(button, size, size, false);
        settingsButton.setSplitTouchEnabled(true);
        settingsButton.showAtLocation(root, android.view.Gravity.TOP | android.view.Gravity.LEFT,
                Math.round(root.getWidth()*gearX)-size/2, Math.round(root.getHeight()*gearY)-size/2);
    }

    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (focused) showSettingsButton();
    }

    // Called on the Android UI thread when switching between camera and menu input.
    public void captureMouse(boolean capture) {
        android.view.View view = getWindow().getDecorView();
        if (capture && view.hasWindowFocus() && !pauseScreenOpening) view.requestPointerCapture();
        else view.releasePointerCapture();
    }

    @Override public boolean dispatchKeyEvent(KeyEvent event) {
        int key = event.getKeyCode();
        boolean keyboardEscape = key == KeyEvent.KEYCODE_ESCAPE
                && event.getDevice() != null && event.isFromSource(android.view.InputDevice.SOURCE_KEYBOARD)
                && !event.isFromSource(android.view.InputDevice.SOURCE_GAMEPAD)
                && !event.isFromSource(android.view.InputDevice.SOURCE_JOYSTICK);
        if (key == KeyEvent.KEYCODE_BACK || (key == KeyEvent.KEYCODE_ESCAPE && !keyboardEscape)) {
            if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0)
                P5Feedback.mouseDown(this);
            else if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled()) {
                P5Feedback.mouseUp();
                openPauseScreen();
            }
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override public void onBackPressed() {
        P5Feedback.mouseDown(this);
        P5Feedback.mouseUp();
        openPauseScreen();
    }

    private void openPauseScreen() {
        if (pauseScreenOpening || isFinishing()) return;
        pauseScreenOpening = true;
        // The deck is composited into the game surface. Let clean frames reach
        // the swapchain during the normal gear press animation.
        hideDeckForCopy(true);
        int id = ++copyId;
        ui.postDelayed(() -> copyForEditor(id), 105);
        ui.postDelayed(() -> finishCopy(id, null), 260);
    }

    private void copyForEditor(int id) {
        if (id != copyId) return;
        android.view.View root = getWindow().getDecorView();
        if (gameSurface == null || !gameSurface.isValid() || root.getWidth() < 1 || root.getHeight() < 1) {
            finishCopy(id, null);
            return;
        }
        int w = Math.min(1600, root.getWidth());
        int h = Math.max(1, Math.round(w * (float)root.getHeight() / root.getWidth()));
        try {
            android.graphics.Bitmap frame = android.graphics.Bitmap.createBitmap(
                    w, h, android.graphics.Bitmap.Config.ARGB_8888);
            android.view.PixelCopy.request(gameSurface, frame, result ->
                    finishCopy(id, result == android.view.PixelCopy.SUCCESS ? frame : null), ui);
        } catch (IllegalArgumentException | OutOfMemoryError failure) {
            finishCopy(id, null);
        }
    }

    private void finishCopy(int id, android.graphics.Bitmap frame) {
        if (id != copyId) return;
        ++copyId;
        hideDeckForCopy(false);
        if (isFinishing() || isDestroyed() || !hasWindowFocus()) {
            pauseScreenOpening = false;
            return;
        }
        editorFrame = frame;
        int scene = getIntent().getIntExtra("p5r_scene_test", 0);
        if (bookmarkMode && (scene == 11 || scene == 12)) {
            System.loadLibrary("p5r");
            markBookmarkPoint();
        }
        startActivity(new Intent(this, PauseActivity.class).putExtra("p5r_bookmark_mode", bookmarkMode)
                .putExtra("p5r_bookmark_save", bookmarkMode && (scene == 11 || scene == 12)));
        overridePendingTransition(0, 0);
    }
}
