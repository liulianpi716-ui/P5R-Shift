package io.github.p5rrecomp;

import java.util.Arrays;
import java.util.HashMap;
import java.util.Map;

public final class TouchDeckTest {
    private static void eq(Object expected, Object actual) {
        if (!expected.equals(actual)) throw new AssertionError(expected + " != " + actual);
    }

    private static void bad(Runnable work) {
        try {
            work.run();
            throw new AssertionError("expected rejection");
        } catch (IllegalArgumentException expected) {
        }
    }

    public static void main(String[] args) {
        TouchDeck sw = TouchDeck.preset("switch", false);
        TouchDeck kb = TouchDeck.preset("keyboard", false);
        eq(17, sw.keys.size());
        eq(28, kb.keys.size());
        if (!Arrays.equals(PadStyle.KEYBOARD, Arrays.copyOf(TouchDeck.KEYS, 37)))
            throw new AssertionError("legacy key order changed");
        eq(104, TouchDeck.KEYS.length);
        eq(104L, Arrays.stream(TouchDeck.KEYS).distinct().count());
        for (String letter : new String[]{"F", "O", "P", "U", "Y"})
            if (!Arrays.asList(TouchDeck.KEYS).contains(letter)) throw new AssertionError(letter);
        eq("A", sw.keys.get(0).label());
        eq("×", TouchDeck.preset("ps4", false).keys.get(0).label());
        eq("○", TouchDeck.preset("ps4", false).keys.get(1).label());
        eq("□", TouchDeck.preset("ps4", false).keys.get(2).label());
        eq("△", TouchDeck.preset("ps4", false).keys.get(3).label());
        eq(1, sw.keys.get(0).group);
        eq(2, sw.keys.get(10).group);
        eq(1, kb.keys.get(11).group);
        eq(1, kb.keys.get(13).group);
        eq(2, kb.keys.get(17).group);
        eq(2, kb.keys.get(19).group);

        Map<String,String> c = new HashMap<>();
        c.put("NX_P5R_PAD_STYLE", "switch");
        c.put("NX_TOUCH_LAYOUT", "A:0.1111,0.2222,0.0555;B:0.3333,0.4444,0.0666");
        TouchDeck imported = TouchDeck.load(c, "switch");
        eq(.1111f, imported.keys.get(0).x);
        eq(.2222f, imported.keys.get(0).y);
        eq(.3333f, imported.keys.get(1).x);
        TouchDeck roundTrip = TouchDeck.parse(imported.id, imported.name, imported.pack());
        eq(imported.pack(), roundTrip.pack());

        TouchDeck first = TouchDeck.load(c, "switch");
        first.duplicate("  My deck  ");
        if (!first.custom() || !first.id.startsWith("user_")) throw new AssertionError(first.id);
        eq("My deck", first.name);
        first.keys.get(0).x = .42f;
        first.save(c);
        eq(first.id, TouchDeck.active(c));
        eq(first.pack(), c.get("NX_TOUCH_LAYOUT"));
        eq(first.pack(), c.get("NX_TOUCH_LAYOUT_" + first.id));
        eq("switch", c.get("NX_P5R_PAD_STYLE"));
        if (!TouchDeck.ids(c).contains(first.id)) throw new AssertionError("custom deck missing");

        TouchDeck tuned = TouchDeck.preset("xbox",false);
        if (!tuned.pack().startsWith("v6|")) throw new AssertionError();
        tuned.zone = new int[]{20,250,450,990,1,1,160};
        TouchDeck zoneCopy = TouchDeck.parse("xbox","Xbox",tuned.pack());
        if (!java.util.Arrays.equals(tuned.zone,zoneCopy.zone)) throw new AssertionError();
        zoneCopy.reset(false);
        if (zoneCopy.zone!=null) throw new AssertionError();
        for(String bad:new String[]{"0,0,10,1000,1,1,120","0,0,400,900,2,1,120","0,0,400,900,0,3,240","0,0,400,900,0,0,0"}){
            try {TouchDeck.parse("xbox","Xbox",tuned.pack().substring(0,tuned.pack().lastIndexOf('|')+1)+bad);throw new AssertionError(bad);}
            catch (IllegalArgumentException expected) {}
        }
        String saved = c.get("NX_TOUCH_LAYOUT_" + first.id);
        c.put("NX_TOUCH_LAYOUT", "v6|switch|0,0,.8,.8,.05,100,0");
        c.put("NX_TOUCH_LAYOUT_" + first.id, saved);
        eq(.42f, TouchDeck.load(c, first.id).keys.get(0).x);
        TouchDeck second = TouchDeck.load(c, first.id);
        second.duplicate("Other deck");
        second.keys.get(0).x = .58f;
        second.save(c);
        c.put("NX_DECK_ID", first.id);
        eq(.42f, TouchDeck.load(c, first.id).keys.get(0).x);
        c.put("NX_DECK_ID", second.id);
        eq(.58f, TouchDeck.load(c, second.id).keys.get(0).x);
        c.put("NX_P5R_PAD_STYLE", "keyboard");
        PadStyle.select(c, "switch");
        eq(28, TouchDeck.load(c, "keyboard").keys.size());

        Map<String,String> named = new java.util.LinkedHashMap<>();
        TouchDeck copy = TouchDeck.preset("switch", false);
        copy.duplicate("哈吉米");
        copy.save(named);
        String one = copy.id;
        copy.duplicate("MixB");
        copy.save(named);
        eq(Arrays.asList(one, copy.id), TouchDeck.ids(named).subList(6, 8));
        eq("MixB", TouchDeck.displayName(named, TouchDeck.active(named)));
        TouchDeck.load(named, one).save(named);
        eq("哈吉米", TouchDeck.displayName(named, TouchDeck.active(named)));
        TouchDeck.load(named, "switch").save(named);
        eq("switch", TouchDeck.active(named));
        eq(Arrays.asList(one, copy.id), TouchDeck.ids(named).subList(6, 8));

        first.reset(false);
        eq(TouchDeck.preset("switch", false).keys.get(0).x, first.keys.get(0).x);
        first.reset(true);
        if (Math.abs((1f - TouchDeck.preset("switch", false).keys.get(0).x) - first.keys.get(0).x) > .00001f)
            throw new AssertionError("mirror reset");

        for (String show : new String[]{"2","hide","hidden"}) {
            Map<String,String> legacy = new HashMap<>();
            legacy.put("NX_TOUCH_SHOW",show);
            legacy.put("NX_TOUCH_HIDE","0");
            TouchDeck.normalizeVisibility(legacy);
            eq("0",legacy.get("NX_TOUCH_HIDE"));
            eq("1",legacy.get("NX_TOUCH_SHOW"));
            legacy.put("NX_TOUCH_HIDE","0");
            TouchDeck.normalizeVisibility(legacy);
            eq("0",legacy.get("NX_TOUCH_HIDE"));
        }
        Map<String,String> transparent = new HashMap<>();
        transparent.put("NX_TOUCH_SHOW","0");
        transparent.put("NX_TOUCH_OPACITY","0");
        TouchDeck.normalizeVisibility(transparent);
        eq("0",transparent.get("NX_TOUCH_SHOW"));
        eq("0",transparent.get("NX_TOUCH_HIDE"));
        eq("100",transparent.get("NX_TOUCH_OPACITY"));
        Map<String,String> visibility = new HashMap<>();
        TouchDeck.normalizeVisibility(visibility);
        eq("1", visibility.get("NX_TOUCH_SHOW"));
        eq("0", visibility.get("NX_TOUCH_HIDE"));
        visibility.put("NX_TOUCH_HIDE", "1");
        visibility.put("NX_TOUCH_OPACITY", "100");
        visibility.put("NX_TOUCH_HIDE_MOUSE", "1");
        TouchDeck.normalizeVisibility(visibility);
        eq("0", visibility.get("NX_TOUCH_HIDE"));
        eq("1", visibility.get("NX_TOUCH_HIDE_MOUSE"));
        TouchDeck.setHidden(visibility, true);
        visibility = new HashMap<>(visibility);
        TouchDeck.normalizeVisibility(visibility);
        eq("1", visibility.get("NX_TOUCH_HIDE"));
        visibility.put("NX_TOUCH_HIDE", "0");
        visibility.put("NX_TOUCH_OPACITY", "0");
        TouchDeck.normalizeVisibility(visibility);
        eq("0", visibility.get("NX_TOUCH_HIDE"));
        eq("100", visibility.get("NX_TOUCH_OPACITY"));
        if (visibility.containsKey("NX_TOUCH_HIDE_CONFIRMED")) throw new AssertionError("stale confirmation");
        TouchDeck.setHidden(visibility, true);
        TouchDeck.setHidden(visibility, false);
        TouchDeck.normalizeVisibility(visibility);
        eq("0", visibility.get("NX_TOUCH_HIDE"));
        Map<String,String> touchConfig = new HashMap<>();
        for (String id : new String[]{"touch","switch","xbox","ps4","ps5","keyboard"}) {
            TouchDeck.preset(id,false).save(touchConfig);
            eq(id.equals("switch") || id.equals("xbox"),TouchDeck.androidPad(touchConfig));
        }
        touchConfig.clear();
        TouchDeck mixed = TouchDeck.preset("switch",false);
        mixed.keys.get(0).source = 2;
        mixed.save(touchConfig);
        eq(false,TouchDeck.androidPad(touchConfig));
        touchConfig.clear();
        TouchDeck.preset("touch",false).save(touchConfig);
        touchConfig.put("NX_TOUCH_SHOW","0");
        TouchDeck.setHidden(touchConfig,true);
        Map<String,String> beforeProbe = new HashMap<>(touchConfig);
        Map<String,String> probe = TouchDeck.testPad(touchConfig);
        eq(beforeProbe,touchConfig);
        eq("xbox", TouchDeck.active(probe));
        eq("1",probe.get("NX_TOUCH_SHOW"));
        eq("0",probe.get("NX_TOUCH_HIDE"));
        eq("100",probe.get("NX_TOUCH_OPACITY"));
        eq(17,TouchDeck.load(probe,"xbox").keys.size());
        for (TouchDeck.Key key : TouchDeck.load(probe,"xbox").keys) eq(100,key.alpha);
        touchConfig.clear();
        TouchDeck originalPad = TouchDeck.preset("xbox", false);
        originalPad.save(touchConfig);
        eq("touch", TouchDeck.ids(touchConfig).get(0));
        eq("触屏样式（实验性）", TouchDeck.displayName(touchConfig, "touch"));
        TouchDeck touch = TouchDeck.load(touchConfig, "touch");
        touch.save(touchConfig);
        eq("touch", TouchDeck.active(touchConfig));
        TouchDeck restored = TouchDeck.load(touchConfig, null);
        eq(1, restored.keys.size());
        eq(14, restored.keys.get(0).code);
        eq(.10879768f, restored.keys.get(0).x);
        eq(.75627315f, restored.keys.get(0).y);
        bad(() -> restored.delete(touchConfig));
        eq(originalPad.pack(), TouchDeck.load(touchConfig, "xbox").pack());

        Map<String,String> layouts = new HashMap<>();
        TouchDeck removable = TouchDeck.preset("ps5", false);
        removable.save(layouts);
        bad(() -> removable.delete(layouts));
        removable.duplicate("One");
        removable.save(layouts);
        String removedId = removable.id;
        layouts.put("NX_CAMERA_WHEEL_" + removedId, "wheel");
        TouchDeck secondCopy = TouchDeck.load(layouts, removedId);
        secondCopy.duplicate("Two");
        secondCopy.save(layouts);
        removable.delete(layouts);
        eq(secondCopy.id, TouchDeck.active(layouts));
        eq(false, TouchDeck.ids(layouts).contains(removedId));
        eq(false, layouts.containsKey("NX_CAMERA_WHEEL_" + removedId));
        eq(false, layouts.containsKey("NX_TOUCH_LAYOUT_" + removedId));
        secondCopy.delete(layouts);
        eq("ps5", TouchDeck.active(layouts));
        eq(false, layouts.containsKey("NX_TOUCH_LAYOUT_" + secondCopy.id));

        eq("Deck", TouchDeck.validateName("  Deck  "));
        bad(() -> TouchDeck.validateName(""));
        bad(() -> TouchDeck.validateName("x".repeat(31)));
        bad(() -> TouchDeck.validateName("bad\nname"));
        bad(() -> TouchDeck.parse("switch", "Switch", "v6|bad|0,0,.5,.5,.05,50,0"));
        bad(() -> TouchDeck.parse("switch", "Switch", "v6|switch|0,0,NaN,.5,.05,50,0"));
        bad(() -> TouchDeck.parse("switch", "Switch", "v6|switch|0,0,.5,.5,.25,50,0"));
        bad(() -> TouchDeck.parse("switch", "Switch", "v6|switch|0,0,.5,.5,.05,50,3"));
        bad(() -> TouchDeck.parse("switch", "Switch", "v6|switch|" + "0,0,.5,.5,.05,50,0;".repeat(129)));
        bad(() -> TouchDeck.parse("switch", "Switch", "v6|switch|0,14,.5,.5,.05,50,0;0,14,.4,.4,.05,50,0"));
        bad(() -> TouchDeck.parse("switch", "Switch", "v6|switch|0,99,.5,.5,.05,50,0"));
        bad(() -> TouchDeck.parse("switch", "Switch", "v6|switch|0,0,.5,.5,.05,50,0\nInjected=1"));
        bad(() -> TouchDeck.parse("bad\nid", "Switch", "v6|switch|0,0,.5,.5,.05,50,0"));
        bad(() -> TouchDeck.parse("switch", "Switch", "v6|switch|0,14,.5,.5,.05,100,0"));
        bad(() -> TouchDeck.parse("switch", "Switch", "v6|switch|0,14,.5,.5,.05,100,0"));
        System.out.println("TouchDeckTest passed");
    }
}
