package io.github.p5rrecomp;

import java.util.Locale;
import java.util.Map;

// The launcher selects an input profile. Geometry is keyed by the visible controls.
final class PadStyle {
    static final String[] VALUES = {"switch", "xbox", "ps4", "ps5", "keyboard"};
    static final String[] LABELS = {"Switch", "Xbox", "PS4", "PS5", "Keyboard"};
    static final String[] NAMES = {"A","B","X","Y","R","ZR","L","ZL","MINUS","PLUS","UP","DOWN","LEFT","RIGHT","STICK","L3","R3"};
    private static final String[] LOGICAL = {"A","B","X","Y","R","ZR","L","ZL","−","+","Up","Down","Left","Right","","L3","R3"};
    private static final String[] PS = {"×","○","△","□","R1","R2","L1","L2","Touchpad","Options","↑","↓","←","→","","L3","R3"};
    private static final String[] XBOX = {"A","B","Y","X","RB","RT","LB","LT","⧉","☰","↑","↓","←","→","","LS","RS"};
    // Ordered like keyboard_defaults.h and the keyboard atlas. These are physical keys.
    static final String[] KEYBOARD = "1 2 3 4 Tab Q W E R Shift A S D F Ctrl Z X C V T G B H M N I Enter Esc J K L Space Alt Left Up Down Right".split(" ");
    static final String[] SCREEN_KEYS = "Z X V G M B H F T Alt Q W E A S D R I N J K L Ctrl Shift Tab C Space Esc".split(" ");
    static String[] controls(String style) {
        return "keyboard".equals(style) ? SCREEN_KEYS : NAMES;
    }

    static String current(Map<String,String> config) {
        String style = config.get("NX_P5R_PAD_STYLE");
        for (String v : VALUES) if (v.equals(style)) return v;
        return config.containsKey("NX_TOUCH_LAYOUT") ? "switch" : "xbox";
    }

    static String key(String logical, String style) {
        String[] labels = "xbox".equals(style) ? XBOX
                : "ps4".equals(style) || "ps5".equals(style) ? PS : LOGICAL;
        for (int i = 0; i < LOGICAL.length; i++) if (LOGICAL[i].equals(logical)) return labels[i];
        return logical;
    }

    static void select(Map<String,String> c, String previous) {
        String next = current(c);
        if (next.equals(previous)) return;
        String old = c.get("NX_TOUCH_LAYOUT");
        String oldId = c.get("NX_DECK_ID");
        if (old != null) c.put("NX_TOUCH_LAYOUT_" + (TouchDeck.validId(oldId) ? oldId : previous), old);
        String saved = c.get("NX_TOUCH_LAYOUT_" + next);
        c.put("NX_TOUCH_LAYOUT", saved != null ? saved : preset(next, "1".equals(c.get("NX_TOUCH_MIRROR"))));
        c.put("NX_DECK_ID", next);
    }

    // Keep imported positions for recovery, but never use them as a new device's defaults.
    static boolean migrate(Map<String,String> c) {
        if (c.isEmpty() || "5".equals(c.get("NX_TOUCH_PROFILE_VERSION"))) return false;
        if ("4".equals(c.get("NX_TOUCH_PROFILE_VERSION"))) {
            String defaults = preset("keyboard", "1".equals(c.get("NX_TOUCH_MIRROR")));
            String esc = defaults.substring(defaults.lastIndexOf(';'));
            for (String key : new String[]{"NX_TOUCH_LAYOUT_keyboard", "NX_TOUCH_LAYOUT"}) {
                if (key.equals("NX_TOUCH_LAYOUT") && !"keyboard".equals(current(c))) continue;
                String layout = c.get(key);
                if (layout != null && !layout.isEmpty() && !layout.contains("Esc:")) c.put(key, layout + esc);
            }
            c.put("NX_TOUCH_PROFILE_VERSION", "5");
            return true;
        }
        if ("3".equals(c.get("NX_TOUCH_PROFILE_VERSION"))) {
            String old = c.remove("NX_TOUCH_LAYOUT_keyboard");
            if ("keyboard".equals(current(c))) {
                old = c.get("NX_TOUCH_LAYOUT");
                c.put("NX_TOUCH_LAYOUT", preset("keyboard", "1".equals(c.get("NX_TOUCH_MIRROR"))));
            }
            if (old != null) c.put("NX_TOUCH_V3_keyboard", old);
            c.put("NX_TOUCH_PROFILE_VERSION", "5");
            return true;
        }
        if ("2".equals(c.get("NX_TOUCH_PROFILE_VERSION"))) {
            String old = c.remove("NX_TOUCH_LAYOUT_keyboard");
            if ("keyboard".equals(current(c))) {
                old = c.get("NX_TOUCH_LAYOUT");
                c.put("NX_TOUCH_LAYOUT", preset("keyboard", "1".equals(c.get("NX_TOUCH_MIRROR"))));
            }
            if (old != null) c.put("NX_TOUCH_V2_keyboard", old);
            c.put("NX_TOUCH_PROFILE_VERSION", "5");
            return true;
        }
        for (String style : VALUES) {
            String old = c.remove("NX_TOUCH_LAYOUT_" + style);
            if (old != null) c.put("NX_TOUCH_V1_" + style, old);
        }
        String style = current(c);
        String old = c.get("NX_TOUCH_LAYOUT");
        if (old != null) c.put("NX_TOUCH_V1_" + style, old);
        c.put("NX_TOUCH_LAYOUT", preset(style, "1".equals(c.get("NX_TOUCH_MIRROR"))));
        c.put("NX_TOUCH_PROFILE_VERSION", "5");
        return true;
    }

