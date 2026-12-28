package io.github.p5rrecomp;

import android.content.Context;
import android.content.SharedPreferences;
import android.hardware.input.InputManager;
import android.view.InputDevice;
import java.util.ArrayList;
import java.util.List;

/** Display preferences for individual Android input devices. */
final class ControllerStyles {
    private static final String PREFS = "p5r_controller_styles";
    static final int AUTO = -1, SWITCH = 0, XBOX = 1;

    static boolean isController(InputDevice device) {
        if (device == null) return false;
        int sources = device.getSources();
        return (sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (sources & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    static List<InputDevice> connected(Context context) {
        InputManager manager = (InputManager) context.getSystemService(Context.INPUT_SERVICE);
        List<InputDevice> devices = new ArrayList<>();
        if (manager != null) for (int id : manager.getInputDeviceIds()) {
            InputDevice device = manager.getInputDevice(id);
            if (isController(device)) devices.add(device);
        }
        return devices;
    }

    private static String key(InputDevice device) {
        if (device == null) return "default";
        return device.getVendorId() + ":" + device.getProductId() + ":" + device.getDescriptor();
    }

    private static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    static int preference(Context context, InputDevice device) {
        SharedPreferences options = prefs(context);
        return options.getInt(key(device), options.getInt("default", AUTO));
    }

    static void save(Context context, InputDevice device, int style) {
        SharedPreferences.Editor edit = prefs(context).edit();
        edit.putInt(key(device), style);
        edit.apply();
    }

    static void resetVisible(Context context) {
        List<InputDevice> devices = connected(context);
        if (devices.isEmpty()) save(context, null, AUTO);
        for (InputDevice device : devices) save(context, device, AUTO);
    }

    static int resolved(Context context, InputDevice device) {
        return ControllerStyleRules.deviceStyle(preference(context, device), device.getVendorId(),
                device.getProductId(), device.getName());
    }

    static final class Listener implements InputManager.InputDeviceListener {
        private final Runnable refresh;
        Listener(Runnable refresh) { this.refresh = refresh; }
        public void onInputDeviceAdded(int id) { refresh.run(); }
        public void onInputDeviceRemoved(int id) { refresh.run(); }
        public void onInputDeviceChanged(int id) { refresh.run(); }
    }

    private ControllerStyles() {}
}
