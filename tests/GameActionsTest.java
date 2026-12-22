package io.github.p5rrecomp;

import java.util.HashMap;
import java.util.Map;

public final class GameActionsTest {
    static boolean has(Map<Integer, Integer> edits, int a, int b) {
        for (int[] conflict : GameActions.newConflicts(edits))
            if ((conflict[0] == a && conflict[1] == b) || (conflict[0] == b && conflict[1] == a)) return true;
        return false;
    }

    static void check(boolean value) {
        if (!value) throw new AssertionError();
    }

    public static void main(String[] args) {
        Map<Integer, Integer> edits = new HashMap<>();
        GameActions.Key menu = GameActions.keyForMask(GameActions.mask(GameActions.find(2), edits));
        GameActions.Key system = GameActions.keyForMask(GameActions.mask(GameActions.find(19), edits));
        check(menu.npadBit == 2 && system.npadBit == 10 && menu.icon != system.icon);
        check(PadStyle.key(menu.name,"xbox").equals("Y"));
        check(PadStyle.key(system.name,"xbox").equals("☰"));
        check(PadStyle.key(menu.name,"switch").equals("X"));
        check(PadStyle.key(menu.name,"ps5").equals("△"));
        check(PadStyle.key(menu.name,"ps4").equals("△"));
        int editable = 0;
        for (GameActions.Action a : GameActions.ALL) if (a.editable) editable++;
        check(GameActions.ALL.length == 53 && editable == 27);
        check(GameActions.newConflicts(edits).isEmpty());
        edits.put(33, 0x0200);
        check(has(edits, 33, 35));
        edits.put(35, 0x0100);
        check(GameActions.newConflicts(edits).isEmpty());
        edits.clear();
        edits.put(33, 0x0100);
        check(GameActions.newConflicts(edits).isEmpty());
        edits.clear();
        edits.put(33, 0x0400);
        check(!has(edits, 33, 70)); // Field and battle are exclusive.
        edits.put(0, 0x0100);
        check(has(edits, 0, 33) == false);
        edits.put(0, 0x0400);
        check(has(edits, 0, 33)); // General can overlap field.
        Map<Integer, Integer> baseline = new HashMap<>();
        baseline.put(33, 0x0200);
        check(GameActions.newConflicts(baseline, new HashMap<Integer, Integer>()).isEmpty());
        Map<Integer, Integer> shared = new HashMap<>();
        shared.put(25, 0x0100);
        shared.put(26, 0x0100);
        shared.put(33, 0x0200);
        Map<Integer, Integer> moved = new HashMap<>();
        moved.put(25, 0x0200);
        moved.put(26, 0x0200);
        moved.put(33, 0x0100);
        for (int[] pair : GameActions.newConflicts(shared, moved))
            check(!(pair[0] == 25 && pair[1] == 26));
        Map<Integer, Integer> original = new HashMap<>();
        original.put(33, 0x0100);
        original.put(35, 0x0200);
        Map<Integer, Integer> swap = new HashMap<>();
        swap.put(33, 0x0200);
        swap.put(35, 0x0100);
        String uid = "4e584855534552310000000000000001";
        ActionRequests.Request request = ActionRequests.create(uid, original, swap);
        String encoded = ActionRequests.encode(request);
        ActionRequests.Request decoded = ActionRequests.decode(encoded, uid);
        check(decoded != null && ActionRequests.compare(decoded, original) == 0);
        check(ActionRequests.compare(decoded, swap) == 1);
        check(ActionRequests.compare(decoded, baseline) == -1);
        check(ActionRequests.decode(encoded, "00000000000000000000000000000000") == null);
        check(ActionRequests.decode(encoded.replace("33 256 512", "33 256 3"), uid) == null);
        check(ActionRequests.decode(encoded + "33 256 512\n", uid) == null);
        Map<Integer, Integer> full = new HashMap<>();
        for (GameActions.Action a : GameActions.ALL) full.put(a.id, a.defaultMask);
        Map<Integer, Integer> links = new HashMap<>();
        links.put(16, 0x0800);
        links.put(17, 0x0400);
        Map<Integer, Integer> followed = GameActions.followers(full, links, false);
        check(followed.size() == 2 && followed.get(58) == 0x0800 && followed.get(34) == 0x0400);
        ActionRequests.Request linked = ActionRequests.decode(ActionRequests.encode(ActionRequests.create(uid, full, links)), uid);
        check(linked != null && linked.derived.size() == 2 && ActionRequests.compare(linked, full) == 0);
        Map<Integer, Integer> partial = new HashMap<>(full);
        partial.put(16, 0x0800);
        check(ActionRequests.compare(linked, partial) == -1);
        links.clear();
        links.put(2, 0x0080);
        links.put(3, 0x1000);
        followed = GameActions.followers(full, links, false);
        check(followed.size() == 7 && followed.get(20) == 0x0080 && followed.get(21) == 0x1000);
        check(!followed.containsKey(68) && !followed.containsKey(76));
        links.clear();
        links.put(37, 0x0020);
        links.put(68, 0x0002);
        check(GameActions.followers(full, links, false).isEmpty());
        full.put(58, 0x0080); // A previously separated row must stay separated.
        links.clear();
        links.put(16, 0x0800);
        check(GameActions.followers(full, links, false).isEmpty());
        check(GameActions.followers(full, new HashMap<Integer, Integer>(), true).get(58) == 0x0400);
        StringBuilder snapshot = new StringBuilder("P5RS1\n").append(ActionRequests.BUILD).append('\n')
                .append(uid).append('\n');
        for (GameActions.Action a : GameActions.ALL)
            snapshot.append(a.id).append(' ').append(a.defaultMask).append('\n');
        check(ActionRequests.snapshot(snapshot.toString(), uid).size() == 53);
        check(ActionRequests.snapshot(snapshot.toString(), "00000000000000000000000000000000") == null);
        check(ActionRequests.snapshot(snapshot.toString().replace("5 0\n", "6 0\n"), uid) == null);
        check(!GameActions.validMask(0) && !GameActions.validMask(3) && GameActions.validMask(0x8000));
        int bits = 0, masks = 0, icons = 0;
        for (GameActions.Key key : GameActions.KEYS) {
            check((bits & (1 << key.npadBit)) == 0 && (masks & key.mask) == 0);
            check(GameActions.keyForMask(key.mask) == key);
            check(key.icon >= 44 && key.icon <= 64);
            bits |= 1 << key.npadBit;
            masks |= key.mask;
            icons++;
        }
        check(bits == 0xffff && masks == 0xffff && icons == 16);
        check(GameActions.keyForMask(0x00f0) == null);
        System.out.println("GameActions tests passed");
    }
}