    static String preset(String style, boolean mirror) {
        // Each row is a physical panel: faces, shoulders, centre, D-pad, movement and clicks.
        // The original Switch preset is from the first launcher, 36a125d.
        float[][] p;
        switch (style) {
            case "xbox":
                // Kenney Xbox Series silhouette: high left stick, low D-pad, View and Menu.
                p = new float[][] {
                    {.875f,.818f,.071f},{.95f,.665f,.071f},{.800f,.665f,.071f},{.875f,.512f,.071f},
                    {.842f,.102f,.061f},{.941f,.102f,.061f},{.158f,.102f,.061f},{.059f,.102f,.061f},
                    {.443f,.114f,.05f},{.557f,.114f,.05f},
                    {.193f,.624f,.051f},{.193f,.856f,.051f},{.128f,.74f,.051f},{.258f,.74f,.051f},
                    {.105f,.396f,.125f},{.054f,.594f,.048f},{.701f,.804f,.048f}};
                break;
            case "ps4":
                p = new float[][] {
                    {.879f,.645f,.067f},{.948f,.5f,.067f},{.81f,.5f,.067f},{.879f,.355f,.067f},
                    {.849f,.092f,.054f},{.943f,.092f,.057f},{.151f,.092f,.054f},{.057f,.092f,.057f},
                    {.5f,.095f,.062f},{.724f,.103f,.055f},
                    {.123f,.332f,.05f},{.123f,.566f,.05f},{.058f,.449f,.05f},{.188f,.449f,.05f},
                    {.218f,.79f,.119f},{.094f,.807f,.047f},{.774f,.812f,.047f}};
                break;
            case "ps5":
                p = new float[][] {
                    {.872f,.682f,.072f},{.948f,.528f,.072f},{.796f,.528f,.072f},{.872f,.374f,.072f},
                    {.839f,.12f,.056f},{.94f,.079f,.059f},{.161f,.12f,.056f},{.06f,.079f,.059f},
                    {.5f,.1f,.066f},{.714f,.128f,.054f},
                    {.128f,.36f,.051f},{.128f,.6f,.051f},{.06f,.48f,.051f},{.196f,.48f,.051f},
                    {.232f,.795f,.126f},{.097f,.824f,.049f},{.768f,.824f,.049f}};
                break;
            case "keyboard":
                p = new float[SCREEN_KEYS.length][3];
                for (int i = 0; i < 10; ++i) p[i] = new float[]{(i < 5 ? .055f : .677f) + (i%5)*.067f,.11f,.05f};
                for (int i = 10; i < 16; ++i) p[i] = new float[]{.085f+((i-10)%3)*.079f,i<13?.46f:.61f,.05f};
                for (int i = 16; i < 22; ++i) p[i] = new float[]{.757f+((i-16)%3)*.079f,i<19?.435f:.58f,.05f};
                p[22]=new float[]{.115f,.76f,.05f}; p[23]=new float[]{.215f,.76f,.05f};
                p[24]=new float[]{.79f,.725f,.05f}; p[25]=new float[]{.89f,.725f,.05f};
                p[26]=new float[]{.84f,.874f,.058f};
                p[27]=new float[]{.055f,.265f,.05f};
                break;
            case "retropad":
                p = new float[][] {
                    {.875f,.89f,.068f},{.94f,.75f,.068f},{.81f,.75f,.068f},{.875f,.61f,.068f},
                    {.94f,.09f,.055f},{.94f,.24f,.055f},{.06f,.09f,.055f},{.06f,.24f,.055f},
                    {.44f,.89f,.045f},{.56f,.89f,.045f},
                    {.135f,.665f,.048f},{.135f,.865f,.048f},{.076f,.765f,.048f},{.194f,.765f,.048f},
                    {.16f,.405f,.12f},{.055f,.505f,.046f},{.74f,.82f,.046f}};
                break;
            default:
                p = new float[][] {
                    {.94f,.66f,.068f},{.875f,.80f,.068f},{.875f,.52f,.068f},{.81f,.66f,.068f},
                    {.945f,.08f,.052f},{.945f,.24f,.052f},{.055f,.08f,.052f},{.055f,.24f,.052f},
                    {.44f,.07f,.045f},{.56f,.07f,.045f},
                    {.135f,.31f,.048f},{.135f,.49f,.048f},{.085f,.4f,.048f},{.185f,.4f,.048f},
                    {.15f,.76f,.12f},{.055f,.58f,.046f},{.74f,.82f,.046f}};
        }
        if (mirror) for (float[] button : p) button[0] = 1 - button[0];
        String[] names = controls(style);
        StringBuilder result = new StringBuilder();
        for (int i = 0; i < p.length; i++) {
            if (i > 0) result.append(';');
            result.append(String.format(Locale.US, "%s:%.4f,%.4f,%.4f", names[i], p[i][0], p[i][1], p[i][2]));
        }
        return result.toString();
    }

    private PadStyle() {}
}
