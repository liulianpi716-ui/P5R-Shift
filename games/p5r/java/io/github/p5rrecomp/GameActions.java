package io.github.p5rrecomp;

import java.util.ArrayList;
import java.util.List;
import java.util.Map;

/** Switch action IDs and game masks from the native settings table. */
final class GameActions {
    static final int GENERAL = 0, EVENT = 1, FIELD = 2, BATTLE = 3;

    static final class Key {
        final String name;
        final int npadBit, mask, icon;
        Key(String name, int npadBit, int mask, int icon) {
            this.name = name;
            this.npadBit = npadBit;
            this.mask = mask;
            this.icon = icon;
        }
    }

    // Build 708BCACA873EA32B, NX category 2. The game mask differs from the Npad bit.
    static final Key[] KEYS = {
        new Key("A", 0, 0x2000, 46), new Key("B", 1, 0x4000, 47),
        new Key("X", 2, 0x1000, 45), new Key("Y", 3, 0x8000, 44),
        new Key("L3", 4, 0x0002, 59), new Key("R3", 5, 0x0004, 62),
        new Key("L", 6, 0x0400, 57), new Key("R", 7, 0x0800, 60),
        new Key("ZL", 8, 0x0100, 58), new Key("ZR", 9, 0x0200, 61),
        new Key("+", 10, 0x0008, 63), new Key("−", 11, 0x0001, 64),
        new Key("Left", 12, 0x0080, 49), new Key("Up", 13, 0x0010, 50),
        new Key("Right", 14, 0x0020, 51), new Key("Down", 15, 0x0040, 52)
    };

    static Key keyForMask(int mask) {
        for (Key key : KEYS) if (key.mask == mask) return key;
        return null;
    }

    static final class Action {
        final int id, group, defaultMask;
        final boolean editable;
        final String name;
        Action(int id, int group, boolean editable, int defaultMask, String name) {
            this.id = id;
            this.group = group;
            this.editable = editable;
            this.defaultMask = defaultMask;
            this.name = name;
        }
    }

    static final Action[] ALL = {
        new Action(5, GENERAL, false, 0x0000, "undefined"),
        new Action(6, GENERAL, false, 0x0000, "undefined"),
        new Action(7, GENERAL, false, 0x0000, "undefined"),
        new Action(8, GENERAL, false, 0x0000, "undefined"),
        new Action(0, GENERAL, true, 0x2000, "Confirm / action"),
        new Action(1, GENERAL, true, 0x4000, "Cancel"),
        new Action(2, GENERAL, true, 0x1000, "General menu"),
        new Action(3, GENERAL, true, 0x8000, "Details"),
        new Action(16, GENERAL, true, 0x0400, "Previous page"),
        new Action(17, GENERAL, true, 0x0800, "Next page"),
        new Action(18, GENERAL, true, 0x0002, "Log"),
        new Action(19, GENERAL, true, 0x0008, "System"),
        new Action(20, EVENT, false, 0x1000, "Playback info"),
        new Action(21, EVENT, false, 0x8000, "Auto"),
        new Action(22, EVENT, false, 0x0008, "Fast forward"),
        new Action(23, EVENT, true, 0x0001, "Network"),
        new Action(24, EVENT, false, 0x0008, "Pause / skip"),
        new Action(25, FIELD, true, 0x0010, "Zoom in"),
        new Action(26, FIELD, true, 0x0040, "Zoom out"),
        new Action(28, FIELD, false, 0x0000, "Camera up"),
        new Action(29, FIELD, false, 0x0000, "Camera down"),
        new Action(30, FIELD, false, 0x0000, "Camera left"),
        new Action(31, FIELD, false, 0x0000, "Camera right"),
        new Action(32, FIELD, false, 0x8000, "Chat"),
        new Action(33, FIELD, true, 0x0100, "Third Eye"),
        new Action(34, FIELD, false, 0x0800, "Map"),
        new Action(43, FIELD, false, 0x1000, "Map zoom"),
        new Action(35, FIELD, true, 0x0200, "Dash"),
        new Action(36, FIELD, true, 0x0004, "Reset camera"),
        new Action(37, FIELD, true, 0x0001, "Assist menu"),
        new Action(38, FIELD, false, 0x00F0, "Assist: activity log"),
        new Action(39, FIELD, false, 0x2000, "Assist: social stats"),
        new Action(40, FIELD, false, 0x1000, "Assist: confidants"),
        new Action(41, FIELD, false, 0x8000, "Assist: hideout"),
        new Action(42, FIELD, false, 0x8000, "Infiltration assist"),
        new Action(58, FIELD, false, 0x0400, "Grapple"),
        new Action(59, FIELD, false, 0x0008, "Palace: outfit"),
        new Action(60, FIELD, false, 0x0001, "Palace: hide UI"),
        new Action(61, BATTLE, true, 0x0010, "Aim gun"),
        new Action(63, BATTLE, false, 0x0080, "Target left"),
        new Action(64, BATTLE, false, 0x0020, "Target right"),
        new Action(65, BATTLE, true, 0x0040, "Check battle"),
        new Action(66, BATTLE, true, 0x2000, "Melee"),
        new Action(67, BATTLE, true, 0x4000, "Guard"),
        new Action(68, BATTLE, true, 0x1000, "Skill / all-out attack"),
        new Action(69, BATTLE, true, 0x8000, "Item / warning shot"),
        new Action(70, BATTLE, true, 0x0400, "Analyze"),
        new Action(71, BATTLE, true, 0x0100, "Tactics"),
        new Action(72, BATTLE, true, 0x0800, "Assist"),
        new Action(73, BATTLE, true, 0x0200, "Baton pass"),
        new Action(75, BATTLE, true, 0x0001, "Showtime"),
        new Action(74, BATTLE, true, 0x0008, "Rush"),
        new Action(76, BATTLE, false, 0x1000, "Down shot"),
    };

