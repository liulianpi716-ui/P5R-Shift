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
        eq(Arrays.asList(one, copy.id), TouchDeck.ids(named).subList(5, 7));
        eq("MixB", TouchDeck.displayName(named, TouchDeck.active(named)));
        TouchDeck.load(named, one).save(named);
        eq("哈吉米", TouchDeck.displayName(named, TouchDeck.active(named)));
        TouchDeck.load(named, "switch").save(named);
        eq("switch", TouchDeck.active(named));
        eq(Arrays.asList(one, copy.id), TouchDeck.ids(named).subList(5, 7));

        first.reset(false);
        eq(TouchDeck.preset("switch", false).keys.get(0).x, first.keys.get(0).x);
        first.reset(true);
        if (Math.abs((1f - TouchDeck.preset("switch", false).keys.get(0).x) - first.keys.get(0).x) > .00001f)
            throw new AssertionError("mirror reset");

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
