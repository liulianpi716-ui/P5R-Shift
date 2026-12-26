package io.github.p5rrecomp;

public final class ControllerStyleRulesTest {
    private static void check(int expected, int vendor, int product, String name) {
        int actual = ControllerStyleRules.resolve(vendor, product, name);
        if (actual != expected) throw new AssertionError(name + ": " + actual);
    }
    public static void main(String[] args) {
        assert ControllerStyleRules.deviceStyle(-1, 0x1234, 0, "Generic") == -1;
        assert ControllerStyleRules.deviceStyle(-1, 0x057e, 0, "Pro Controller") == 0;
        assert ControllerStyleRules.deviceStyle(3, 0x1234, 0, "Generic") == 3;
        assert ControllerStyleRules.deviceStyle(-1, 0x054c, 0x0ce6, "DualSense") == 3;
        assert ControllerStyleRules.deviceStyle(0, 0x045e, 0, "Xbox") == 0;
        check(1, 0x3537, 0x100e, "GameSir-Nova 2 Lite");
        check(0, 0x3537, 0x100f, "GameSir-Nova 2 Lite");
        check(0, 0x3537, 0x100e, "GameSir-Nova 2 Lite Consumer Control");
        check(1, 0x045e, 0, "Xbox Wireless Controller");
        check(0, 0x1234, 0, "Xbox Wireless Controller");
        check(0, 0, 0, null);
        check(2, 0x054c, 0x05c4, "Wireless Controller");
        check(2, 0x054c, 0x09cc, "Wireless Controller");
        check(3, 0x054c, 0x0ce6, "DualSense Wireless Controller");
        check(3, 0x054c, 0x0df2, "DualSense Edge Wireless Controller");
        check(0, 0x9999, 0x0ce6, "Wireless Controller");
        java.util.Map<String,String> c = new java.util.HashMap<>();
        assert PadStyle.current(c).equals("xbox");
        c.put("NX_TOUCH_LAYOUT", "custom");
        String previous = "switch";
        for (String style : PadStyle.VALUES) {
            checkLayout(style);
            c.put("NX_P5R_PAD_STYLE", style);
            PadStyle.select(c, previous);
            if (!style.equals("switch")) assert c.get("NX_TOUCH_LAYOUT").equals(PadStyle.preset(style,false));
            previous = style;
        }
        c.put("NX_P5R_PAD_STYLE", "switch");
        PadStyle.select(c, previous);
        assert c.get("NX_TOUCH_LAYOUT").equals("custom");
        assert PadStyle.key("A","ps5").equals("×");
        assert PadStyle.key("X","xbox").equals("Y") : "Xbox menu should use Y";
        assert PadStyle.key("Y","xbox").equals("X");
        assert PadStyle.key("X","ps4").equals("△") && PadStyle.key("X","ps5").equals("△");
        assert PadStyle.key("Y","ps4").equals("□") && PadStyle.key("Y","ps5").equals("□");
        assert PadStyle.key("X","switch").equals("X");
        assert PadStyle.key("+","xbox").equals("☰");
        checkLayout("retropad");
        java.util.Map<String,String> prior = new java.util.HashMap<>();
        prior.put("NX_TOUCH_PROFILE_VERSION","2");
        prior.put("NX_TOUCH_LAYOUT","custom-ps");
        prior.put("NX_P5R_PAD_STYLE","ps5");
        prior.put("NX_TOUCH_LAYOUT_keyboard","legacy");
        assert PadStyle.migrate(prior) && prior.get("NX_TOUCH_LAYOUT").equals("custom-ps");
        assert prior.get("NX_TOUCH_V2_keyboard").equals("legacy");
        prior.put("NX_P5R_PAD_STYLE","keyboard");
        PadStyle.select(prior,"ps5");
        assert prior.get("NX_TOUCH_LAYOUT").split(";").length==28;
        prior.put("NX_TOUCH_PROFILE_VERSION", "4");
        prior.put("NX_TOUCH_LAYOUT", "C:0.9000,0.7000,0.0500");
        assert PadStyle.migrate(prior);
        assert prior.get("NX_TOUCH_LAYOUT").equals("C:0.9000,0.7000,0.0500;Esc:0.0550,0.2650,0.0500");
        assert !PadStyle.migrate(prior);
        prior.put("NX_TOUCH_PROFILE_VERSION", "3");
        prior.put("NX_TOUCH_LAYOUT", "old-keyboard");
        assert PadStyle.migrate(prior) && prior.get("NX_TOUCH_V3_keyboard").equals("old-keyboard");
        assert prior.get("NX_TOUCH_LAYOUT").equals(PadStyle.preset("keyboard", false));
        assert PadStyle.preset("switch",false).equals("A:0.9400,0.6600,0.0680;B:0.8750,0.8000,0.0680;X:0.8750,0.5200,0.0680;Y:0.8100,0.6600,0.0680;R:0.9450,0.0800,0.0520;ZR:0.9450,0.2400,0.0520;L:0.0550,0.0800,0.0520;ZL:0.0550,0.2400,0.0520;MINUS:0.4400,0.0700,0.0450;PLUS:0.5600,0.0700,0.0450;UP:0.1350,0.3100,0.0480;DOWN:0.1350,0.4900,0.0480;LEFT:0.0850,0.4000,0.0480;RIGHT:0.1850,0.4000,0.0480;STICK:0.1500,0.7600,0.1200;L3:0.0550,0.5800,0.0460;R3:0.7400,0.8200,0.0460");
        java.util.Set<String> defaults = new java.util.HashSet<>();
        for (String style : PadStyle.VALUES) assert defaults.add(PadStyle.preset(style,false));
        java.util.Map<String,String> old = new java.util.HashMap<>();
        old.put("NX_TOUCH_LAYOUT", "dragged");
        old.put("NX_TOUCH_LAYOUT_xbox", "old-xbox");
        assert PadStyle.migrate(old);
        assert old.get("NX_TOUCH_V1_switch").equals("dragged");
        assert old.get("NX_TOUCH_V1_xbox").equals("old-xbox");
        assert old.get("NX_TOUCH_LAYOUT").equals(PadStyle.preset("switch",false));
        old.put("NX_P5R_PAD_STYLE", "xbox");
        PadStyle.select(old, "switch");
        assert old.get("NX_TOUCH_LAYOUT").equals(PadStyle.preset("xbox",false));
        old.put("NX_TOUCH_LAYOUT", "new-custom");
        assert !PadStyle.migrate(old) && old.get("NX_TOUCH_LAYOUT").equals("new-custom");
        System.out.println("ControllerStyleRulesTest passed");
    }
    private static void checkLayout(String style) {
        for (boolean mirror : new boolean[]{false,true}) {
            String[] layout = PadStyle.preset(style, mirror).split(";");
            String[] controls = PadStyle.controls(style);
            assert layout.length == controls.length;
            if ("keyboard".equals(style)) {
                assert controls.length == 28 && controls[27].equals("Esc") && controls[26].equals("Space");
                for (String key : controls) assert java.util.Arrays.asList(PadStyle.KEYBOARD).contains(key);
            }
            double[][] pos = new double[layout.length][3];
            for (int i = 0; i < layout.length; i++) {
                assert layout[i].startsWith(controls[i] + ":");
                String[] v = layout[i].split(":")[1].split(",");
                double x = pos[i][0] = Double.parseDouble(v[0]) * 16 / 9;
                double y = pos[i][1] = Double.parseDouble(v[1]);
                double r = pos[i][2] = Double.parseDouble(v[2]);
                double rw = "keyboard".equals(style) && controls[i].equals("Space") ? r*2.5 : r;
                assert r > 0 && x >= rw && x + rw <= 16.0/9 && y >= r && y + r <= 1;
                for (int j = 0; j < i; j++)
                    assert Math.hypot(x-pos[j][0], y-pos[j][1]) >= r+pos[j][2] : style+" "+i+" "+j;
            }
        }
    }
}