    static boolean validMask(int mask) {
        return mask > 0 && mask <= 0x8000 && (mask & (mask - 1)) == 0;
    }

    static Action find(int id) {
        for (Action a : ALL) if (a.id == id) return a;
        return null;
    }

    static int mask(Action a, Map<Integer, Integer> edits) {
        Integer value = edits.get(a.id);
        return value == null ? a.defaultMask : value;
    }

    // Rows that follow a general action in the native direct-edit path.
    static final int[] FOLLOWERS = {39,20,43,40,21,32,41,42,58,34,22,24,59};
    static Map<Integer, Integer> followers(Map<Integer, Integer> baseline,
                                           Map<Integer, Integer> edits, boolean reset) {
        Map<Integer, Integer> result = new java.util.LinkedHashMap<>();
        for (int id : FOLLOWERS) {
            Integer old = baseline.get(id);
            if (old == null) continue;
            int target = reset ? find(id).defaultMask : old;
            boolean found = false;
            if (!reset) for (Map.Entry<Integer, Integer> e : edits.entrySet()) {
                Action a = find(e.getKey());
                Integer before = baseline.get(e.getKey());
                if (a == null || a.group != GENERAL || before == null || before.equals(e.getValue()) || !before.equals(old))
                    continue;
                if (found && target != e.getValue()) throw new IllegalArgumentException("Ambiguous followers");
                target = e.getValue();
                found = true;
            }
            if (target != old) result.put(id, target);
        }
        return result;
    }

    // General actions can overlap field and battle actions. Field and battle
    // are separate contexts. Event actions are checked conservatively.
    static boolean canOverlap(int a, int b) {
        return a == b || a == GENERAL || b == GENERAL || a == EVENT || b == EVENT;
    }

    static List<int[]> newConflicts(Map<Integer, Integer> edits) {
        return newConflicts(new java.util.HashMap<Integer, Integer>(), edits);
    }

    static List<int[]> newConflicts(Map<Integer, Integer> baseline, Map<Integer, Integer> edits) {
        Map<Integer, Integer> finalValues = new java.util.HashMap<>(baseline);
        finalValues.putAll(edits);
        List<int[]> result = new ArrayList<>();
        for (int i = 0; i < ALL.length; i++) {
            Action a = ALL[i];
            int m = mask(a, finalValues);
            if (!validMask(m)) continue;
            for (int j = i + 1; j < ALL.length; j++) {
                Action b = ALL[j];
                if (!canOverlap(a.group, b.group) || mask(b, finalValues) != m) continue;
                // Existing shared defaults remain valid when moved together.
                if (a.defaultMask == b.defaultMask) continue;
                // A previously accepted pair remains shared when moved together.
                if (mask(a, baseline) == mask(b, baseline)) continue;
                result.add(new int[] {a.id, b.id, m});
            }
        }
        return result;
    }

    private GameActions() {}
}
