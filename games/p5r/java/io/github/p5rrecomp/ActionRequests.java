package io.github.p5rrecomp;

import java.util.LinkedHashMap;
import java.util.Map;
import java.util.UUID;

/** Versioned, user-scoped requests. The data-root directory supplies the root scope. */
final class ActionRequests {
    static final String BUILD = "708BCACA873EA32B";

    static final class Change {
        final int before, after;
        Change(int before, int after) { this.before = before; this.after = after; }
    }

    static final class Request {
        final String uid, id;
        final Map<Integer, Change> changes;
        final Map<Integer, Change> derived;
        final boolean reset;
        Request(String uid, String id, Map<Integer, Change> changes, Map<Integer, Change> derived, boolean reset) {
            this.uid = uid;
            this.id = id;
            this.changes = changes;
            this.derived = derived;
            this.reset = reset;
        }
    }

    static String newId() { return UUID.randomUUID().toString().replace("-", ""); }

    static Map<Integer, Integer> snapshot(String text, String uid) {
        try {
            String[] lines = text.split("\\n");
            if (lines.length != 3 + GameActions.ALL.length || !lines[0].equals("P5RS1")
                    || !lines[1].equals(BUILD) || !hex32(uid) || !lines[2].equals(uid)) return null;
            Map<Integer, Integer> values = new LinkedHashMap<>();
            for (int i = 3; i < lines.length; i++) {
                String[] fields = lines[i].split(" ", -1);
                if (fields.length != 2) return null;
                int id = Integer.parseInt(fields[0]), mask = Integer.parseInt(fields[1]);
                if (GameActions.find(id) == null || mask < 0 || mask > 0xffff || values.put(id, mask) != null)
                    return null;
            }
            return values;
        } catch (RuntimeException e) { return null; }
    }

    static boolean hex32(String s) { return s != null && s.matches("[0-9a-f]{32}"); }

    static Request create(String uid, Map<Integer, Integer> snapshot, Map<Integer, Integer> edits) {
        return create(uid, snapshot, edits, false);
    }
    static Request create(String uid, Map<Integer, Integer> snapshot, Map<Integer, Integer> edits, boolean reset) {
        if (!hex32(uid)) throw new IllegalArgumentException("Invalid user");
        Map<Integer, Change> changes = new LinkedHashMap<>();
        for (Map.Entry<Integer, Integer> e : edits.entrySet()) {
            GameActions.Action a = GameActions.find(e.getKey());
            Integer before = snapshot.get(e.getKey());
            int after = e.getValue();
            if (a == null || !a.editable || before == null || !GameActions.validMask(before)
                    || !GameActions.validMask(after)) throw new IllegalArgumentException("Invalid action");
            if (before != after) changes.put(a.id, new Change(before, after));
        }
        Map<Integer, Change> derived = new LinkedHashMap<>();
        for (Map.Entry<Integer, Integer> e : GameActions.followers(snapshot, edits, reset).entrySet()) {
            Integer before = snapshot.get(e.getKey());
            if (before == null || (before != 0 && !GameActions.validMask(before)) || !GameActions.validMask(e.getValue()))
                throw new IllegalArgumentException("Invalid follower");
            derived.put(e.getKey(), new Change(before, e.getValue()));
        }
        return new Request(uid, newId(), changes, derived, reset);
    }

    static String encode(Request r) {
        if (!hex32(r.uid) || !hex32(r.id) || (r.changes.isEmpty() && r.derived.isEmpty()))
            throw new IllegalArgumentException("Invalid request");
        StringBuilder out = new StringBuilder("P5RA2\n").append(BUILD).append('\n')
                .append(r.uid).append('\n').append(r.id).append('\n').append(r.reset ? "reset" : "edit").append('\n');
        for (Map.Entry<Integer, Change> e : r.changes.entrySet()) {
            GameActions.Action a = GameActions.find(e.getKey());
            Change c = e.getValue();
            if (a == null || !a.editable || !GameActions.validMask(c.before) || !GameActions.validMask(c.after)
                    || c.before == c.after) throw new IllegalArgumentException("Invalid change");
            out.append("M ").append(a.id).append(' ').append(c.before).append(' ').append(c.after).append('\n');
        }
        for (Map.Entry<Integer, Change> e : r.derived.entrySet())
            out.append("D ").append(e.getKey()).append(' ').append(e.getValue().before).append(' ')
                    .append(e.getValue().after).append('\n');
        return out.toString();
    }

    static Request decode(String text, String uid) {
        try {
            String[] lines = text.split("\n");
            boolean v2 = lines[0].equals("P5RA2");
            if (lines.length < 5 || lines.length > 45 || (!v2 && !lines[0].equals("P5RA1")) || !lines[1].equals(BUILD)
                    || !hex32(uid) || !lines[2].equals(uid) || !hex32(lines[3])) return null;
            Map<Integer, Change> changes = new LinkedHashMap<>();
            Map<Integer, Change> derived = new LinkedHashMap<>();
            if (v2 && (!lines[4].equals("edit") && !lines[4].equals("reset"))) return null;
            for (int i = v2 ? 5 : 4; i < lines.length; i++) {
                String[] f = lines[i].split(" ", -1);
                if (f.length != (v2 ? 4 : 3)) return null;
                boolean d = v2 && f[0].equals("D");
                if (v2 && !d && !f[0].equals("M")) return null;
                int offset = v2 ? 1 : 0;
                int id = Integer.parseInt(f[offset]), before = Integer.parseInt(f[offset + 1]), after = Integer.parseInt(f[offset + 2]);
                GameActions.Action a = GameActions.find(id);
                boolean managed = false;
                for (int follower : GameActions.FOLLOWERS) if (follower == id) managed = true;
                if (a == null || (d ? !managed : !a.editable) || (!(d && before == 0) && !GameActions.validMask(before)) || !GameActions.validMask(after)
                        || before == after || changes.containsKey(id) || derived.containsKey(id)) return null;
                (d ? derived : changes).put(id, new Change(before, after));
            }
            return new Request(uid, lines[3], changes, derived, v2 && lines[4].equals("reset"));
        } catch (RuntimeException e) { return null; }
    }

    // 1 means already read back, 0 means safe to claim, -1 means stale or incomplete.
    static int compare(Request r, Map<Integer, Integer> actual) {
        boolean allBefore = true, allAfter = true;
        for (Map.Entry<Integer, Change> e : r.changes.entrySet()) {
            Integer value = actual.get(e.getKey());
            allBefore &= value != null && value == e.getValue().before;
            allAfter &= value != null && value == e.getValue().after;
        }
        for (Map.Entry<Integer, Change> e : r.derived.entrySet()) {
            Integer value = actual.get(e.getKey());
            allBefore &= value != null && value == e.getValue().before;
            allAfter &= value != null && value == e.getValue().after;
        }
        return r.changes.isEmpty() && r.derived.isEmpty() ? -1 : allAfter ? 1 : allBefore ? 0 : -1;
    }

    private ActionRequests() {}
}
