package io.github.p5rrecomp;

import java.util.Locale;

final class ControllerStyleRules {
    static final int SWITCH = 0, XBOX = 1, PS4 = 2, PS5 = 3;
    static int deviceStyle(int preference, int vendor, int product, String name) {
        if (preference >= 0 && preference < PadStyle.VALUES.length) return preference;
        int detected = resolve(vendor, product, name);
        return detected == SWITCH && vendor != 0x057e ? -1 : detected;
    }
    static int resolve(int vendor, int product, String deviceName) {
        String name = deviceName == null ? "" : deviceName.toLowerCase(Locale.ROOT);
        if (vendor == 0x054c) {
            if (product == 0x05c4 || product == 0x09cc || product == 0x0ba0) return PS4;
            if (product == 0x0ce6 || product == 0x0df2) return PS5;
        }
        if (vendor == 0x045e && name.contains("xbox")) return XBOX;
        // Exact mode reported by the player. Other GameSir modes remain configurable.
        if (vendor == 0x3537 && product == 0x100e && name.equals("gamesir-nova 2 lite"))
            return XBOX;
        return SWITCH;
    }
    private ControllerStyleRules() {}
}
