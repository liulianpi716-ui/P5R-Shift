package io.github.p5rrecomp;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Base64;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.UUID;

final class TouchDeck {
    static final String[] KEYS = (String.join(" ", PadStyle.KEYBOARD) +
            " 0 5 6 7 8 9 O P U Y F1 F2 F3 F4 F5 F6 F7 F8 F9 F10 F11 F12 PrtSc Scroll Pause Ins Home PgUp Del End PgDn Back Caps Num N/ N* N- N+ NEnter N. N0 N1 N2 N3 N4 N5 N6 N7 N8 N9 Win Menu RCtrl RShift RAlt RWin - = [ ] \\ ; ' Grave , . /").split(" ");

    static final String TOUCH = "touch";
    private static final String TOUCH_NAME = "触屏样式（实验性）";
    String id;
    String name;
    String base;
    // Left, top, right, bottom in thousandths, fixed, visibility, travel per mille of height.
    int[] zone;
    ArrayList<Key> keys = new ArrayList<>();

    static final class Key {
        int source, code, alpha, group;
        float x, y, r;

        Key(int source, int code, float x, float y, float r, int alpha, int group) {
            this.source = source;
            this.code = code;
            this.x = x;
            this.y = y;
            this.r = r;
            this.alpha = alpha;
            this.group = group;
        }

        String label() {
            if (source == 4) return KEYS[code];
            if (code >= 0 && code < 4) {
                if (source == 2 || source == 3) return new String[]{"×", "○", "□", "△"}[code];
                return new String[]{"A", "B", "X", "Y"}[code];
            }
            return PadStyle.key(PadStyle.NAMES[code], PadStyle.VALUES[source]);
        }
    }

    private TouchDeck(String id, String name, String base) {
        checkId(id);
        this.id = id;
        this.name = validateName(name);
        this.base = checkBase(base);
    }

    static TouchDeck preset(String base, boolean mirror) {
        if (TOUCH.equals(base)) {
            TouchDeck deck = new TouchDeck(TOUCH, TOUCH_NAME, "xbox");
            deck.keys.add(new Key(1, 14, mirror ? 1f-.10879768f : .10879768f, .75627315f, .112f, 100, 0));
            deck.zone = new int[]{mirror ? 550 : 0, 250, mirror ? 1000 : 450, 1000, 0, 0, 112};
            return deck;
        }
        checkBase(base);
        int source = indexOf(PadStyle.VALUES, base);
        TouchDeck deck = new TouchDeck(base, PadStyle.LABELS[source], base);
        String[] names = PadStyle.controls(base);
        String[] entries = PadStyle.preset(base, mirror).split(";");
        for (int i = 0; i < entries.length; i++) {
            String[] pair = entries[i].split(":", -1);
            String[] values = pair[1].split(",", -1);
            int code = source == 4 ? indexOf(KEYS, pair[0]) : indexOf(PadStyle.NAMES, pair[0]);
            float x = Float.parseFloat(values[0]), y = Float.parseFloat(values[1]), r = Float.parseFloat(values[2]);
            deck.keys.add(new Key(source, code, x, y, r, 100, group(source, code)));
        }
        return deck;
    }

    static TouchDeck parse(String id, String name, String packed) {
        checkId(id);
        validateName(name);
        if (packed == null) throw new IllegalArgumentException("missing layout");
        String[] head = packed.split("\\|", -1);
        boolean extended = head.length == 4 && "v7".equals(head[0]);
        if (!extended && (head.length != 3 || !"v6".equals(head[0]))) throw new IllegalArgumentException("invalid layout version");
        String base = checkBase(head[1]);
        String[] items = head[2].split(";", -1);
        if (items.length < 1 || items.length > 128) throw new IllegalArgumentException("invalid key count");
        TouchDeck deck = new TouchDeck(id, name, base);
        if (extended) {
            String[] parts = head[3].split(",", -1);
            if (parts.length != 7) throw new IllegalArgumentException("invalid stick settings");
            int[] z = new int[7];
            for (int i=0;i<7;i++) {
                if (!parts[i].matches("[0-9]{1,4}")) throw new IllegalArgumentException("invalid stick number");
                z[i] = integer(parts[i]);
            }
            if (z[2]>1000 || z[3]>1000 || z[2]-z[0]<100 || z[3]-z[1]<150 ||
                    z[4]>1 || z[5]>2 || z[6]<50 || z[6]>240)
                throw new IllegalArgumentException("invalid stick settings");
            deck.zone = z;
        }
        Set<String> grouped = new HashSet<>();
        int sticks = 0;
        for (String item : items) {
            String[] f = item.split(",", -1);
            if (f.length != 7) throw new IllegalArgumentException("invalid key fields");
            int source = integer(f[0]), code = integer(f[1]);
            float x = decimal(f[2]), y = decimal(f[3]), r = decimal(f[4]);
            int alpha = integer(f[5]), group = integer(f[6]);
            if (source < 0 || source >= PadStyle.VALUES.length || code < 0 ||
                code >= (source == 4 ? KEYS.length : PadStyle.NAMES.length) ||
                x < 0 || x > 1 || y < 0 || y > 1 || r < .015f || r > .24f ||
                alpha < 0 || alpha > 100 || group < 0 || group > 2)
                throw new IllegalArgumentException("key value out of range");
            if (source < 4 && code == 14 && ++sticks > 1) throw new IllegalArgumentException("multiple sticks");
            if (group != 0 && !grouped.add(source + ":" + code)) throw new IllegalArgumentException("duplicate group key");
            deck.keys.add(new Key(source, code, x, y, r, alpha, group));
        }
        if (!TOUCH.equals(id) && deck.keys.size() == 1 && deck.keys.get(0).source < 4 && deck.keys.get(0).code == 14)
            throw new IllegalArgumentException("stick-only layout");
        return deck;
    }

