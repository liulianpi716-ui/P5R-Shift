package io.github.p5rrecomp;

import android.content.Context;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.LinkedHashMap;
import java.util.Map;

/** Edits are staged against a native, user-scoped snapshot. */
final class GameActionEditor {
    private final Launcher activity;
    private final File directory;
    private final String touchStyle;

    GameActionEditor(Launcher activity) {
        this.activity = activity;
        directory = new File(dataRoot(activity), "p5r-action-bindings");
        Map<String, String> config = Launcher.readConfig(new File(directory.getParentFile(), "config.txt"));
        touchStyle = PadStyle.current(config);
    }

    static File dataRoot(Context context) {
        Launcher.initDataDir(context);
        return Launcher.dataDir();
    }

    private static String read(File file) throws IOException {
        if (!file.isFile() || file.length() > 16384) throw new IOException("Invalid file");
        return new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8);
    }

    private String t(String es, String en, String zh) {
        return "zh-Hans".equals(Lang.current()) ? zh : Lang.t(es, en);
    }

    private String name(GameActions.Action a) {
        if (!"zh-Hans".equals(Lang.current())) return a.name;
        switch (a.id) {
            case 5: return "角色移动（前）";
            case 6: return "角色移动（后）";
            case 7: return "角色移动（左）";
            case 8: return "角色移动（右）";
            case 0: return "决定・动作";
            case 1: return "取消";
            case 2: return "通用菜单操作";
            case 3: return "查看详细信息";
            case 16: return "切换页面・列表（左）";
            case 17: return "切换页面・列表（右）";
            case 18: return "LOG";
            case 19: return "系统键";
            case 20: return "播放信息";
            case 21: return "自动";
            case 22: return "快进";
            case 23: return "网络";
            case 24: return "暂停・跳过";
            case 25: return "推近视角";
            case 26: return "拉远视角";
            case 28: return "转动视角（上）";
            case 29: return "转动视角（下）";
            case 30: return "转动视角（左）";
            case 31: return "转动视角（右）";
            case 32: return "聊天";
            case 33: return "第三只眼";
            case 34: return "地图";
            case 43: return "地图放大・缩小";
            case 35: return "奔跑";
            case 36: return "重置视角";
            case 37: return "辅助菜单";
            case 38: return "辅助：大伙的行动纪录";
            case 39: return "辅助：人格指数";
            case 40: return "辅助：协助人";
            case 41: return "辅助：秘密基地";
            case 42: return "潜入助手";
            case 58: return "勾绳";
            case 59: return "我的宫殿：还原服装";
            case 60: return "我的宫殿：不显示 UI 和主角";
            case 61: return "举枪瞄准";
            case 63: return "选择对象（左）";
            case 64: return "选择对象（右）";
            case 65: return "确认战况";
            case 66: return "近战攻击";
            case 67: return "防御";
            case 68: return "技能 / 总攻击";
            case 69: return "道具 / 威吓射击";
            case 70: return "分析";
            case 71: return "下达作战指示";
            case 72: return "辅助";
            case 73: return "换手";
            case 75: return "SHOW TIME";
            case 74: return "RUSH";
            case 76: return "一枪倒地";
            default: return a.name;
        }
    }

    private void message(String text) {
        P5Views.showMessageDialog(activity, t("Asignación", "Game actions", "游戏动作改键"), text,
                t("Aceptar", "OK", "确定"), null, null, null, null);
    }

    void open() {
        java.util.ArrayList<File> snapshots = new java.util.ArrayList<>();
        File[] files = directory.listFiles();
        if (files != null) for (File f : files) {
            String n = f.getName();
            if (n.endsWith(".snapshot") && ActionRequests.hex32(n.substring(0, n.length() - 9))) snapshots.add(f);
        }
        if (snapshots.isEmpty()) {
            message(t("Abre el juego para leer las asignaciones guardadas.",
                    "Open the game to read saved bindings first.", "请先进入游戏读取已保存的绑定。"));
            return;
        }
        java.util.Collections.sort(snapshots);
        String[] users = new String[snapshots.size()];
        for (int i = 0; i < users.length; i++) users[i] = snapshots.get(i).getName().substring(0, 32);
        P5Views.showPickerDialog(activity, t("Usuario", "User", "游戏用户"), users, 0, new P5Views.OnModalPick() {
          @Override public void onPick(int index) {
            String uid = users[index];
            try {
                Map<Integer, Integer> values = ActionRequests.snapshot(read(snapshots.get(index)), uid);
                if (values == null) throw new IOException("Invalid snapshot");
                File latest = null;
                File[] receipts = directory.listFiles();
                if (receipts != null) for (File f : receipts)
                    if (f.getName().startsWith(uid + ".result.") &&
                            (latest == null || f.lastModified() > latest.lastModified())) latest = f;
                if (latest != null) {
                    String scope = directory.getAbsolutePath() + "/" + uid;
                    android.content.SharedPreferences seen = activity.getSharedPreferences(
                            "p5r_action_receipts", Context.MODE_PRIVATE);
                    if (!latest.getName().equals(seen.getString(scope, ""))) {
                        String status = read(latest).trim();
                        seen.edit().putString(scope, latest.getName()).apply();
                        message("confirmed".equals(status)
                                ? t("Solicitud confirmada.", "Request confirmed.", "改键已由游戏冷启动读回确认。")
                                : t("La solicitud no se confirmó. Revisa los valores actuales.",
                                    "Request was not confirmed. Review the current bindings.",
                                    "改键未确认，可能未保存或已被后续修改取代。请重新打开核对当前绑定。"));
                        return;
                    }
                }
                String[] claims = directory.list();
                if (claims == null) throw new IOException("Invalid directory");
                for (String name : claims) if (name.startsWith(uid + ".claimed.")) {
                    message(t("Esperando lectura del juego.", "Waiting for game readback.", "请求已认领，等待游戏冷读核对。"));
                    return;
                }
                File pending = new File(directory, uid + ".pending");
                if (pending.exists()) {
                    ActionRequests.Request request = ActionRequests.decode(read(pending), uid);
                    if (request == null) throw new IOException("Invalid request");
                    P5Views.showMessageDialog(activity, t("Pendiente", "Pending", "待应用"),
                            t("Hay una solicitud pendiente.", "A request is pending.", "已有待应用请求。"),
                            t("Cancelar solicitud", "Cancel request", "取消请求"), new Runnable() {
                                @Override public void run() { cancel(pending, request); }
                            },
                            null, null, t("Volver", "Back", "返回"));
                    return;
                }
                edit(uid, values, new LinkedHashMap<Integer, Integer>());
            } catch (IOException e) { message(t("No se pudo leer la configuración.", "Could not read bindings.", "无法读取绑定。")); }
          }
        });
    }

    private void cancel(File pending, ActionRequests.Request request) {
        File moved = new File(directory, request.uid + ".cancel." + request.id);
        try {
            Files.move(pending.toPath(), moved.toPath(), StandardCopyOption.ATOMIC_MOVE);
            ActionRequests.Request actual = ActionRequests.decode(read(moved), request.uid);
            if (actual == null || !actual.id.equals(request.id)) {
                if (!pending.exists()) Files.move(moved.toPath(), pending.toPath(), StandardCopyOption.ATOMIC_MOVE);
                throw new IOException("Request changed");
            }
            if (!moved.delete()) throw new IOException("Could not remove canceled request");
            open();
        } catch (IOException e) { message(t("No se pudo cancelar la solicitud.", "Could not cancel the request.", "无法取消请求，请重新读取状态。")); }
    }

    private void edit(String uid, Map<Integer, Integer> baseline, Map<Integer, Integer> edits) {
        java.util.ArrayList<GameActions.Action> actions = new java.util.ArrayList<>();
        for (GameActions.Action a : GameActions.ALL) if (a.editable) actions.add(a);
        String[] rows = new String[actions.size() + 3];
        for (int i = 0; i < actions.size(); i++) {
            GameActions.Action a = actions.get(i);
            int mask = GameActions.mask(a, merged(baseline, edits));
            GameActions.Key key = GameActions.keyForMask(mask);
            rows[i] = name(a) + " · " + (key == null ? String.format("0x%04X", mask) : PadStyle.key(key.name, touchStyle));
        }
        rows[actions.size()] = t("Guardar", "Save", "保存");
        rows[actions.size() + 1] = t("Restaurar valores", "Restore defaults", "恢复默认");
        rows[actions.size() + 2] = t("Cancelar", "Cancel", "取消");
        P5Views.showPickerDialog(activity, t("Acciones del juego", "Game actions", "游戏动作改键"), rows, 0, new P5Views.OnModalPick() {
          @Override public void onPick(int index) {
            if (index < actions.size()) {
                GameActions.Action a = actions.get(index);
                String[] keys = new String[GameActions.KEYS.length + 1];
                int current = 0, mask = GameActions.mask(a, merged(baseline, edits));
                for (int i = 0; i < GameActions.KEYS.length; i++) {
                    keys[i] = PadStyle.key(GameActions.KEYS[i].name, touchStyle);
                    if (GameActions.KEYS[i].mask == mask) current = i;
                }
                keys[GameActions.KEYS.length] = t("Cancelar", "Cancel", "取消");
                P5Views.showPickerDialog(activity, name(a), keys, current, new P5Views.OnModalPick() {
                  @Override public void onPick(int key) {
                    if (key < GameActions.KEYS.length) edits.put(a.id, GameActions.KEYS[key].mask);
                    edit(uid, baseline, edits);
                  }
                });
            } else if (index == actions.size()) {
                save(uid, baseline, edits);
            } else if (index == actions.size() + 1) {
                P5Views.showMessageDialog(activity, t("Restaurar valores", "Restore defaults", "恢复默认"),
                        t("Restaurar las acciones editables y sus filas vinculadas.",
                          "Restore editable actions and their managed linked rows.",
                          "恢复可编辑动作及受管理的联动行。游戏会在下次启动时应用。"),
                        t("Restaurar", "Restore", "恢复"), new Runnable() {
                            @Override public void run() {
                                Map<Integer, Integer> defaults = new LinkedHashMap<>();
                                for (GameActions.Action a : actions) defaults.put(a.id, a.defaultMask);
                                publish(uid, baseline, defaults, true);
                            }
                        }, null, null, t("Cancelar", "Cancel", "取消"));
            }
          }
        });
    }

    private Map<Integer, Integer> merged(Map<Integer, Integer> baseline, Map<Integer, Integer> edits) {
        Map<Integer, Integer> values = new LinkedHashMap<>(baseline);
        values.putAll(edits);
        return values;
    }

    private void save(String uid, Map<Integer, Integer> baseline, Map<Integer, Integer> edits) {
        Map<Integer, Integer> followers;
        try { followers = GameActions.followers(baseline, edits, false); }
        catch (IllegalArgumentException e) {
            message(t("Conflicto de vínculos.", "Ambiguous linked actions.", "联动来源有冲突，请调整通用动作。"));
            return;
        }
        Map<Integer, Integer> expanded = new LinkedHashMap<>(edits);
        expanded.putAll(followers);
        java.util.List<int[]> conflicts = GameActions.newConflicts(baseline, expanded);
        boolean confirmKeys = (edits.containsKey(0) && !edits.get(0).equals(baseline.get(0))) ||
                              (edits.containsKey(1) && !edits.get(1).equals(baseline.get(1)));
        if (conflicts.isEmpty() && followers.isEmpty() && !confirmKeys) { publish(uid, baseline, edits); return; }
        StringBuilder text = new StringBuilder();
        if (confirmKeys) text.append(t("La confirmación y cancelación pueden cambiar.",
                "Changing confirm or cancel can affect menu navigation.", "更改决定或取消可能影响菜单操作，请保留可用的确认键。")).append('\n');
        for (Integer id : followers.keySet())
            text.append(t("Vinculado", "Linked", "联动")).append(" · ").append(name(GameActions.find(id))).append('\n');
        for (int[] conflict : conflicts) {
            GameActions.Key key = GameActions.keyForMask(conflict[2]);
            text.append(key == null ? "" : PadStyle.key(key.name, touchStyle)).append(" · ")
                    .append(name(GameActions.find(conflict[0]))).append(" / ")
                    .append(name(GameActions.find(conflict[1]))).append('\n');
        }
        P5Views.showMessageDialog(activity, t("Botones compartidos", "Shared buttons", "共用按键"),
                text.toString(), t("Conservar", "Keep", "保留"), new Runnable() {
                    @Override public void run() { publish(uid, baseline, edits); }
                }, t("Editar", "Edit", "继续编辑"), new Runnable() {
                    @Override public void run() { edit(uid, baseline, edits); }
                }, null);
    }

    private void publish(String uid, Map<Integer, Integer> baseline, Map<Integer, Integer> edits) {
        publish(uid, baseline, edits, false);
    }
    private void publish(String uid, Map<Integer, Integer> baseline, Map<Integer, Integer> edits, boolean reset) {
        File temp = null;
        try {
            ActionRequests.Request request = ActionRequests.create(uid, baseline, edits, reset);
            if (request.changes.isEmpty() && request.derived.isEmpty()) return;
            File pending = new File(directory, uid + ".pending");
            if (pending.exists()) throw new IOException("Request already exists");
            temp = File.createTempFile(uid + ".", ".tmp", directory);
            try (FileOutputStream out = new FileOutputStream(temp)) {
                out.write(ActionRequests.encode(request).getBytes(StandardCharsets.UTF_8));
                out.getFD().sync();
            }
            Files.move(temp.toPath(), pending.toPath(), StandardCopyOption.ATOMIC_MOVE);
            message(t("Solicitud pendiente de lectura.", "Request pending game readback.", "请求已提交，等待游戏读回核对。"));
        } catch (IOException | IllegalArgumentException e) {
            message(t("No se pudo guardar la solicitud.", "Could not save the request.", "无法保存改键请求。"));
        } finally { if (temp != null && temp.exists()) temp.delete(); }
    }
}
