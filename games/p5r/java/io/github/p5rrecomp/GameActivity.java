package io.github.p5rrecomp;

import android.app.NativeActivity;
import android.content.Intent;
import android.os.Bundle;
import android.view.KeyEvent;

/** Native game window that routes Android Back to the in-game pause overlay. */
public final class GameActivity extends NativeActivity implements android.hardware.input.InputManager.InputDeviceListener {
    private static native void markBookmarkPoint();
    private static native void nativeControllerRemoved(int id);
    private boolean pauseScreenOpening;
    private boolean bookmarkMode;

    // Called only for a new effective controller input, on the native input thread.
    public int controllerPromptStyle(int deviceId) {
        android.view.InputDevice device = android.view.InputDevice.getDevice(deviceId);
        if (!ControllerStyles.isController(device)) return -1;
        ControllerStyles.markActive(this, device);
        int style = ControllerStyles.resolved(this, device);
        return style == ControllerStyles.AUTO ? -2 : style;
    }

    @Override public void onInputDeviceAdded(int id) {}
    @Override public void onInputDeviceChanged(int id) { nativeControllerRemoved(id); }
    @Override public void onInputDeviceRemoved(int id) { nativeControllerRemoved(id); }

    @Override protected void onCreate(Bundle state) {
        Launcher.initDataDir(this);
        if (getPackageName().endsWith(".nce") && !new java.io.File(Launcher.dataDir(), "exefs/main").canRead())
            throw new IllegalStateException("Isolated game data is missing");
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
        ((android.hardware.input.InputManager) getSystemService(INPUT_SERVICE)).registerInputDeviceListener(this, null);
    }

    @Override protected void onDestroy() {
        ((android.hardware.input.InputManager) getSystemService(INPUT_SERVICE)).unregisterInputDeviceListener(this);
        super.onDestroy();
    }

    @Override protected void onResume() {
        super.onResume();
        pauseScreenOpening = false;
    }

    @Override public boolean dispatchKeyEvent(KeyEvent event) {
        int key = event.getKeyCode();
        boolean keyboardEscape = key == KeyEvent.KEYCODE_ESCAPE
                && event.getDevice() != null && event.isFromSource(android.view.InputDevice.SOURCE_KEYBOARD)
                && !event.isFromSource(android.view.InputDevice.SOURCE_GAMEPAD)
                && !event.isFromSource(android.view.InputDevice.SOURCE_JOYSTICK);
        if (key == KeyEvent.KEYCODE_BACK || (key == KeyEvent.KEYCODE_ESCAPE && !keyboardEscape)) {
            if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) openPauseScreen();
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override public void onBackPressed() { openPauseScreen(); }

    private void openPauseScreen() {
        if (pauseScreenOpening || isFinishing()) return;
        pauseScreenOpening = true;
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