    static TouchDeck load(Map<String,String> c, String id) {
        String active = active(c);
        String target = id == null ? active : id;
        checkId(target);
        String packed = c.get("NX_TOUCH_LAYOUT_" + target);
        if (packed == null && target.equals(active)) packed = c.get("NX_TOUCH_LAYOUT");
        String name = displayName(c, target);
        if (packed != null && (packed.startsWith("v6|") || packed.startsWith("v7|"))) return parse(target, name, packed);
        if (TOUCH.equals(target)) return preset(TOUCH, "1".equals(c.get("NX_TOUCH_MIRROR")));
        String base = isPreset(target) ? target : PadStyle.current(c);
        TouchDeck deck = preset(base, "1".equals(c.get("NX_TOUCH_MIRROR")));
        deck.id = target;
        deck.name = name;
        if (packed != null && !packed.isEmpty()) mergeOld(deck, packed);
        return deck;
    }

    static Map<String,String> testPad(Map<String,String> saved) {
        Map<String,String> c = new java.util.HashMap<>(saved);
        preset("xbox", false).save(c);
        c.put("NX_TOUCH_SHOW","1");
        setHidden(c,false);
        c.put("NX_TOUCH_OPACITY","100");
        c.put("NX_TOUCH_SIZE","100");
        c.put("NX_TOUCH_IDLE_DIM","0");
        c.put("NX_TOUCH_MIRROR","0");
        return c;
    }

    static void normalizeVisibility(Map<String,String> c) {
        // Older builds could synthesize HIDE=1 from zero opacity or a legacy SHOW value.
        // Recover once unless the player selected hide in a fixed build.
        c.put("NX_TOUCH_SHOW", "0".equals(c.get("NX_TOUCH_SHOW")) ? "0" : "1");
        setHidden(c, "1".equals(c.get("NX_TOUCH_HIDE_CONFIRMED")) && "1".equals(c.get("NX_TOUCH_HIDE")));
        if ("0".equals(c.get("NX_TOUCH_OPACITY"))) c.put("NX_TOUCH_OPACITY", "100");
    }

    static void setHidden(Map<String,String> c, boolean hidden) {
        c.put("NX_TOUCH_HIDE", hidden ? "1" : "0");
        if (hidden) c.put("NX_TOUCH_HIDE_CONFIRMED", "1");
        else c.remove("NX_TOUCH_HIDE_CONFIRMED");
    }

    static String active(Map<String,String> c) {
        String id = c.get("NX_DECK_ID");
        return validId(id) ? id : PadStyle.current(c);
    }

    static boolean androidPad(Map<String,String> c) {
        String id = active(c);
        if (!"switch".equals(id) && !"xbox".equals(id)) return false;
        String packed = c.get("NX_TOUCH_LAYOUT");
        if (packed == null || !(packed.startsWith("v6|") || packed.startsWith("v7|"))) return true;
        try {
            for (Key k : parse(id,id,packed).keys)
                if (!id.equals(PadStyle.VALUES[k.source])) return false;
            return true;
        } catch (IllegalArgumentException invalid) { return false; }
    }

    static List<String> ids(Map<String,String> c) {
        ArrayList<String> ids = new ArrayList<>();
        ids.add(TOUCH);
        for (String base : PadStyle.VALUES) ids.add(base);
        for (String key : c.keySet()) {
            String prefix = "NX_DECK_NAME_user_";
            if (!key.startsWith(prefix)) continue;
            String id = key.substring("NX_DECK_NAME_".length());
            if (validId(id)) ids.add(id);
        }
        return ids;
    }

    void save(Map<String,String> c) {
        String previous = active(c);
        String old = c.get("NX_TOUCH_LAYOUT");
        if (!previous.equals(id) && old != null && !c.containsKey("NX_TOUCH_LAYOUT_" + previous))
            c.put("NX_TOUCH_LAYOUT_" + previous, old);
        String packed = pack();
        c.put("NX_TOUCH_LAYOUT_" + id, packed);
        c.put("NX_TOUCH_LAYOUT", packed);
        c.put("NX_DECK_ID", id);
        c.put("NX_P5R_PAD_STYLE", base);
        if (custom()) c.put("NX_DECK_NAME_" + id,
                Base64.getUrlEncoder().withoutPadding().encodeToString(name.getBytes(StandardCharsets.UTF_8)));
    }

