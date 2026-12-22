package io.github.p5rrecomp;

import android.content.Context;
import android.content.SharedPreferences;
import android.hardware.input.InputManager;
import android.view.InputDevice;
import android.view.KeyEvent;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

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
        return device.getVendorId() + ":" + device.getProductId() + ":" + device.getDescriptor();
    }

    private static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    static int preference(Context context, InputDevice device) {
        return prefs(context).getInt(key(device), AUTO);
    }

    static void save(Context context, InputDevice device, int style) {
        SharedPreferences.Editor edit = prefs(context).edit();
        if (style == AUTO) edit.remove(key(device));
        else edit.putInt(key(device), style);
        edit.apply();
    }

    static int resolved(Context context, InputDevice device) {
        int style = preference(context, device);
        if (style >= 0 && style < PadStyle.VALUES.length) return style;
        // Device names alone can refer to multiple firmware modes.
        int detected = ControllerStyleRules.resolve(device.getVendorId(), device.getProductId(), device.getName());
        if (detected == SWITCH && device.getVendorId() != 0x057e) return AUTO;
        return detected;
    }

    static void markActive(Context context, InputDevice device) {
        String identity = key(device);
        if (!identity.equals(prefs(context).getString("last_active", "")))
            prefs(context).edit().putString("last_active", identity).apply();
    }

    static String description(Context context, InputDevice device) {
        boolean[] keys = device.hasKeys(KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B,
                KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_Y);
        int faces = 0;
        for (boolean present : keys) if (present) faces++;
        String active = key(device).equals(prefs(context).getString("last_active", ""))
                ? " · " + Lang.t("Último mando", "Last controller") : "";
        int profile = resolved(context, device);
        String label = profile == AUTO ? Lang.t("Automático", "Automatic")
                : profile == 4 ? Lang.t("Teclado", "Keyboard") : PadStyle.LABELS[profile];
        return String.format(Locale.ROOT, "%s · %04X:%04X · %d/4 · %s%s", device.getName(),
                device.getVendorId(), device.getProductId(), faces,
                label, active);
    }

    private ControllerStyles() {}
}