    void delete(Map<String,String> c) {
        if (!custom()) throw new IllegalArgumentException("Built-in layout");
        if (id.equals(active(c))) load(c, base).save(c);
        c.remove("NX_DECK_NAME_" + id);
        c.remove("NX_TOUCH_LAYOUT_" + id);
        c.remove("NX_CAMERA_WHEEL_" + id);
    }

    void duplicate(String title) {
        name = validateName(title);
        id = "user_" + UUID.randomUUID();
    }

    void reset(boolean mirror) {
        TouchDeck defaults = preset(TOUCH.equals(id) ? TOUCH : base, mirror);
        keys = defaults.keys;
        zone = defaults.zone;
    }

    boolean custom() { return id.startsWith("user_"); }

    String pack() {
        checkBase(base);
        StringBuilder out = new StringBuilder(zone == null ? "v6|" : "v7|").append(base).append('|');
        for (Key key : keys) {
            if (out.charAt(out.length() - 1) != '|') out.append(';');
            out.append(key.source).append(',').append(key.code).append(',').append(key.x).append(',')
                    .append(key.y).append(',').append(key.r).append(',').append(key.alpha).append(',').append(key.group);
        }
        if (zone != null)
            for (int i=0;i<zone.length;i++) out.append(i==0?'|':',').append(zone[i]);
        return out.toString();
    }

    static String validateName(String name) {
        if (name == null) throw new IllegalArgumentException("missing name");
        String clean = name.trim();
        int length = clean.codePointCount(0, clean.length());
        if (length < 1 || length > 30) throw new IllegalArgumentException("invalid name length");
        for (int i = 0; i < clean.length(); i++)
            if (Character.isISOControl(clean.charAt(i)) || clean.charAt(i) == '\u2028' || clean.charAt(i) == '\u2029')
                throw new IllegalArgumentException("invalid name character");
        return clean;
    }

    private static void mergeOld(TouchDeck deck, String old) {
        String[] names = PadStyle.controls(deck.base);
        for (String entry : old.split(";")) {
            String[] pair = entry.split(":", -1);
            if (pair.length != 2) continue;
            int code = indexOf(names, pair[0]);
            String[] v = pair[1].split(",", -1);
            if (code < 0 || v.length != 3) continue;
            try {
                float x = decimal(v[0]), y = decimal(v[1]), r = decimal(v[2]);
                if (x < 0 || x > 1 || y < 0 || y > 1 || r < .015f || r > .24f) continue;
                for (Key key : deck.keys) if (key.code == (deck.base.equals("keyboard") ? indexOf(KEYS, pair[0]) : indexOf(PadStyle.NAMES, pair[0]))) {
                    key.x = x; key.y = y; key.r = r; break;
                }
            } catch (IllegalArgumentException ignored) {
            }
        }
    }

    private static int group(int source, int code) {
        if (source < 4) return code <= 3 ? 1 : code >= 10 && code <= 13 ? 2 : 0;
        String key = KEYS[code];
        if ("WASD".contains(key) && key.length() == 1) return 1;
        if ("IJKL".contains(key) && key.length() == 1) return 2;
        return 0;
    }

    private static float decimal(String s) {
        float value;
        try { value = Float.parseFloat(s); }
        catch (RuntimeException e) { throw new IllegalArgumentException("invalid number", e); }
        if (!Float.isFinite(value)) throw new IllegalArgumentException("non-finite number");
        return value;
    }

    private static int integer(String s) {
        try { return Integer.parseInt(s); }
        catch (RuntimeException e) { throw new IllegalArgumentException("invalid integer", e); }
    }

    private static String checkBase(String base) {
        if (indexOf(PadStyle.VALUES, base) < 0) throw new IllegalArgumentException("invalid base");
        return base;
    }

    private static boolean isPreset(String id) { return indexOf(PadStyle.VALUES, id) >= 0; }
    private static void checkId(String id) { if (!validId(id)) throw new IllegalArgumentException("invalid deck id"); }
    static boolean validId(String id) {
        return id != null && (TOUCH.equals(id) || isPreset(id) || id.matches("user_[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}"));
    }

    static String displayName(Map<String,String> c, String id) {
        if (TOUCH.equals(id)) return TOUCH_NAME;
        if (isPreset(id)) return PadStyle.LABELS[indexOf(PadStyle.VALUES, id)];
        String encoded = c.get("NX_DECK_NAME_" + id);
        if (encoded == null) return "Custom";
        try { return validateName(new String(Base64.getUrlDecoder().decode(encoded), StandardCharsets.UTF_8)); }
        catch (RuntimeException e) { return "Custom"; }
    }

    private static int indexOf(String[] values, String value) {
        if (value == null) return -1;
        for (int i = 0; i < values.length; i++) if (values[i].equals(value)) return i;
        return -1;
    }
}
