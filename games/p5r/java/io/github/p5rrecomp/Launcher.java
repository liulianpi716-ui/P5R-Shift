package io.github.p5rrecomp;

import android.app.Activity;import android.app.DownloadManager;
import android.content.BroadcastReceiver;
import android.content.IntentFilter;
import java.io.InputStreamReader;
import java.net.HttpURLConnection;
import java.net.URL;
import org.json.JSONArray;
import org.json.JSONObject;
import android.hardware.input.InputManager;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.drawable.Icon;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.provider.Settings;
import android.system.Os;
import android.view.DisplayCutout;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.animation.DecelerateInterpolator;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.FileWriter;
import java.io.InputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.io.StringReader;
import javax.xml.parsers.DocumentBuilderFactory;
import javax.xml.transform.OutputKeys;
import javax.xml.transform.TransformerFactory;
import javax.xml.transform.dom.DOMSource;
import javax.xml.transform.stream.StreamResult;
import org.w3c.dom.Document;
import org.w3c.dom.Element;
import org.w3c.dom.Node;
import org.w3c.dom.NodeList;
import org.xml.sax.EntityResolver;
import org.xml.sax.InputSource;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Persona 5 Royal Android Launcher — Reworked Landscape Command Deck (Direction A: P5 Pause / Calling Card).
 * Preserves 100% compatibility with config.txt, SaveFiles, ImportActivity, ControlsEditor, Lang, and NativeActivity.
 */
public class Launcher extends Activity {
    static final String DATA = "Persona 5 Royal";
    static final int TAB_PLAY = 0;
    static final int TAB_DISPLAY = 1;
    static final int TAB_PERFORMANCE = 2;
    static final int TAB_CONTROLS = 3;
    static final int TAB_FILES = 4;
    static final int TAB_CREDITS = 5;
    static final int TAB_COUNT = 6;

    private static final int UPDATE_PERMISSION_REQUEST = 10;
    private static final String RELEASES_API =
            "https://api.github.com/repos/liulianpi716-ui/P5R-Shift/releases?per_page=100";
    static final int PICK_ZIP = 1, PICK_FOLDER = 2, PICK_GAME = 3, PICK_KEYS = 4,
            PICK_ICON = 5, PREPARE = 6, PICK_CPK = 7, PICK_DRIVER = 8, PICK_WALLPAPER = 9;

    static final String[] FPS_VALUES = {"30", "60", "120"};
    static final String[] FPS_LABELS_ES = {"30 FPS", "60 FPS", "120 FPS (experimental)"};
    static final String[] FPS_LABELS_EN = {"30 FPS", "60 FPS", "120 FPS (Experimental)"};
    static final String[] RESOLUTIONS = {"360p", "480p", "540p", "720p", "1080p", "1440p", "2160p"};
    static final String[] RESOLUTION_LABELS = {"360P", "480P", "540P", "720P", "1080P", "2K", "4K"};

    static final class Option {
        final int tab;
        final String key, es, en;
        final String descEs, descEn;
        final String[] values, labelsEs, labelsEn;
        final boolean modal;
        final int defaultPick;
        int pick;
        View rowView;
        P5Views.SegmentedControl segView;
        P5Views.SlashButton modalBtn;

        Option(int tab, String key, String es, String en, String descEs, String descEn,
               String[] values, String[] labelsEs, String[] labelsEn, int pick, boolean modal) {
            this.tab = tab;
            this.key = key;
            this.es = es;
            this.en = en;
            this.descEs = descEs;
            this.descEn = descEn;
            this.values = values;
            this.labelsEs = labelsEs;
            this.labelsEn = labelsEn;
            this.pick = pick;
            int initial = pick;
            for (String entry : DEFAULT_CONFIG) {
                if (!entry.startsWith(key + "=")) continue;
                String value = entry.substring(key.length() + 1);
                for (int i = 0; i < values.length; i++) if (value.equals(values[i])) initial = i;
                break;
            }
            defaultPick = initial;
            this.modal = modal;
        }
    }

    final List<Option> options = new ArrayList<>();
    final Map<String, String> config = new LinkedHashMap<>();

    private FrameLayout rootFrame;
    private P5BackgroundView bgView;
    private LinearLayout foregroundRoot;
    private final P5Views.NavTabView[] navTabs = new P5Views.NavTabView[TAB_COUNT];
    private final View[] tabPanels = new View[TAB_COUNT];
    private final LinearLayout[] tabLists = new LinearLayout[TAB_COUNT];
    private final ScrollView[] tabScrolls = new ScrollView[TAB_COUNT];
    private final P5Views.SubTabBar[] subTabBars = new P5Views.SubTabBar[TAB_COUNT];
    private final int[] activeSubTab = new int[TAB_COUNT];
    private final int[] subTabCount = new int[TAB_COUNT];
    private final Map<View, Integer> rowSubTabs = new java.util.HashMap<>();
    private int activeTab = TAB_PLAY;

    // Physical controller navigation state
    private P5Views.ControllerHintBar controllerHintBar;
    private boolean controllerMode = false;
    private int focusedRowIdx = 0;
    private int focusedBtnIdx = 0;
    private int stickDirY = 0;
    private int stickDirX = 0;
    private boolean ltDown = false;
    private boolean rtDown = false;
    private long lastTriggerMs = 0L;
    private final Handler stickRepeatHandler = new Handler(Looper.getMainLooper());
    private final Runnable stickRepeatTask = new Runnable() {
        @Override
        public void run() {
            if (stickDirY != 0) {
                onControllerVertical(stickDirY);
                stickRepeatHandler.postDelayed(this, 125L);
            } else if (stickDirX != 0) {
                onControllerHorizontal(stickDirX);
                stickRepeatHandler.postDelayed(this, 145L);
            }
        }
    };

    // Hybrid PLAY buttons: heroPlay shown on TAB_PLAY, pinnedPlay shown on Settings tabs
    private P5Views.SlashButton heroPlay;
    private P5Views.SlashButton pinnedPlay;
    private TextView railStatusText;
    private TextView heroStatusTitle;
    private TextView heroStatusBody;
    private P5Views.AngledRowLayout heroStatusCard;

    private P5Views.AngledRowLayout updateNotice;
    private TextView updateNoticeTitle;
    private TextView updateNoticeBody;
    private P5Views.SlashButton updateNoticeAction;
    private String updateApkUrl;
    private String updateVersion;
    private long updateDownloadId = -1;
    private BroadcastReceiver updateDownloadReceiver;
    private boolean waitingForUpdatePermission;
    // Live spec badges on Home screen
    private P5Views.SpecBadge specRes;
    private P5Views.SpecBadge specView;
    private P5Views.SpecBadge specFps;
    private P5Views.SpecBadge specGfx;
    private P5Views.SpecBadge specExtra;

    // Live file-status subtitles on Files tab
    private TextView gameSub;
    private TextView keysSub;
    private TextView driverSub;
    private TextView wpSub;
    private View wpDimRow;
    private P5Views.SegmentedControl wpDimSeg;
    private View wpMotionRow;
    private P5Views.SegmentedControl wpMotionSeg;
    private View wpHalftoneRow;
    private P5Views.SegmentedControl wpHalftoneSeg;
    private P5Views.SegmentedControl sfxSeg;
    private P5Views.SegmentedControl hapticsSeg;

    private Bitmap currentWallpaperBmp;
    private boolean hasPausedOnce = false;
    private boolean launchingGame = false;
    private int controllerRowStart;
    private final ControllerStyles.Listener controllerListener = new ControllerStyles.Listener(this::refreshControllers);
    private P5Views.IntroOverlayView introOverlay;
    private P5Views.LaunchSlashOverlayView launchOverlay;

    String t(String spanish, String english) { return Lang.t(spanish, english); }

    String label(Option o) {
        if ("NX_P5R_PAD_STYLE".equals(o.key)) {
            String id = TouchDeck.active(config);
            if (TouchDeck.TOUCH.equals(id) || id.startsWith("user_")) return TouchDeck.displayName(config, id);
        }
        return t(o.labelsEs[o.pick], o.labelsEn[o.pick]);
    }

    void showDeckPicker(Option o) {
        List<String> ids = TouchDeck.ids(config);
        String[] names = new String[ids.size()];
        names[0] = TouchDeck.displayName(config, TouchDeck.TOUCH);
        System.arraycopy(labelsOf(o), 0, names, 1, o.values.length);
        for (int i = 1 + o.values.length; i < ids.size(); i++)
            names[i] = TouchDeck.displayName(config, ids.get(i));
        P5Views.showPickerDialog(this, t(o.es, o.en), names, ids.indexOf(TouchDeck.active(config)), index -> {
            String id = ids.get(index);
            load();
            if (TouchDeck.active(config).equals(id)) return;
            try {
                TouchDeck.load(config, id).save(config);
                if (!writeConfig(new File(dataDir(), "config.txt"), config))
                    Toast.makeText(this, "布局保存失败", Toast.LENGTH_SHORT).show();
            } catch (IllegalArgumentException invalid) {
                Toast.makeText(this, "布局数据无效", Toast.LENGTH_SHORT).show();
            }
            refresh();
        }, 1 + o.values.length);
    }

    String[] labelsOf(Option o) {
        String[] out = new String[o.values.length];
        for (int i = 0; i < o.values.length; i++) out[i] = t(o.labelsEs[i], o.labelsEn[i]);
        return out;
    }

    Option findOption(String key) {
        for (Option o : options) {
            if (key.equals(o.key)) return o;
        }
        return null;
    }

    private static File selectedDataDir;

    // Match the native data-root selection before any activity reads or writes settings.
    static void initDataDir(android.content.Context context) {
        File selection = new File(context.getFilesDir(), "data_root.txt");
        boolean isolated = context.getPackageName().endsWith(".nce");
        String path = "";
        try {
            if (selection.isFile()) {
                try (BufferedReader r = new BufferedReader(new FileReader(selection))) {
                    String line = r.readLine();
                    if (line != null) path = line.trim();
                }
            }
            File chosen = path.isEmpty() ? null : new File(path).getCanonicalFile();
            if (isolated) {
                File base = context.getFilesDir().getCanonicalFile();
                if (chosen == null) {
                    chosen = new File(base, "game-data");
                    if (!chosen.isDirectory() && !chosen.mkdirs()) throw new IOException("Cannot create isolated data");
                    try (FileWriter w = new FileWriter(selection)) { w.write(chosen.getPath() + "\n"); }
                }
                if (!new File(path.isEmpty() ? chosen.getPath() : path).isAbsolute()
                        || !chosen.getPath().startsWith(base.getPath() + File.separator))
                    throw new IOException("Invalid isolated data root");
                selectedDataDir = chosen;
                return;
            }
            File own = context.getExternalFilesDir(null);
            if (chosen != null && (new File(chosen, "exefs/main").canRead()
                    || new File(chosen, "analysis/main.bin").canRead())) selectedDataDir = chosen;
            else if (own != null && (new File(own, "exefs/main").canRead()
                    || new File(own, "analysis/main.bin").canRead())) selectedDataDir = own;
            else selectedDataDir = chosen != null ? chosen : new File(Environment.getExternalStorageDirectory(), DATA);
        } catch (IOException e) {
            throw new IllegalStateException("Cannot resolve game data root", e);
        }
    }

    static File dataDir() {
        if (selectedDataDir == null) throw new IllegalStateException("Game data root not initialized");
        return selectedDataDir;
    }

    static final class Api30Helper {
        static boolean isExternalStorageManager() {
            return Environment.isExternalStorageManager();
        }
    }

    static final class Api31Helper {
        static void hookSplashExit(Activity activity, final Runnable onReady) {
            try {
                activity.getSplashScreen().setOnExitAnimationListener(
                        new android.window.SplashScreen.OnExitAnimationListener() {
                            @Override
                            public void onSplashScreenExit(android.window.SplashScreenView splashView) {
                                splashView.remove();
                                onReady.run();
                            }
                        });
            } catch (Throwable ignored) {
            }
        }
    }

    boolean hasAccess() {
        if (Build.VERSION.SDK_INT < 30) {
            return checkSelfPermission(android.Manifest.permission.WRITE_EXTERNAL_STORAGE)
                    == android.content.pm.PackageManager.PERMISSION_GRANTED;
        }
        return Api30Helper.isExternalStorageManager();
    }

    // ---- game file & keys ----

    SharedPreferences prefs() { return getSharedPreferences("game", MODE_PRIVATE); }

    String gameUri() { return prefs().getString("uri", null); }

    private static final String[] SCAN_QUICK = {
        "/storage/emulated/0/p5r", "/storage/emulated/0/P5R",
        "/storage/emulated/0/Download", "/storage/emulated/0/Downloads",
        "/storage/emulated/0/文档", "/storage/emulated/0/Documents",
        "/storage/emulated/0/Android/data", "/storage/emulated/0/游戏",
    };
    private static final int SCAN_MAX_DEPTH = 3;
    private static final int SCAN_MAX_DIRS = 1200;

    private boolean autoScanRunning, cacheReady;
    private int pendingPlay = -1;

    private File previousFolder(Uri uri) {
        if ("file".equals(uri.getScheme())) return new File(uri.getPath()).getParentFile();
        if ("com.android.externalstorage.documents".equals(uri.getAuthority())
                && android.provider.DocumentsContract.isDocumentUri(this, uri)) {
            String id = android.provider.DocumentsContract.getDocumentId(uri);
            if (id.startsWith("primary:") && !id.contains(".."))
                return new File(Environment.getExternalStorageDirectory(), id.substring(8)).getParentFile();
        }
        return null;
    }

    private String identify(Uri uri, String name) {
        File keys = keysFile(this, "prod.keys"), title = keysFile(this, "title.keys");
        try (ParcelFileDescriptor fd = getContentResolver().openFileDescriptor(uri, "r")) {
            return fd == null ? null : Importer.identify(fd.getFd(), name, keys.getPath(),
                    title.isFile() ? title.getPath() : "");
        } catch (IOException | SecurityException ignored) {
            return null;
        }
    }

    void autoLockIfPossible() {
        if (!hasAccess() || autoScanRunning) return;
        autoScanRunning = true;
        String selected = gameUri();
        String name = gameName();
        new Thread(() -> {
            String cached = GameFiles.cachedBuild(dataDir());
            String build = null;
            File match = null;
            try {
                Uri uri = selected == null ? null : Uri.parse(selected);
                boolean readable = uri != null && gameReadable(uri);
                GameFiles found = new GameFiles();
                if (!readable || !hasKeys()) {
                    File parent = uri == null ? null : previousFolder(uri);
                    if (parent != null) found.scan(parent, 0, 1);
                    for (String r : SCAN_QUICK) found.scan(new File(r), 0, 1);
                    for (int pass = 0; pass < 2; ++pass) {
                        if (pass == 1) found.scan(Environment.getExternalStorageDirectory(), SCAN_MAX_DEPTH, SCAN_MAX_DIRS);
                        if (!hasKeys()) copyFoundKeys(found);
                        if (!hasKeys()) continue;
                        if (readable) break;
                        for (File file : found.games) {
                            String id = identify(Uri.fromFile(file), file.getName());
                            if (id == null) continue;
                            if (match == null || id.equals(cached)) {
                                match = file;
                                build = id;
                            }
                            if (cached == null || cached.equals(id)) break;
                        }
                        if (match != null && (cached == null || cached.equals(build))) break;
                        found.games.clear();
                    }
                    if (!readable && !hasKeys() && found.games.size() == 1)
                        match = found.games.iterator().next();
                }
                if (readable && cached != null && hasKeys()) build = identify(uri, name);
            } catch (RuntimeException e) {
                android.util.Log.w("P5R", "Could not check game files", e);
            }
            final File game = match;
            final boolean ready = cached != null && cached.equals(build);
            runOnUiThread(() -> {
                autoScanRunning = false;
                if (isFinishing() || isDestroyed()) return;
                if (!java.util.Objects.equals(selected, gameUri()) || !name.equals(gameName())) {
                    autoLockIfPossible();
                    return;
                }
                if (game != null) prefs().edit().putString("uri", Uri.fromFile(game).toString())
                        .putString("name", game.getName()).apply();
                cacheReady = ready;
                updateReadiness();
                if (pendingPlay >= 0) {
                    int scene = pendingPlay;
                    pendingPlay = -1;
                    onPlayClicked(scene);
                }
            });
        }, "auto-scan").start();
    }

    private void copyFoundKeys(GameFiles found) {
        for (File k : found.findKeys()) {
            if (k == null) continue;
            try (InputStream in = new FileInputStream(k)) {
                importKeys(in);
            } catch (IOException | SecurityException ignored) {}
        }
    }

    private boolean importKeys(InputStream in) throws IOException {
        if (in == null) return false;
        byte[] buf = new byte[1 << 20];
        int n = GameFiles.readKeys(in, buf);
        String target = GameFiles.keyType(buf, n);
        if (target == null) return false;
        File dst = keysFile(this, target);
        dst.getParentFile().mkdirs();
        try (OutputStream out = new FileOutputStream(dst)) {
            out.write(buf, 0, n);
        }
        return target.equals("prod.keys");
    }

    String gameName() { return prefs().getString("name", ""); }

    static File keysFile(Context c, String name) { return new File(new File(c.getFilesDir(), "keys"), name); }

    boolean hasKeys() { return keysFile(this, "prod.keys").length() > 0; }

    boolean gameReadable() {
        return gameReadable(Uri.parse(gameUri()));
    }

    private boolean gameReadable(Uri u) {
        if ("file".equals(u.getScheme())) {  // 自动扫描写入的本地路径
            File f = new File(u.getPath() == null ? "" : u.getPath());
            return f.canRead();
        }
        try (ParcelFileDescriptor f = getContentResolver().openFileDescriptor(u, "r")) {
            return f != null;
        } catch (Exception e) {
            return false;
        }
    }

    boolean prepared() { return cacheReady; }

    String displayName(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) return c.getString(0);
        } catch (Exception ignored) {
        }
        String last = uri.getLastPathSegment();
        return last == null ? "" : last.substring(last.lastIndexOf('/') + 1);
    }

    void pick(int request, String type, boolean multiple) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType(type);
        if (multiple) i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        startActivityForResult(i, request);
    }

    void onGamePicked(Uri uri) {
        String name = displayName(uri);
        String lower = name.toLowerCase(Locale.ROOT);
        if (!lower.endsWith(".nsp") && !lower.endsWith(".xci")) {
            tell(t("Archivo no válido", "Not a game file"),
                    t("Elige el archivo .nsp o .xci del juego base (no el de la actualización).",
                            "Choose the base game's .nsp or .xci file (not the update's)."));
            return;
        }
        try {
            getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
        } catch (Exception ignored) {
        }
        prefs().edit().putString("uri", uri.toString()).putString("name", name).apply();
    }

    void onKeysPicked(Intent data) {
        List<Uri> uris = new ArrayList<>();
        ClipData clip = data.getClipData();
        if (clip != null) {
            for (int k = 0; k < clip.getItemCount(); k++) uris.add(clip.getItemAt(k).getUri());
        } else if (data.getData() != null) {
            uris.add(data.getData());
        }
        boolean prod = false;
        for (Uri uri : uris) {
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                prod |= importKeys(in);
            } catch (Exception ignored) {
            }
        }
        if (!prod && !hasKeys()) {
            tell(t("Claves no válidas", "Not a keys file"),
                    t("Ese archivo no tiene las claves (header_key). Elige el prod.keys de tu consola.",
                            "That file has no keys (header_key). Choose your console's prod.keys."));
        }
    }

    private boolean checkingShaders;
    private void checkShaders() {
        if (!hasAccess()) { askAccess(); return; }
        if (checkingShaders) return;
        checkingShaders = true;
        boolean zh = Lang.current().startsWith("zh");
        File root = dataDir();
        String source = gameUri();
        Toast.makeText(this, zh ? "正在检查着色器，请稍候…" : "Checking shader files…", Toast.LENGTH_LONG).show();
        LocalDiagnostics.worker.execute(() -> {
            GameFiles.ShaderCheck check = null;
            try { check = GameFiles.checkShaders(root); } catch (IOException | SecurityException ignored) {}
            final GameFiles.ShaderCheck c = check;
            runOnUiThread(() -> {
                checkingShaders = false;
                if (isFinishing() || isDestroyed() || !root.equals(dataDir()) || !java.util.Objects.equals(source, gameUri())) return;
                String title = zh ? "着色器检查" : "Shader check";
                String msg = c == null ? (zh ? "无法读取着色器清单。" : "Shader index unavailable.") :
                        String.format(Locale.ROOT, zh ? "清单 %d 项，缺失 %d，大小、文件头或读取异常 %d，翻译失败 %d。" :
                                "%d entries, %d missing, %d invalid or unreadable, %d translation failures.",
                                c.total, c.missing, c.invalid, c.failed);
                if (c != null && c.failed + c.invalid + c.missing == 0) { tell(title, msg); return; }
                if (source == null || !gameReadable() || !hasKeys()) {
                    tell(title, msg + (zh ? "\n请先选好游戏文件和密钥。" : "\nSelect the game file and keys first."));
                    return;
                }
                P5Views.showMessageDialog(this, title, msg + (zh ? "\n可从已选游戏重新生成着色器。保留存档和设置。" :
                        "\nRebuild from the selected game? Saves and settings are preserved."),
                        zh ? "重新生成" : "Rebuild", this::prepare, null, null, zh ? "取消" : "Cancel");
            });
        });
    }

    void prepare() {
        Intent i = new Intent(this, ImportActivity.class);
        i.putExtra(ImportActivity.EXTRA_URI, gameUri());
        i.putExtra(ImportActivity.EXTRA_NAME, gameName());
        startActivityForResult(i, PREPARE);
    }

    boolean openGameForRuntime() {
        try {
            ParcelFileDescriptor f;
            Uri u = Uri.parse(gameUri());
            if ("file".equals(u.getScheme())) {
                // 自动扫描得到的是本地路径：MANAGE_EXTERNAL_STORAGE 下可直接打开
                f = ParcelFileDescriptor.open(new File(u.getPath()), ParcelFileDescriptor.MODE_READ_ONLY);
            } else {
                f = getContentResolver().openFileDescriptor(u, "r");
            }
            if (f == null) return false;
            Os.setenv("NX_GAME_FD", String.valueOf(f.detachFd()), true);
            Os.setenv("NX_GAME_NAME", gameName(), true);
            Os.setenv("NX_KEYS", keysFile(this, "prod.keys").getPath(), true);
            File tk = keysFile(this, "title.keys");
            if (tk.exists()) Os.setenv("NX_TITLE_KEYS", tk.getPath(), true);
            return true;
        } catch (Exception e) {
            return false;
        }
    }

    void onIconPicked(Uri uri) {
        try {
            Bitmap src;
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                src = BitmapFactory.decodeStream(in);
            }
            if (src == null) throw new IllegalArgumentException("not a picture");
            int side = Math.min(src.getWidth(), src.getHeight());
            Bitmap square = Bitmap.createBitmap(src, (src.getWidth() - side) / 2, (src.getHeight() - side) / 2, side, side);
            Bitmap icon = Bitmap.createScaledBitmap(square, 432, 432, true);
            ShortcutManager sm = getSystemService(ShortcutManager.class);
            if (sm == null || !sm.isRequestPinShortcutSupported()) {
                tell(t("Icono", "Icon"), t("Tu pantalla de inicio no admite accesos directos.",
                        "Your home screen does not support shortcuts."));
                return;
            }
            Intent launch = new Intent(this, Launcher.class).setAction(Intent.ACTION_MAIN);
            ShortcutInfo info = new ShortcutInfo.Builder(this, "picture_" + System.currentTimeMillis())
                    .setShortLabel("P5RP").setLongLabel("P5RP").setIcon(Icon.createWithAdaptiveBitmap(icon))
                    .setIntent(launch).build();
            sm.requestPinShortcut(info, null);
            tell(t("Icono", "Icon"), t("Acepta el aviso para poner el acceso directo con tu imagen en la pantalla de inicio.",
                    "Accept the prompt to pin the shortcut with your picture to your home screen."));
        } catch (Exception e) {
            tell(t("Icono", "Icon"), t("No se pudo usar esa imagen.", "That picture could not be used."));
        }
    }

    // ---- custom launcher wallpaper ----

    File wallpaperFile() { return new File(getFilesDir(), "launcher_wallpaper.jpg"); }

    boolean hasCustomWallpaper() { return wallpaperFile().length() > 0; }

    int wallpaperDim() { return Math.max(0, Math.min(2, prefs().getInt("wp_dim", 1))); }

    void setWallpaperDim(int level) {
        int clamped = Math.max(0, Math.min(2, level));
        prefs().edit().putInt("wp_dim", clamped).apply();
        if (bgView != null) bgView.setWallpaperDim(clamped);
    }

    int halftoneMode() {
        return Math.max(P5BackgroundView.HALFTONE_RIBBONS,
                Math.min(P5BackgroundView.HALFTONE_OFF, prefs().getInt("wp_halftone", P5BackgroundView.HALFTONE_RIBBONS)));
    }

    void setHalftoneMode(int mode) {
        int clamped = Math.max(P5BackgroundView.HALFTONE_RIBBONS,
                Math.min(P5BackgroundView.HALFTONE_OFF, mode));
        prefs().edit().putInt("wp_halftone", clamped).apply();
        if (bgView != null) bgView.setHalftoneMode(clamped);
    }

    boolean animatedDefaultWallpaper() {
        return prefs().getBoolean("wp_animated", true);
    }

    void setAnimatedDefaultWallpaper(boolean animated) {
        prefs().edit().putBoolean("wp_animated", animated).apply();
        if (bgView != null) bgView.setAnimatedDefault(animated);
    }

    boolean launcherSfxEnabled() {
        return prefs().getBoolean("launcher_sfx", true);
    }

    void setLauncherSfxEnabled(boolean enabled) {
        prefs().edit().putBoolean("launcher_sfx", enabled).apply();
        P5Feedback.setSfxEnabled(enabled);
    }

    boolean launcherHapticsEnabled() {
        return prefs().getBoolean("launcher_haptics", true);
    }

    void setLauncherHapticsEnabled(boolean enabled) {
        prefs().edit().putBoolean("launcher_haptics", enabled).apply();
        P5Feedback.setHapticsEnabled(enabled);
    }

    void loadWallpaper() {
        if (bgView != null) {
            bgView.setWallpaperDim(wallpaperDim());
            bgView.setHalftoneMode(halftoneMode());
            bgView.setAnimatedDefault(animatedDefaultWallpaper());
        }
        File f = wallpaperFile();
        if (!f.canRead()) {
            if (currentWallpaperBmp != null) {
                currentWallpaperBmp.recycle();
                currentWallpaperBmp = null;
            }
            if (bgView != null) bgView.setWallpaper(null);
            return;
        }
        try {
            Bitmap bmp = BitmapFactory.decodeFile(f.getPath());
            if (currentWallpaperBmp != null && currentWallpaperBmp != bmp) currentWallpaperBmp.recycle();
            currentWallpaperBmp = bmp;
            if (bgView != null) bgView.setWallpaper(bmp);
        } catch (Exception ignored) {
        }
    }

    void onWallpaperPicked(Uri uri) {
        try {
            BitmapFactory.Options bounds = new BitmapFactory.Options();
            bounds.inJustDecodeBounds = true;
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                BitmapFactory.decodeStream(in, null, bounds);
            }
            if (bounds.outWidth <= 0 || bounds.outHeight <= 0) {
                throw new IllegalArgumentException("unreadable image");
            }
            int sample = 1;
            while ((bounds.outWidth / sample) > 2048 || (bounds.outHeight / sample) > 2048) sample *= 2;
            BitmapFactory.Options opts = new BitmapFactory.Options();
            opts.inSampleSize = sample;
            Bitmap decoded;
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                decoded = BitmapFactory.decodeStream(in, null, opts);
            }
            if (decoded == null) throw new IllegalArgumentException("decode failed");
            File dest = wallpaperFile();
            try (OutputStream out = new FileOutputStream(dest)) {
                decoded.compress(Bitmap.CompressFormat.JPEG, 92, out);
            }
            decoded.recycle();
            loadWallpaper();
            updateWallpaperUi();
            Toast.makeText(this, t("Fondo aplicado", "Wallpaper applied"), Toast.LENGTH_SHORT).show();
        } catch (Exception e) {
            tell(t("Fondo de pantalla", "Wallpaper"),
                    t("No se pudo cargar esa imagen.", "Could not load that image."));
        }
    }

    void resetLauncherWallpaper() {
        wallpaperFile().delete();
        loadWallpaper();
        updateWallpaperUi();
        Toast.makeText(this, t("Fondo por defecto restaurado", "Default wallpaper restored"), Toast.LENGTH_SHORT).show();
    }

    void updateWallpaperUi() {
        boolean custom = hasCustomWallpaper();
        if (wpSub != null) {
            wpSub.setText(custom
                    ? t("Imagen personalizada activa", "Custom image active")
                    : t("Fondo por defecto", "Default Wallpaper"));
        }
        if (wpDimRow != null) {
            float alpha = custom ? 1.0f : 0.36f;
            wpDimRow.setTag(alpha);
            wpDimRow.setAlpha(alpha);
        }
        if (wpDimSeg != null) {
            wpDimSeg.setEnabled(custom);
            wpDimSeg.setSelectedIndex(wallpaperDim());
        }
        if (wpMotionRow != null) {
            float alpha = custom ? 0.36f : 1.0f;
            wpMotionRow.setTag(alpha);
            wpMotionRow.setAlpha(alpha);
        }
        if (wpMotionSeg != null) {
            wpMotionSeg.setEnabled(!custom);
            wpMotionSeg.setSelectedIndex(animatedDefaultWallpaper() ? 1 : 0);
        }
        if (wpHalftoneRow != null) {
            float alpha = custom ? 0.36f : 1.0f;
            wpHalftoneRow.setTag(alpha);
            wpHalftoneRow.setAlpha(alpha);
        }
        if (wpHalftoneSeg != null) {
            wpHalftoneSeg.setEnabled(!custom);
            wpHalftoneSeg.setSelectedIndex(halftoneMode());
        }
        if (sfxSeg != null) {
            sfxSeg.setSelectedIndex(launcherSfxEnabled() ? 1 : 0);
        }
        if (hapticsSeg != null) {
            hapticsSeg.setSelectedIndex(launcherHapticsEnabled() ? 1 : 0);
        }
    }

    // ---- data validation ----

    boolean hasData() {
        return new File(dataDir(), "exefs/main").canRead()
                || (!getPackageName().endsWith(".nce") && new File(dataDir(), "analysis/main.bin").canRead());
    }

    static final String[] KNOWN_BUILDS = {
        "708BCACA873EA32B",  // US
        "B78A03E489E5BD92",  // EU
        "6E1F4CAE92A28C91",  // JP
        "2F2253ACD6BE5D87"   // Asia
    };

    String wrongBuild() {
        File main = new File(dataDir(), "exefs/main");
        if (!main.canRead()) return null;
        byte[] id = new byte[8];
        try (java.io.RandomAccessFile f = new java.io.RandomAccessFile(main, "r")) {
            f.seek(0x40);
            f.readFully(id);
        } catch (java.io.IOException e) {
            return "?";
        }
        StringBuilder hex = new StringBuilder();
        for (byte b : id) hex.append(String.format("%02X", b & 0xFF));
        String have = hex.toString();
        for (String k : KNOWN_BUILDS) {
            if (have.equals(k)) return null;
        }
        return have;
    }

    // ---- lifecycle ----

    @Override
    protected void onCreate(Bundle state) {
        initDataDir(this);
        LocalDiagnostics.enter(this,"launcher");
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
        if (Build.VERSION.SDK_INT >= 28) {
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            getWindow().setAttributes(lp);
        }
        hideSystemBars();
        P5Feedback.init(this);
        P5Feedback.setSfxEnabled(launcherSfxEnabled());
        P5Feedback.setHapticsEnabled(launcherHapticsEnabled());
        writeDefaultConfigIfMissing();  // 全新安装：首次启动写入调好的默认画质
        initOptions(options);
        boolean playIntro = (state == null);
        buildUi(playIntro);
        loadWallpaper();
        if (playIntro && Build.VERSION.SDK_INT >= 31) {
            Api31Helper.hookSplashExit(this, new Runnable() {
                @Override
                public void run() { startPendingIntro(); }
            });
        }
        registerUpdateDownloadReceiver();
        if ("io.github.liulianpi716.p5rshift".equals(getPackageName())) checkForUpdatesOnLaunch();
        // 首次启动也要试一次自动锁定：此时若权限已给，就直接省掉手动选文件那两步。
        autoLockIfPossible();
        if (state == null && getPackageName().endsWith(".nce")
                && (getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) != 0
                && getIntent().getBooleanExtra("p5r_mod_manager", false)) {
            new PatchManager(this).open(null);
            return;
        }
        if (state == null && getPackageName().endsWith(".nce")
                && (getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) != 0
                && getIntent().getBooleanExtra("p5r_report_preview", false)) {
            selectTab(TAB_FILES, 2, false);
            LocalDiagnostics.preview(this);
            return;
        }
        launchDirectSceneOnColdStart(state == null);
    }

    private void launchDirectSceneOnColdStart(boolean coldStart) {
        Intent intent = getIntent();
        if (intent == null || !intent.hasExtra("p5r_scene_test")) return;
        int scene = intent.getIntExtra("p5r_scene_test", 0);
        intent.removeExtra("p5r_scene_test");
        if (!coldStart || (getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) == 0)
            return;
        if (scene == 14 && getPackageName().endsWith(".nce") && hasAccess()) {
            refresh();
            onPlayClicked(scene);
            return;
        }
        File sceneFile = scene == 13
                ? new File(getFilesDir(), "p5r-bookmark.bin")
                : new File(new File(dataDir(), "mods/_P5RSceneBench"), scene + ".CPK");
        if ((scene != 13 && scene != 101 && scene != 104 && scene != 150) || !sceneFile.isFile() || !hasAccess()) return;
        refresh();  // load the saved options before the launch path saves them
        onPlayClicked(scene);
    }

    private void startPendingIntro() {
        if (introOverlay != null) {
            final P5Views.IntroOverlayView v = introOverlay;
            introOverlay = null;
            v.post(new Runnable() {
                @Override
                public void run() { v.play(); }
            });
        }
    }

    private boolean checkExits;

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus && checkExits && !launchingGame) {
            checkExits = false;
            LocalDiagnostics.check(this);
        }
        if (hasFocus) {
            hideSystemBars();
            if (introOverlay != null) {
                if (Build.VERSION.SDK_INT >= 31) {
                    // Fallback if OS skipped splash exit callback (e.g., warm launch)
                    introOverlay.postDelayed(new Runnable() {
                        @Override
                        public void run() { startPendingIntro(); }
                    }, 180);
                } else {
                    startPendingIntro();
                }
            }
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        getSystemService(InputManager.class).unregisterInputDeviceListener(controllerListener);
        hasPausedOnce = true;
        if (bgView != null) bgView.setHostResumed(false);
        stickDirX = 0;
        stickDirY = 0;
        stickRepeatHandler.removeCallbacks(stickRepeatTask);
    }

    @Override
    protected void onResume() {
        super.onResume();
        checkExits = true;
        LocalDiagnostics.enter(this,"launcher");
        getSystemService(InputManager.class).registerInputDeviceListener(controllerListener, null);
        if (waitingForUpdatePermission) {
            waitingForUpdatePermission = false;
            if (canRequestPackageInstalls()) beginUpdateDownload();
            else Toast.makeText(this, t("Permiso de instalación no concedido", "Install permission was not granted"),
                    Toast.LENGTH_LONG).show();
        }
        launchingGame = false;
        if (launchOverlay != null && rootFrame != null) {
            rootFrame.removeView(launchOverlay);
            launchOverlay = null;
        }
        hideSystemBars();
        // 刚拿到“所有文件访问权限”回来：补写默认配置（首次若因权限没写成，这里自愈），再自动锁定游戏与密钥。
        writeDefaultConfigIfMissing();
        autoLockIfPossible();
        refresh();
        refreshControllers();
        if (bgView != null) {
            bgView.setHostResumed(true);
            if (hasPausedOnce) bgView.triggerSlash();
        }
    }

    @Override
    protected void onDestroy() {
        if (updateDownloadReceiver != null) {
            try { unregisterReceiver(updateDownloadReceiver); } catch (Exception ignored) {}
            updateDownloadReceiver = null;
        }
        super.onDestroy();
        P5Feedback.release();
        if (currentWallpaperBmp != null) {
            currentWallpaperBmp.recycle();
            currentWallpaperBmp = null;
        }
    }

    @SuppressWarnings("deprecation")
    private void hideSystemBars() {
        View decor = getWindow().getDecorView();
        decor.setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                        | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_FULLSCREEN);
    }

    private static final String[] ACTION_OPTIONS = {
        "NX_TOUCH_ACTION_EYE", "NX_TOUCH_ACTION_RUN", "NX_TOUCH_ACTION_SOUND", "NX_TOUCH_ACTION_GUIDE"
    };

    static void initOptions(List<Option> options) {
        // DISPLAY (Resolution & Scaling -> Image Enhancement -> Widescreen & Framing -> Language)
        options.add(new Option(TAB_DISPLAY, "RESOLUTION",
                "Resolución 3D", "3D Resolution",
                "Resolución 3D interna. La interfaz se mantiene en 1080p.",
                "Internal 3D resolution. The interface stays at 1080p.",
                RESOLUTIONS, RESOLUTION_LABELS, RESOLUTION_LABELS, 3, true));
        options.add(new Option(TAB_DISPLAY, "SHARPEN_MODE",
                "Nitidez y reescalado", "Sharpening & Upscaling",
                "CAS es ligero y sin halos; FSR 1.0 reescala a resolución nativa",
                "CAS is fast & ring-free; FSR 1.0 upscales to native display",
                new String[] {"off", "cas", "fsr"},
                new String[] {"NO", "CAS", "FSR 1.0"},
                new String[] {"OFF", "CAS", "FSR 1.0"}, 0, false));
        options.add(new Option(TAB_DISPLAY, "SHARPEN_STRENGTH",
                "Intensidad de nitidez", "Sharpening Strength",
                "Ajusta la fuerza de CAS o FSR 1.0 cuando está activo",
                "Tunes CAS or FSR 1.0 sharpening intensity when enabled",
                new String[] {"subtle", "med", "strong"},
                new String[] {"SUAVE", "MEDIO", "FUERTE"},
                new String[] {"SUBTLE", "MED", "STRONG"}, 1, false));
        options.add(new Option(TAB_DISPLAY, "NX_FXAA",
                "Suavizado de bordes (FXAA)", "Anti-Aliasing (FXAA)",
                "Suaviza los dientes de sierra 3D con bajo coste en GPU",
                "Smooths 3D stair-stepping jaggies with low GPU overhead",
                new String[] {"0", "1"},
                new String[] {"NO", "SÍ"},
                new String[] {"OFF", "ON"}, 0, false));
        options.add(new Option(TAB_DISPLAY, "NX_COLOR_PROFILE",
                "Perfil de color", "Color Profile",
                "Realza vibrancia y contraste sin coste de rendimiento",
                "Zero-cost vibrance and contrast punch in the present pass",
                new String[] {"0", "1", "2"},
                new String[] {"NORMAL", "VÍVIDO", "P5 POP"},
                new String[] {"DEFAULT", "VIVID", "P5 POP"}, 0, false));
        options.add(new Option(TAB_DISPLAY, "NX_ULTRAWIDE",
                "Pantalla ancha real (Hor+)", "True Widescreen (Hor+)",
                "Amplía el campo de visión horizontal en pantallas 20:9 / 21:9",
                "Expands horizontal 3D FOV to fill 20:9 / 21:9 displays",
                new String[] {"0", "1"},
                new String[] {"NO", "HOR+"},
                new String[] {"OFF", "HOR+"}, 0, false));
        options.add(new Option(TAB_DISPLAY, "NX_UW_STRETCH_UI",
                "Interfaz en Hor+", "Hor+ UI Framing",
                "Mantener UI en 16:9 centrado o estirarla a los bordes",
                "Keep UI undistorted 16:9 centered or stretch edge-to-edge",
                new String[] {"0", "1"},
                new String[] {"16:9", "COMPLETA"},
                new String[] {"16:9", "FULL"}, 0, false));
        options.add(new Option(TAB_DISPLAY, "NX_STRETCH",
                "Estirar imagen 16:9", "Fullscreen Stretch",
                "Estira la imagen 16:9 a toda la pantalla (desactivado en Hor+)",
                "Stretches 16:9 output to screen edges (disabled when Hor+ is on)",
                new String[] {"0", "1"},
                new String[] {"NO", "SÍ"},
                new String[] {"OFF", "ON"}, 0, false));
        options.add(new Option(TAB_DISPLAY, "language",
                "Idioma de textos y subtítulos", "Text & Subtitle Language",
                "Idioma del texto del juego (las voces se eligen dentro del juego)",
                "In-game text language (voice track is chosen in-game)",
                new String[] {"auto", "en-US", "es", "fr", "de", "it", "ja", "ko", "zh-Hans", "zh-Hant"},
                new String[] {"Automático", "English", "Español", "Français", "Deutsch",
                        "Italiano", "日本語", "한국어", "简体中文", "繁體中文"},
                new String[] {"Automatic", "English", "Español", "Français", "Deutsch",
                        "Italiano", "日本語", "한국어", "简体中文", "繁體中文"}, 0, true));

        // PERFORMANCE (Engine & Pacing -> Visual Quality -> Diagnostics)
        options.add(new Option(TAB_PERFORMANCE, "NX_FPS_CAP",
                "Límite de FPS", "Frame Rate Cap",
                "120 FPS solo está disponible en algunas escenas. Reinicia el juego para aplicar los cambios.",
                "120 FPS is available in some scenes. Restart the game to apply changes.",
                FPS_VALUES, FPS_LABELS_ES, FPS_LABELS_EN, 0, true));
        options.add(new Option(TAB_PERFORMANCE, "NX_REPLAY_THREAD",
                "Hilo de replay asíncrono", "Async Replay Thread",
                "Separa la grabación de comandos del replay de Vulkan (más FPS)",
                "Overlaps command recording and Vulkan replay across Big cores",
                new String[] {"0", "1"},
                new String[] {"NO", "SÍ"},
                new String[] {"OFF", "ON"}, 0, false));
        options.add(new Option(TAB_PERFORMANCE, "NX_ASYNC_PIPELINES",
                "Compilación de shaders", "Shader Compilation",
                "Asíncrono evita tirones; Síncrono evita texturas blancas al entrar a zonas nuevas",
                "Async avoids hitches (surfaces pop in); Sync compiles on load (no white pop-in)",
                new String[] {"2", "0"},
                new String[] {"ASÍNCRONO", "SÍNCRONO"},
                new String[] {"ASYNC", "SYNC"}, 0, false));
        options.add(new Option(TAB_PERFORMANCE, "GRAPHICS",
                "Calidad de texturas", "Texture Quality",
                "Sesgo de mipmaps (Nítido usa -0.5 para mayor detalle)",
                "Texture mipmap LOD bias (Sharp uses -0.5 for crisper detail)",
                new String[] {"low", "medium", "high", "sharp"},
                new String[] {"BAJO", "MEDIO", "ALTO", "NÍTIDO"},
                new String[] {"LOW", "MED", "HIGH", "SHARP"}, 0, false));
        options.add(new Option(TAB_PERFORMANCE, "NX_MAX_ANISO",
                "Filtro anisotrópico", "Anisotropic Filtering",
                "Claridad en suelos y calles en ángulo (4X es casi gratis en Mali)",
                "Sharpens angled floors, streets & walls (4X is nearly free)",
                new String[] {"auto", "2", "4", "8", "16"},
                new String[] {"AUTO", "2X", "4X", "8X", "16X"},
                new String[] {"AUTO", "2X", "4X", "8X", "16X"}, 0, false));
        options.add(new Option(TAB_PERFORMANCE, "NX_SHADOWS",
                "Sombras dinámicas", "Dynamic Shadows",
                "Desactivarlas ahorra ~9% de GPU en escenas 3D",
                "Disabling skips shadow map passes (~9% GPU savings)",
                new String[] {"0", "1"},
                new String[] {"NO", "SÍ"},
                new String[] {"OFF", "ON"}, 0, false));
        options.add(new Option(TAB_PERFORMANCE, "NX_MALI_LOW_SHADOWS",
                "Calidad de sombras", "Shadow Map Scale",
                "0.5x reduce el coste de sombras cuando están activas",
                "0.5x half-resolution shadows when shadows are enabled",
                new String[] {"1", "0"},
                new String[] {"0.5X", "1.0X"},
                new String[] {"0.5X", "1.0X"}, 0, false));
        options.add(new Option(TAB_PERFORMANCE, "NX_DISABLE_BLOOM",
                "Post-procesado (Bloom)", "Bloom Post-Processing",
                "Desactivarlo omite 12 pasadas de desenfoque HDR por frame",
                "Disabling skips 12 HDR bloom blur passes per frame",
                new String[] {"1", "0"},
                new String[] {"NO", "SÍ"},
                new String[] {"OFF", "ON"}, 1, false));
        options.add(new Option(TAB_PERFORMANCE, "NX_NO_CROWD",
                "Multitudes de NPCs", "Crowd NPCs",
                "Desactivarlas mejora los FPS en zonas llenas como Shibuya",
                "Disabling removes background crowds for higher FPS in cities",
                new String[] {"1", "0"},
                new String[] {"NO", "SÍ"},
                new String[] {"OFF", "ON"}, 1, false));
        options.add(new Option(TAB_PERFORMANCE, "NX_SHOW_FPS",
                "Contador de FPS", "FPS Counter",
                "Muestra la tasa de fotogramas en pantalla durante el juego",
                "Displays live frame rate overlay while playing",
                new String[] {"0", "1"},
                new String[] {"NO", "SÍ"},
                new String[] {"OFF", "ON"}, 0, false));
        options.add(new Option(TAB_FILES, "NX_ENABLE_LOG",
                "Registro de depuración (nx.log)", "Debug Logging (nx.log)",
                "Graba detalles del motor y GPU en nx.log (los cierres se guardan siempre)",
                "Records engine & GPU details to nx.log (crashes are always logged automatically)",
                new String[] {"0", "1"},
                new String[] {"NO", "SÍ"},
                new String[] {"OFF", "ON"}, 1, false));

        // CONTROLS (Touchscreen -> Gamepad)
        options.add(new Option(TAB_CONTROLS, "NX_TOUCH_SHOW",
                "Controles táctiles", "On-Screen Controls",
                "Habilita o desactiva el mando virtual táctil",
                "Enable or disable the virtual touchscreen overlay",
                new String[] {"0", "1"},
                new String[] {"NO", "SÍ"},
                new String[] {"OFF", "ON"}, 1, false));
        options.add(new Option(TAB_CONTROLS, "NX_P5R_PAD_STYLE",
                "Estilo de botones táctiles", "Virtual Button Style",
                "Elige el aspecto y la distribución de los botones en pantalla.",
                "Choose the on-screen button appearance and layout.",
                PadStyle.VALUES, new String[]{"Switch","Xbox","PS4","PS5","Teclado"}, PadStyle.LABELS, 1, true));
        options.add(new Option(TAB_CONTROLS, "NX_TOUCH_HIDE",
                "Ocultar controles táctiles", "Hide Touch Controls",
                "Oculta los gráficos táctiles manteniendo la entrada activa",
                "Keep touch controls invisible while still accepting touches",
                new String[] {"0", "1"},
                new String[] {"NO", "SÍ"},
                new String[] {"OFF", "ON"}, 0, false));
        options.add(new Option(TAB_CONTROLS, "NX_TOUCH_IDLE_DIM",
                "Atenuar al estar inactivo", "Dim idle controls",
                "Reduce la opacidad tras 8 segundos sin tocar la pantalla",
                "Dim touch controls after 8 seconds without touch input",
                new String[] {"0", "1"},
                new String[] {"NO", "SÍ"},
                new String[] {"OFF", "ON"}, 1, false));
        options.add(new Option(TAB_CONTROLS, "NX_TOUCH_OPACITY",
                "Opacidad de botones", "Button Opacity",
                "Transparencia del mando táctil sobre el juego",
                "Transparency of on-screen touch controls",
                new String[] {"50", "85", "100"},
                new String[] {"50%", "85%", "100%"},
                new String[] {"50%", "85%", "100%"}, 1, false));
        options.add(new Option(TAB_CONTROLS, "NX_TOUCH_HAPTICS",
                "Vibración al pulsar", "Button Vibration",
                "Vibra al pulsar los botones en pantalla (independiente de la vibración del juego)",
                "A click under the thumb when a touch button is pressed (separate from in-game rumble)",
                new String[] {"0", "35", "60", "100"},
                new String[] {"NO", "SUAVE", "NORMAL", "FUERTE"},
                new String[] {"OFF", "SOFT", "NORMAL", "STRONG"}, 0, false));
        options.add(new Option(TAB_CONTROLS, "NX_STICK_SENSITIVITY",
                "Sensibilidad palanca táctil", "Touch Stick Sensitivity",
                "Velocidad de respuesta del stick izquierdo táctil",
                "Response multiplier for the virtual left analog stick",
                new String[] {"50", "75", "100", "125", "150", "200"},
                new String[] {"50%", "75%", "100%", "125%", "150%", "200%"},
                new String[] {"50%", "75%", "100%", "125%", "150%", "200%"}, 2, true));
        options.add(new Option(TAB_CONTROLS, "NX_CAMERA_SENSITIVITY",
                "Sensibilidad de la rueda de cámara", "Camera Wheel Sensitivity",
                "Velocidad de giro al arrastrar la rueda de cámara",
                "Rotation speed when dragging the camera wheel",
                new String[] {"50%", "75%", "100%", "125%", "150%", "175%", "200%", "225%", "250%", "275%", "300%"},
                new String[] {"50%", "75%", "100%", "125%", "150%", "175%", "200%", "225%", "250%", "275%", "300%"},
                new String[] {"50%", "75%", "100%", "125%", "150%", "175%", "200%", "225%", "250%", "275%", "300%"}, 2, true));
        options.add(new Option(TAB_CONTROLS, "NX_TOUCH_CAMERA_SENS",
                "Sensibilidad táctil de cámara", "Touch View Sensitivity",
                "Cuánto gira la cámara con el mismo movimiento del dedo",
                "How far the camera turns for the same finger movement",
                TOUCH_SENS_VALUES, TOUCH_SENS_LABELS, TOUCH_SENS_LABELS, 6, true));
        options.add(new Option(TAB_CONTROLS, "NX_CAMERA_MODE",
                "Modo de control de c谩mara", "Camera Control Mode",
                "El modo táctil usa el ratón y oculta la rueda derecha; conserva el stick izquierdo y los botones",
                "Touchscreen uses mouse input and hides the right camera wheel; movement stick and buttons stay",
                new String[] {"touch", "float", "fixed"},
                new String[] {"Táctil", "Rueda m贸vil", "Rueda fija"},
                new String[] {"Touchscreen", "Floating wheel", "Fixed wheel"}, 0, false));
        options.add(new Option(TAB_CONTROLS, "NX_TOUCH_HIDE_MOUSE",
                "Ocultar cursor del ratón", "Hide Mouse Cursor",
                "Oculta el cursor del ratón en pantalla sin afectar al tacto",
                "Hides the on-screen mouse cursor while touch input keeps working",
                new String[] {"0", "1"},
                new String[] {"NO", "SÍ"},
                new String[] {"OFF", "ON"}, 0, false));
        options.add(new Option(TAB_CONTROLS, "NX_GAMEPAD_LAYOUT",
                "Distribución de mando no reconocido", "Unrecognized Controller Layout",
                "Solo para mandos sin identificar. Elige la posición de A y B.",
                "Only for unidentified controllers. Choose the A/B layout.",
                new String[] {"0", "1"},
                new String[] {"NINTENDO", "XBOX / PC"},
                new String[] {"NINTENDO", "XBOX / PC"}, 0, false));
        options.add(new Option(TAB_CONTROLS, "NX_P5R_PROMPT_STYLE",
                "Iconos de botones en el juego", "In-Game Button Icons",
                "Automático sigue la entrada activa. Una selección fija solo cambia los iconos.",
                "Auto follows the active input. A fixed choice changes icons only.",
                new String[] {"auto", "switch", "xbox", "ps4", "ps5", "keyboard"},
                new String[] {"Automático", "Switch", "Xbox", "PS4", "PS5", "Teclado"},
                new String[] {"Automatic", "Switch", "Xbox", "PS4", "PS5", "Keyboard"}, 0, true));
        String[] titles = {"第三只眼常驻", "疾跑常驻", "按键音效"};
        for (int i = 0; i < titles.length; i++) {
            String help = i == 2 ? "点击触屏动作按钮时播放音效" : "开启后点按切换，关闭后按住生效";
            options.add(new Option(TAB_CONTROLS, ACTION_OPTIONS[i], titles[i], titles[i], help, help,
                    new String[]{"0","1"}, new String[]{"关","开"}, new String[]{"关","开"}, 1, false));
        }
        String guideHelp = "控制探索时左下角的按键提示。全部显示仅显示当前场景可用的提示。";
        String[] guideModes = {"跟随游戏","全部显示","全部隐藏"};
        options.add(new Option(TAB_CONTROLS, "NX_TOUCH_ACTION_GUIDE", "探索按键提示", "探索按键提示",
                guideHelp, guideHelp, new String[]{"0","1","2"}, guideModes, guideModes, 0, false));
        options.add(new Option(TAB_CONTROLS, "NX_P5R_SKIP_INTRO",
                "Saltar introducción", "Skip Startup Intro",
                "Pulsa para saltar logos y vídeos antes del título. Las pantallas de red se mantienen.",
                "Skips startup logos and movies. Network screens and the title remain manual.",
                new String[] {"0", "1"}, new String[] {"OFF", "ON"}, new String[] {"OFF", "ON"}, 0, false));
        options.add(new Option(TAB_CONTROLS, "NX_P5R_CHEATS",
                "Modo de trucos", "Cheat Mode",
                "Permite usar funciones de trucos dentro del juego. Se recomienda guardar una copia de la partida.",
                "Allows cheat features in game. It is recommended to keep a separate save.",
                new String[] {"0", "1"}, new String[] {"OFF", "ON"}, new String[] {"OFF", "ON"}, 0, false));
    }

    // ---- UI construction (Direction A: P5 Pause / Calling Card) ----

    private void buildUi(boolean playIntro) {
        FrameLayout root = new FrameLayout(this);
        rootFrame = root;
        root.setBackgroundColor(P5Theme.INK_BLACK);

        // Full-bleed background canvas
        bgView = new P5BackgroundView(this);
        root.addView(bgView, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));

        // Foreground two-zone landscape deck (respects display cutouts)
        foregroundRoot = new LinearLayout(this);
        foregroundRoot.setOrientation(LinearLayout.HORIZONTAL);
        foregroundRoot.setClipChildren(false);
        foregroundRoot.setClipToPadding(false);
        root.addView(foregroundRoot, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));

        foregroundRoot.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
            @Override
            public WindowInsets onApplyWindowInsets(View v, WindowInsets insets) {
                int left = 0, right = 0, top = 0, bottom = 0;
                if (Build.VERSION.SDK_INT >= 28) {
                    DisplayCutout dc = insets.getDisplayCutout();
                    if (dc != null) {
                        left = dc.getSafeInsetLeft();
                        right = dc.getSafeInsetRight();
                        top = dc.getSafeInsetTop();
                        bottom = dc.getSafeInsetBottom();
                    }
                }
                v.setPadding(left, top, right, bottom);
                return insets;
            }
        });

        // LEFT COMMAND RAIL
        LinearLayout leftRail = buildLeftRail();
        foregroundRoot.addView(leftRail, new LinearLayout.LayoutParams(
                dp(236), LinearLayout.LayoutParams.MATCH_PARENT));

        // RIGHT DYNAMIC STAGE + ADAPTIVE CONTROLLER HINT BAR
        LinearLayout rightCol = new LinearLayout(this);
        rightCol.setOrientation(LinearLayout.VERTICAL);
        rightCol.setClipChildren(false);
        rightCol.setClipToPadding(false);
        rightCol.setPadding(dp(34), dp(14), dp(22), dp(10));
        foregroundRoot.addView(rightCol, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.MATCH_PARENT, 1f));

        FrameLayout rightStage = new FrameLayout(this);
        rightStage.setClipChildren(false);
        rightStage.setClipToPadding(false);
        rightCol.addView(rightStage, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

        controllerHintBar = new P5Views.ControllerHintBar(this);
        controllerHintBar.setVisibility(View.GONE);
        LinearLayout.LayoutParams hbLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(26));
        hbLp.topMargin = dp(4);
        rightCol.addView(controllerHintBar, hbLp);

        tabPanels[TAB_PLAY] = buildPlayPanel();
        tabPanels[TAB_DISPLAY] = buildSettingsPanel(TAB_DISPLAY, t("PANTALLA", "DISPLAY"), "");
        tabPanels[TAB_PERFORMANCE] = buildSettingsPanel(TAB_PERFORMANCE, t("RENDIMIENTO", "PERFORMANCE"), "");
        tabPanels[TAB_CONTROLS] = buildControlsPanel();
        tabPanels[TAB_FILES] = buildFilesPanel();
        tabPanels[TAB_CREDITS] = buildCreditsPanel();

        for (int i = 0; i < TAB_COUNT; i++) {
            tabPanels[i].setVisibility(i == TAB_PLAY ? View.VISIBLE : View.GONE);
            rightStage.addView(tabPanels[i], new FrameLayout.LayoutParams(
                    FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        }

        if (playIntro) {
            introOverlay = new P5Views.IntroOverlayView(this);
            root.addView(introOverlay, new FrameLayout.LayoutParams(
                    FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        }

        buildUpdateNotice(root);
        setContentView(root);
        selectTab(TAB_PLAY, false);
    }

    private LinearLayout buildLeftRail() {
        LinearLayout rail = new LinearLayout(this);
        rail.setOrientation(LinearLayout.VERTICAL);
        rail.setClipChildren(false);
        rail.setClipToPadding(false);
        rail.setPadding(dp(12), dp(12), dp(12), dp(12));

        // Ransom-cut P5R Masthead
        P5Views.CutTitleView masthead = new P5Views.CutTitleView(this);
        LinearLayout.LayoutParams mhLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(58));
        mhLp.bottomMargin = dp(8);
        rail.addView(masthead, mhLp);

        // 6 Slanted Pause-Menu Tabs
        final String[] tabNames = {
            t("JUGAR", "PLAY"),
            t("PANTALLA", "DISPLAY"),
            t("RENDIMIENTO", "PERFORMANCE"),
            t("CONTROLES", "CONTROLS"),
            t("ARCHIVOS", "FILES"),
            t("CRÉDITOS", "CREDITS")
        };
        final String[] tabNums = {"01", "02", "03", "04", "05", "06"};

        LinearLayout navGroup = new LinearLayout(this);
        navGroup.setOrientation(LinearLayout.VERTICAL);
        navGroup.setClipChildren(false);
        for (int i = 0; i < TAB_COUNT; i++) {
            final int idx = i;
            P5Views.NavTabView tab = new P5Views.NavTabView(this, tabNames[i], tabNums[i]);
            tab.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    selectTab(idx, true);
                }
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, dp(40));
            lp.bottomMargin = dp(3);
            navGroup.addView(tab, lp);
            navTabs[i] = tab;
        }
        // Wrap navGroup in a lightweight flex spacer so bottom pinned Play sits cleanly at the foot
        ScrollView navScroll = new ScrollView(this);
        navScroll.setVerticalScrollBarEnabled(false);
        navScroll.setOverScrollMode(View.OVER_SCROLL_NEVER);
        navScroll.setClipChildren(false);
        navScroll.addView(navGroup);
        rail.addView(navScroll, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

        // Hybrid Pinned PLAY button (hidden on TAB_PLAY, visible on all other tabs)
        pinnedPlay = new P5Views.SlashButton(this, t("JUGAR", "PLAY"), true, 46);
        pinnedPlay.setOnLongClickListener(sceneTestListener);
        pinnedPlay.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { onPlayClicked(); }
        });
        LinearLayout.LayoutParams ppLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(46));
        ppLp.topMargin = dp(6);
        ppLp.rightMargin = dp(18);
        rail.addView(pinnedPlay, ppLp);

        // Compact bottom version / alert stamp
        railStatusText = new TextView(this);
        railStatusText.setTypeface(P5Theme.monoBold());
        railStatusText.setTextSize(10.5f);
        railStatusText.setTextColor(P5Theme.MUTED_TEXT);
        railStatusText.setSingleLine(true);
        railStatusText.setEllipsize(android.text.TextUtils.TruncateAt.END);
        railStatusText.setPadding(dp(6), dp(5), dp(14), 0);
        rail.addView(railStatusText);

        return rail;
    }

    private View buildPlayPanel() {
        LinearLayout panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setClipChildren(false);

        // Top-right: Active Profile Spec Badges
        LinearLayout specBar = new LinearLayout(this);
        specBar.setOrientation(LinearLayout.HORIZONTAL);
        specBar.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        specBar.setClipChildren(false);

        specRes = addSpecBadge(specBar, "RES", "540P", true, TAB_DISPLAY, 0);
        specView = addSpecBadge(specBar, "VIEW", "16:9", false, TAB_DISPLAY, 2);
        specFps = addSpecBadge(specBar, "FPS", "30", false, TAB_PERFORMANCE, 0);
        specGfx = addSpecBadge(specBar, "GFX", "LOW", false, TAB_PERFORMANCE, 1);
        specExtra = addSpecBadge(specBar, "ENH", "OFF", false, TAB_DISPLAY, 1);
        addSpecBadge(specBar, "LOGS", "EXPORT", false, TAB_FILES, 2);
        panel.addView(specBar, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        // Breathing space so procedural P5 art or custom wallpaper shines
        View spacer = new View(this);
        panel.addView(spacer, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

        // Bottom Launch Bar: READY TO PLAY status box directly beside Hero PLAY Slash Button
        LinearLayout bottomRow = new LinearLayout(this);
        bottomRow.setOrientation(LinearLayout.HORIZONTAL);
        bottomRow.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        bottomRow.setClipChildren(false);

        heroStatusCard = new P5Views.AngledRowLayout(this);
        heroStatusCard.setOrientation(LinearLayout.VERTICAL);
        heroStatusCard.setGravity(Gravity.CENTER_VERTICAL);
        heroStatusTitle = new TextView(this);
        heroStatusTitle.setTypeface(P5Theme.displayBold());
        heroStatusTitle.setTextSize(13f);
        heroStatusTitle.setSingleLine(true);
        heroStatusTitle.setTextColor(P5Theme.ACID_YELLOW);
        heroStatusCard.addView(heroStatusTitle);

        heroStatusBody = new TextView(this);
        heroStatusBody.setTypeface(P5Theme.bodyRegular());
        heroStatusBody.setTextSize(11.5f);
        heroStatusBody.setTextColor(P5Theme.PAPER_WHITE);
        heroStatusBody.setSingleLine(true);
        heroStatusBody.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
        heroStatusCard.addView(heroStatusBody);

        LinearLayout.LayoutParams stLp = new LinearLayout.LayoutParams(0, dp(58), 1f);
        stLp.rightMargin = dp(12);
        bottomRow.addView(heroStatusCard, stLp);

        heroPlay = new P5Views.SlashButton(this, t("JUGAR", "PLAY"), true, 62);
        heroPlay.setOnLongClickListener(sceneTestListener);
        heroPlay.enableHeroSheen(true);
        heroPlay.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { onPlayClicked(); }
        });
        LinearLayout.LayoutParams hpLp = new LinearLayout.LayoutParams(dp(236), dp(62));
        bottomRow.addView(heroPlay, hpLp);

        panel.addView(bottomRow, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        return panel;
    }

    private P5Views.SpecBadge addSpecBadge(LinearLayout bar, String key, String val, boolean accent,
                                           final int targetTab, final int targetSubTab) {
        P5Views.SpecBadge b = new P5Views.SpecBadge(this, key, val, accent);
        b.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { selectTab(targetTab, targetSubTab, true); }
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, dp(28));
        lp.leftMargin = dp(6);
        bar.addView(b, lp);
        return b;
    }

    private void addGroupHeader(LinearLayout parent, String label, boolean topGap) {
        P5Views.GroupSubHeaderView gh = new P5Views.GroupSubHeaderView(this, label);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(22));
        lp.topMargin = topGap ? dp(8) : 0;
        lp.bottomMargin = dp(4);
        parent.addView(gh, lp);
    }

    private void addHeaderWithSubTabs(LinearLayout col, final int tab, String title, String[] subLabels) {
        FrameLayout headerRow = new FrameLayout(this);
        headerRow.setClipChildren(false);
        headerRow.setClipToPadding(false);

        P5Views.SectionHeaderView hdr = new P5Views.SectionHeaderView(this, title, "");
        headerRow.addView(hdr, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, dp(44)));

        P5Views.SubTabBar bar = new P5Views.SubTabBar(this, subLabels, 0, new P5Views.SubTabBar.OnSubTabListener() {
            @Override
            public void onPick(int index) {
                selectSubTab(tab, index, true);
            }
        });
        subTabBars[tab] = bar;
        subTabCount[tab] = subLabels.length;
        activeSubTab[tab] = 0;
        FrameLayout.LayoutParams bLp = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT, dp(32), Gravity.END | Gravity.CENTER_VERTICAL);
        bLp.bottomMargin = dp(2);
        headerRow.addView(bar, bLp);

        LinearLayout.LayoutParams hLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(44));
        hLp.bottomMargin = dp(6);
        col.addView(headerRow, hLp);
    }

    private void tagSubTabFrom(LinearLayout list, int startIndex, int subIdx) {
        for (int i = startIndex; i < list.getChildCount(); i++) {
            rowSubTabs.put(list.getChildAt(i), subIdx);
        }
    }

    static void confirmPageReset(android.content.Context context, Runnable reset) {
        P5Views.showMessageDialog(context, Lang.t("Restaurar valores", "Restore defaults"),
                Lang.t("¿Restaurar solo esta página?", "Restore only this page to its defaults?"),
                Lang.t("Restaurar", "Restore"), reset, null, null, Lang.t("Cancelar", "Cancel"));
    }

    private void addPageReset(LinearLayout list, int tab) {
        addActionRow(list, t("Página actual", "Current page"), "",
                t("Restaurar valores", "Restore defaults"), v -> {
                    int sub = activeSubTab[tab];
                    confirmPageReset(this, () -> resetPage(tab, sub));
                }, null, null, false);
    }

    private void resetPage(int tab, int sub) {
        if (tab == TAB_FILES && sub == 1) {
            setWallpaperDim(1);
            setHalftoneMode(P5BackgroundView.HALFTONE_RIBBONS);
            setAnimatedDefaultWallpaper(true);
            setLauncherSfxEnabled(true);
            setLauncherHapticsEnabled(true);
            resetLauncherWallpaper();
            return;
        }
        if (!hasAccess()) { askAccess(); return; }
        for (Option o : options) {
            if (o.tab == tab && Integer.valueOf(sub).equals(rowSubTabs.get(o.rowView))) o.pick = o.defaultPick;
        }
        if (!save(tab == TAB_CONTROLS && sub == 0)) { refresh(); return; }
        if (tab == TAB_CONTROLS && sub == 1) {
            ControllerStyles.resetVisible(this);
            refreshControllers();
        }
        syncOptionViews();
    }

    private View buildSettingsPanel(int tab, String title, String subtitle) {
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);

        String[] subLabels = (tab == TAB_DISPLAY)
                ? new String[] {t("ESCALADO", "SCALING"), t("MEJORA", "ENHANCE"), t("ENCUADRE", "FRAMING")}
                : new String[] {t("MOTOR", "ENGINE"), t("CALIDAD", "QUALITY"), t("REGISTROS", "LOGS")};
        addHeaderWithSubTabs(col, tab, title, subLabels);

        ScrollView scroll = new ScrollView(this);
        scroll.setOverScrollMode(View.OVER_SCROLL_NEVER);
        scroll.setVerticalFadingEdgeEnabled(true);
        scroll.setFadingEdgeLength(dp(14));
        LinearLayout list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL);
        list.setPadding(0, dp(4), 0, dp(16));

        int curSub = 0;
        for (Option o : options) {
            if (o.tab != tab) continue;
            if ("NX_COLOR_PROFILE".equals(o.key)) continue;
            if (tab == TAB_DISPLAY) {
                if ("RESOLUTION".equals(o.key)) curSub = 0;
                else if ("NX_FXAA".equals(o.key)) curSub = 1;
                else if ("NX_ULTRAWIDE".equals(o.key)) curSub = 2;
            } else if (tab == TAB_PERFORMANCE) {
                if ("NX_FPS_CAP".equals(o.key)) curSub = 0;
                else if ("GRAPHICS".equals(o.key)) curSub = 1;
                else if ("NX_SHOW_FPS".equals(o.key)) curSub = 2;
            }
            int before = list.getChildCount();
            addOptionRow(list, o);
            tagSubTabFrom(list, before, curSub);
        }
        addPageReset(list, tab);
        tabLists[tab] = list;
        tabScrolls[tab] = scroll;
        scroll.addView(list);
        col.addView(scroll, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));
        applySubTabVisibility(tab, 0);
        return col;
    }

    private View buildControlsPanel() {
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);

        addHeaderWithSubTabs(col, TAB_CONTROLS, t("CONTROLES", "CONTROLS"),
                new String[] {t("TÁCTIL", "TOUCH"), t("MANDO", "GAMEPAD")});

        ScrollView scroll = new ScrollView(this);
        scroll.setOverScrollMode(View.OVER_SCROLL_NEVER);
        scroll.setVerticalFadingEdgeEnabled(true);
        scroll.setFadingEdgeLength(dp(14));
        LinearLayout list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL);
        list.setPadding(0, dp(4), 0, dp(16));

        int before = list.getChildCount();
        Option touchShow = findOption("NX_TOUCH_SHOW");
        if (touchShow != null) addOptionRow(list, touchShow);
        boolean zhPad = Lang.current().startsWith("zh");
        if (getPackageName().endsWith(".nce")) addActionRow(list, zhPad ? "标准按键测试" : "Test standard controls",
                zhPad ? "仅本次使用默认 Xbox 按键，不覆盖布局" : "Use default Xbox buttons for this session only",
                zhPad ? "启动测试" : "Start test", v -> {
                    if (autoScanRunning) {
                        Toast.makeText(this, zhPad ? "正在检查游戏，请稍后重试" : "Checking game, try again shortly", Toast.LENGTH_SHORT).show();
                        return;
                    }
                    onPlayClicked(0, true);
                }, null, null, false);
        addOptionRow(list, findOption("NX_P5R_PROMPT_STYLE"));
        Option touchStyle = findOption("NX_P5R_PAD_STYLE");
        if (touchStyle != null) addOptionRow(list, touchStyle);
        for (String key : ACTION_OPTIONS) addOptionRow(list, findOption(key));

        // Move Controls Editor right beneath master On-Screen Controls toggle
        addActionRow(list,
                t("Posición de controles táctiles", "On-Screen Controls Layout"),
                t("Arrastra y acomoda los botones directamente en pantalla",
                        "Drag and position virtual buttons directly on screen"),
                t("EDITAR", "EDIT LAYOUT"),
                new View.OnClickListener() {
                    @Override
                    public void onClick(View v) {
                        if (!hasAccess()) { askAccess(); return; }
                        if (!save()) return;
                        startActivity(new Intent(Launcher.this, ControlsEditor.class)
                                .putExtra("camera_mode", config.get("NX_CAMERA_MODE")));
                    }
                }, null, null, true);
        tagSubTabFrom(list, before, 0);

        for (Option o : options) {
            if (o.tab != TAB_CONTROLS || o.key.startsWith("NX_TOUCH_ACTION_") || "NX_TOUCH_SHOW".equals(o.key) || "NX_P5R_PAD_STYLE".equals(o.key)
                    || "NX_P5R_PROMPT_STYLE".equals(o.key)) continue;
            int sub = "NX_GAMEPAD_LAYOUT".equals(o.key) ? 1 : 0;
            int b = list.getChildCount();
            addOptionRow(list, o);
            tagSubTabFrom(list, b, sub);
        }
        controllerRowStart = list.getChildCount();
        tabLists[TAB_CONTROLS] = list;
        tabScrolls[TAB_CONTROLS] = scroll;
        scroll.addView(list);
        col.addView(scroll, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));
        applySubTabVisibility(TAB_CONTROLS, 0);
        return col;
    }

    private void refreshControllers() {
        LinearLayout list = tabLists[TAB_CONTROLS];
        while (list.getChildCount() > controllerRowStart) {
            rowSubTabs.remove(list.getChildAt(controllerRowStart));
            list.removeViewAt(controllerRowStart);
        }
        String title = t("Tipo de mando", "Controller Type");
        List<InputDevice> devices = ControllerStyles.connected(this);
        String[] labels = {t("Automático", "Automatic"), "Switch", "Xbox", "PS4", "PS5", t("Teclado", "Keyboard")};
        if (devices.isEmpty()) {
            int selected = ControllerStyles.preference(this, null) + 1;
            addActionRow(list, title, t("Automático", "Automatic"), labels[selected] + " ▾",
                    v -> P5Views.showPickerDialog(this, title, labels, selected, index -> {
                        ControllerStyles.save(this, null, index - 1);
                        refreshControllers();
                    }), null, null, true);
        }
        for (InputDevice device : devices) {
            int style = ControllerStyles.resolved(this, device);
            int selected = ControllerStyles.preference(this, device) + 1;
            String detail = style == ControllerStyles.AUTO ? t("Sin identificar", "Unrecognized") : labels[style + 1];
            addActionRow(list, title, device.getName() + " · " + detail, labels[selected] + " ▾",
                    v -> P5Views.showPickerDialog(this, device.getName(), labels, selected, index -> {
                        ControllerStyles.save(this, device, index - 1);
                        refreshControllers();
                    }), null, null, true);
        }
        tagSubTabFrom(list, controllerRowStart, 1);
        addPageReset(list, TAB_CONTROLS);
        applySubTabVisibility(TAB_CONTROLS, activeSubTab[TAB_CONTROLS]);
        syncOptionViews();
        refreshControllerFocus(false);
    }

    private View buildFilesPanel() {
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);

        addHeaderWithSubTabs(col, TAB_FILES, t("ARCHIVOS", "FILES"),
                new String[] {t("DATOS", "DATA"), t("APARIENCIA", "APPEARANCE"), t("REGISTROS", "LOGS")});

        ScrollView scroll = new ScrollView(this);
        scroll.setOverScrollMode(View.OVER_SCROLL_NEVER);
        scroll.setVerticalFadingEdgeEnabled(true);
        scroll.setFadingEdgeLength(dp(14));
        LinearLayout list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL);
        list.setPadding(0, dp(4), 0, dp(16));

        int filesDataStart = list.getChildCount();

        gameSub = addActionRow(list,
                t("Archivo del juego (.nsp / .xci)", "Game File (.nsp / .xci)"),
                t("Persona 5 Royal 1.0.0 base", "Persona 5 Royal 1.0.0 base dump"),
                t("ELEGIR", "CHOOSE"),
                new View.OnClickListener() {
                    @Override
                    public void onClick(View v) { pick(PICK_GAME, "*/*", false); }
                }, null, null, false);

        keysSub = addActionRow(list,
                t("Claves (prod.keys)", "Console Keys (prod.keys)"),
                t("Necesarias para leer archivos .nsp / .xci", "Required to decrypt .nsp / .xci files"),
                t("ELEGIR", "CHOOSE"),
                new View.OnClickListener() {
                    @Override
                    public void onClick(View v) { pick(PICK_KEYS, "*/*", true); }
                }, null, null, false);

        addActionRow(list,
                t("Partidas guardadas", "Save Data"),
                t("Importa desde ZIP o carpeta (JKSV / Checkpoint) o exporta a Descargas",
                        "Import ZIP/folder (JKSV / Checkpoint) or export backup to Download"),
                t("IMPORTAR", "IMPORT"),
                new View.OnClickListener() {
                    @Override
                    public void onClick(View v) {
                        if (!hasAccess()) { askAccess(); return; }
                        askImport();
                    }
                },
                t("EXPORTAR", "EXPORT"),
                new View.OnClickListener() {
                    @Override
                    public void onClick(View v) {
                        if (!hasAccess()) { askAccess(); return; }
                        exportSaves();
                    }
                }, false);

        addActionRow(list,
                t("Gestor de mods", "CPK Mod Manager"),
                t("Prioridad y conflictos de PATCH1.CPK", "Manage PATCH1.CPK priority and conflicts"),
                t("GESTIONAR", "MANAGE"),
                v -> {
                    if (!hasAccess()) { askAccess(); return; }
                    new PatchManager(this).open(null);
                }, null, null, false);

        addActionRow(list, SkinManager.title(),
                SkinManager.tr("手柄图案 · 导入 ZIP 或导出制作模板","Botones de mando · ZIP","Gamepad artwork · ZIP and template"),
                t("GESTIONAR", "MANAGE"), v -> new SkinManager(this).open(), null, null, false);

        boolean zhShaders = Lang.current().startsWith("zh");
        addActionRow(list, zhShaders ? "着色器检查" : "Shader check",
                zhShaders ? "排查角色透明、画面停滞或闪屏" : "Check for missing or damaged shader files",
                zhShaders ? "检查" : "Check", v -> checkShaders(), null, null, false);

        driverSub = addActionRow(list,
                t("Driver de GPU personalizado", "Custom GPU Driver"),
                t("Driver del sistema", "System driver"),
                t("IMPORTAR", "IMPORT"),
                new View.OnClickListener() {
                    @Override
                    public void onClick(View v) { pick(PICK_DRIVER, "*/*", false); }
                },
                t("QUITAR", "REMOVE"),
                new View.OnClickListener() {
                    @Override
                    public void onClick(View v) { removeDriver(); }
                }, false);

        tagSubTabFrom(list, filesDataStart, 0);
        int filesAppStart = list.getChildCount();

        wpSub = addActionRow(list,
                t("Fondo del lanzador", "Launcher Wallpaper"),
                t("Fondo por defecto", "Default Wallpaper"),
                t("ELEGIR", "CHOOSE"),
                new View.OnClickListener() {
                    @Override
                    public void onClick(View v) { pick(PICK_WALLPAPER, "image/*", false); }
                },
                t("RESTAURAR", "RESET"),
                new View.OnClickListener() {
                    @Override
                    public void onClick(View v) { resetLauncherWallpaper(); }
                }, false);

        // Default Wallpaper Motion (Static / Animated — greyed out when a custom wallpaper is active)
        P5Views.AngledRowLayout motRow = new P5Views.AngledRowLayout(this);
        LinearLayout motTextCol = new LinearLayout(this);
        motTextCol.setOrientation(LinearLayout.VERTICAL);
        motTextCol.setPadding(dp(4), 0, dp(10), 0);
        TextView motTitle = new TextView(this);
        motTitle.setText(t("Movimiento del fondo", "Default Wallpaper Motion"));
        motTitle.setTypeface(P5Theme.condensedBold());
        motTitle.setTextSize(15.5f);
        motTitle.setTextColor(P5Theme.PAPER_WHITE);
        motTextCol.addView(motTitle);
        TextView motDesc = new TextView(this);
        motDesc.setText(t("Estático ahorra batería; Animado activa cintas y giroscopio",
                "Static freezes the default backdrop; Animated enables ribbons & gyro"));
        motDesc.setTypeface(P5Theme.bodyRegular());
        motDesc.setTextSize(11.5f);
        motDesc.setTextColor(P5Theme.MUTED_TEXT);
        motTextCol.addView(motDesc);
        motRow.addView(motTextCol, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        String[] motLabels = new String[] {
            t("ESTÁTICO", "STATIC"), t("ANIMADO", "ANIMATED")
        };
        wpMotionSeg = new P5Views.SegmentedControl(this, motLabels, animatedDefaultWallpaper() ? 1 : 0, true,
                new P5Views.SegmentedControl.OnPickListener() {
                    @Override
                    public void onPick(int index) { setAnimatedDefaultWallpaper(index == 1); }
                });
        motRow.addView(wpMotionSeg, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(36)));
        wpMotionRow = motRow;
        LinearLayout.LayoutParams motLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        motLp.bottomMargin = dp(6);
        list.addView(motRow, motLp);

        // Default Wallpaper Halftone Style (active when Default Wallpaper is shown)
        P5Views.AngledRowLayout htRow = new P5Views.AngledRowLayout(this);
        LinearLayout htTextCol = new LinearLayout(this);
        htTextCol.setOrientation(LinearLayout.VERTICAL);
        htTextCol.setPadding(dp(4), 0, dp(10), 0);
        TextView htTitle = new TextView(this);
        htTitle.setText(t("Estilo de semitonos", "Halftone Style"));
        htTitle.setTypeface(P5Theme.condensedBold());
        htTitle.setTextSize(15.5f);
        htTitle.setTextColor(P5Theme.PAPER_WHITE);
        htTextCol.addView(htTitle);
        TextView htDesc = new TextView(this);
        htDesc.setText(t("Puntos Ben-Day del fondo por defecto",
                "Ben-Day dot treatment on the Default Wallpaper"));
        htDesc.setTypeface(P5Theme.bodyRegular());
        htDesc.setTextSize(11.5f);
        htDesc.setTextColor(P5Theme.MUTED_TEXT);
        htTextCol.addView(htDesc);
        htRow.addView(htTextCol, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        String[] htLabels = new String[] {
            t("CINTAS", "RIBBONS"), t("ESTRELLA", "STAR HALO"), t("NO", "OFF")
        };
        wpHalftoneSeg = new P5Views.SegmentedControl(this, htLabels, halftoneMode(), false,
                new P5Views.SegmentedControl.OnPickListener() {
                    @Override
                    public void onPick(int index) { setHalftoneMode(index); }
                });
        htRow.addView(wpHalftoneSeg, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(36)));
        wpHalftoneRow = htRow;
        LinearLayout.LayoutParams htLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        htLp.bottomMargin = dp(6);
        list.addView(htRow, htLp);

        // Wallpaper Dim control (active when a custom wallpaper image is applied)
        P5Views.AngledRowLayout dimRow = new P5Views.AngledRowLayout(this);
        LinearLayout dimTextCol = new LinearLayout(this);
        dimTextCol.setOrientation(LinearLayout.VERTICAL);
        dimTextCol.setPadding(dp(4), 0, dp(10), 0);
        TextView dimTitle = new TextView(this);
        dimTitle.setText(t("Oscurecer fondo personalizado", "Wallpaper Dim"));
        dimTitle.setTypeface(P5Theme.condensedBold());
        dimTitle.setTextSize(15.5f);
        dimTitle.setTextColor(P5Theme.PAPER_WHITE);
        dimTextCol.addView(dimTitle);
        TextView dimDesc = new TextView(this);
        dimDesc.setText(t("Ajusta el contraste sobre tu imagen de fondo",
                "Controls overlay darkness over your custom wallpaper"));
        dimDesc.setTypeface(P5Theme.bodyRegular());
        dimDesc.setTextSize(11.5f);
        dimDesc.setTextColor(P5Theme.MUTED_TEXT);
        dimTextCol.addView(dimDesc);
        dimRow.addView(dimTextCol, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        String[] dimLabels = new String[] {
            t("SUAVE", "LIGHT"), t("MEDIO", "MED"), t("OSCURO", "DARK")
        };
        wpDimSeg = new P5Views.SegmentedControl(this, dimLabels, wallpaperDim(), false,
                new P5Views.SegmentedControl.OnPickListener() {
                    @Override
                    public void onPick(int index) { setWallpaperDim(index); }
                });
        dimRow.addView(wpDimSeg, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(36)));
        wpDimRow = dimRow;
        LinearLayout.LayoutParams dimLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        dimLp.bottomMargin = dp(6);
        list.addView(dimRow, dimLp);

        // Launcher UI Sound Effects toggle
        P5Views.AngledRowLayout sfxRow = new P5Views.AngledRowLayout(this);
        LinearLayout sfxTextCol = new LinearLayout(this);
        sfxTextCol.setOrientation(LinearLayout.VERTICAL);
        sfxTextCol.setPadding(dp(4), 0, dp(10), 0);
        TextView sfxTitle = new TextView(this);
        sfxTitle.setText(t("Sonidos del lanzador", "Launcher Sound Effects"));
        sfxTitle.setTypeface(P5Theme.condensedBold());
        sfxTitle.setTextSize(15.5f);
        sfxTitle.setTextColor(P5Theme.PAPER_WHITE);
        sfxTextCol.addView(sfxTitle);
        TextView sfxDesc = new TextView(this);
        sfxDesc.setText(t("Efectos de clic y cambio de pestaña estilo P5",
                "P5-style UI clicks, tab swishes, and launch slash audio"));
        sfxDesc.setTypeface(P5Theme.bodyRegular());
        sfxDesc.setTextSize(11.5f);
        sfxDesc.setTextColor(P5Theme.MUTED_TEXT);
        sfxTextCol.addView(sfxDesc);
        sfxRow.addView(sfxTextCol, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        String[] sfxLabels = new String[] { t("NO", "OFF"), t("SÍ", "ON") };
        sfxSeg = new P5Views.SegmentedControl(this, sfxLabels, launcherSfxEnabled() ? 1 : 0, true,
                new P5Views.SegmentedControl.OnPickListener() {
                    @Override
                    public void onPick(int index) { setLauncherSfxEnabled(index == 1); }
                });
        sfxRow.addView(sfxSeg, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(36)));
        LinearLayout.LayoutParams sfxLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        sfxLp.bottomMargin = dp(6);
        list.addView(sfxRow, sfxLp);

        // Launcher Haptics toggle
        P5Views.AngledRowLayout hapRow = new P5Views.AngledRowLayout(this);
        LinearLayout hapTextCol = new LinearLayout(this);
        hapTextCol.setOrientation(LinearLayout.VERTICAL);
        hapTextCol.setPadding(dp(4), 0, dp(10), 0);
        TextView hapTitle = new TextView(this);
        hapTitle.setText(t("Vibración del lanzador", "Launcher Haptics"));
        hapTitle.setTypeface(P5Theme.condensedBold());
        hapTitle.setTextSize(15.5f);
        hapTitle.setTextColor(P5Theme.PAPER_WHITE);
        hapTextCol.addView(hapTitle);
        TextView hapDesc = new TextView(this);
        hapDesc.setText(t("Respuesta táctil al pulsar pestañas y botones",
                "Tactile vibration feedback on tabs, toggles, and PLAY"));
        hapDesc.setTypeface(P5Theme.bodyRegular());
        hapDesc.setTextSize(11.5f);
        hapDesc.setTextColor(P5Theme.MUTED_TEXT);
        hapTextCol.addView(hapDesc);
        hapRow.addView(hapTextCol, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        String[] hapLabels = new String[] { t("NO", "OFF"), t("SÍ", "ON") };
        hapticsSeg = new P5Views.SegmentedControl(this, hapLabels, launcherHapticsEnabled() ? 1 : 0, true,
                new P5Views.SegmentedControl.OnPickListener() {
                    @Override
                    public void onPick(int index) { setLauncherHapticsEnabled(index == 1); }
                });
        hapRow.addView(hapticsSeg, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(36)));
        LinearLayout.LayoutParams hapLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        hapLp.bottomMargin = dp(6);
        list.addView(hapRow, hapLp);

        addActionRow(list,
                t("Acceso directo con icono propio", "Custom Home Shortcut Icon"),
                t("Crea un acceso directo en tu pantalla de inicio con tu imagen",
                        "Pins a home screen shortcut using your own picture"),
                t("ELEGIR", "CHOOSE"),
                new View.OnClickListener() {
                    @Override
                    public void onClick(View v) { pick(PICK_ICON, "image/*", false); }
                }, null, null, false);

        addPageReset(list, TAB_FILES);
        tagSubTabFrom(list, filesAppStart, 1);
        int filesLogsStart = list.getChildCount();

        Option dbgLogOpt = findOption("NX_ENABLE_LOG");
        if (dbgLogOpt != null) addOptionRow(list, dbgLogOpt);

        boolean zhReport = Lang.current().startsWith("zh");
        addActionRow(list, zhReport ? "匿名崩溃报告" : "Anonymous crash report",
                zhReport ? "预览后自愿分享，不包含完整日志，不自动上传。" : "Review before sharing. No raw logs or auto-upload.",
                zhReport ? "预览" : "PREVIEW", v -> LocalDiagnostics.preview(this), null, null, true);

        addActionRow(list,
                t("Registros de depuración", "Debug Logs"),
                t("Exporta equipo, ajustes, cierres, nx.log y logcat a Download/p5r-log.txt",
                        "Exports device info, settings, crash log, nx.log & logcat to Download/p5r-log.txt"),
                t("EXPORTAR", "EXPORT LOGS"),
                new View.OnClickListener() {
                    @Override
                    public void onClick(View v) { exportLogs(); }
                }, null, null, true);

        addPageReset(list, TAB_FILES);
        tagSubTabFrom(list, filesLogsStart, 2);
        tabLists[TAB_FILES] = list;
        tabScrolls[TAB_FILES] = scroll;
        scroll.addView(list);
        col.addView(scroll, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));
        applySubTabVisibility(TAB_FILES, 0);
        return col;
    }

    private View buildCreditsPanel() {
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.addView(new P5Views.SectionHeaderView(this, t("CRÉDITOS", "CREDITS"), ""),
                new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(44)));

        ScrollView scroll = new ScrollView(this);
        scroll.setOverScrollMode(View.OVER_SCROLL_NEVER);
        LinearLayout list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL);
        list.setPadding(0, dp(4), 0, dp(16));

        addActionRow(list,
                t("Proyecto original", "Original project"),
                t("Todos los créditos del port original pertenecen a Brandon04Gonzalez.",
                        "All credit for the original port belongs to Brandon04Gonzalez."),
                t("VER GITHUB", "OPEN GITHUB"),
                new View.OnClickListener() {
                    @Override public void onClick(View v) { openCreditLink("https://github.com/Brandon04Gonzalez/p5r-android"); }
                }, null, null, false);
        addActionRow(list,
                t("Fork de Chakeyy", "Chakeyy's fork"),
                t("Launcher rework usado como base de esta versión.",
                        "Launcher rework used as the base for this version."),
                t("VER GITHUB", "OPEN GITHUB"),
                new View.OnClickListener() {
                    @Override public void onClick(View v) { openCreditLink("https://github.com/Chakeyy/p5r-android"); }
                }, null, null, false);
        addActionRow(list,
                t("P5RP · synndras", "P5RP · synndras"),
                t("Cambios de calidad de vida para uso personal.",
                        "Personal quality-of-life changes."),
                t("VER GITHUB", "OPEN GITHUB"),
                new View.OnClickListener() {
                    @Override public void onClick(View v) { openCreditLink("https://github.com/synndras"); }
                }, null, null, false);

        addActionRow(list, "P5R Android · qwqqvq123456",
                t("Interfaz en chino simplificado y vibración táctil.", "Simplified Chinese interface and touch feedback."),
                t("VER GITHUB", "OPEN GITHUB"),
                v -> openCreditLink("https://github.com/qwqqvq123456/P5R-Android-Plus"), null, null, false);
        addActionRow(list, "P5R Shift · liulianpi716-ui",
                t("Mantenimiento de esta versión.", "Maintainer of this edition."),
                t("MI GITHUB", "MY GITHUB"),
                v -> openCreditLink("https://github.com/liulianpi716-ui"), null, null, true);

        tabLists[TAB_CREDITS] = list;
        tabScrolls[TAB_CREDITS] = scroll;
        scroll.addView(list);
        col.addView(scroll, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));
        return col;
    }

    private void openCreditLink(String url) {
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
        } catch (Exception e) {
            Toast.makeText(this, t("No se pudo abrir el enlace", "Could not open link"), Toast.LENGTH_SHORT).show();
        }
    }

    private void addOptionRow(LinearLayout parent, final Option o) {
        P5Views.AngledRowLayout row = new P5Views.AngledRowLayout(this);
        o.rowView = row;

        LinearLayout textCol = new LinearLayout(this);
        textCol.setOrientation(LinearLayout.VERTICAL);
        textCol.setPadding(dp(4), 0, dp(10), 0);

        TextView title = new TextView(this);
        title.setText(t(o.es, o.en));
        title.setTypeface(P5Theme.condensedBold());
        title.setTextSize(15.5f);
        title.setTextColor(P5Theme.PAPER_WHITE);
        textCol.addView(title);

        TextView desc = new TextView(this);
        desc.setText(t(o.descEs, o.descEn));
        desc.setTypeface(P5Theme.bodyRegular());
        desc.setTextSize(11.5f);
        desc.setTextColor(P5Theme.MUTED_TEXT);
        textCol.addView(desc);

        row.addView(textCol, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));

        if (o.modal) {
            final P5Views.SlashButton btn = new P5Views.SlashButton(this, label(o) + " ▾", false, 38);
            btn.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    if ("NX_P5R_PAD_STYLE".equals(o.key)) {
                        showDeckPicker(o);
                        return;
                    }
                    P5Views.showPickerDialog(Launcher.this, t(o.es, o.en), labelsOf(o), o.pick,
                            new P5Views.OnModalPick() {
                                @Override
                                public void onPick(int index) {
                                    o.pick = index;
                                    save();
                                    syncOptionViews();
                                }
                            });
                }
            });
            btn.preserveCase = "NX_P5R_PAD_STYLE".equals(o.key) || "NX_P5R_PROMPT_STYLE".equals(o.key);
            o.modalBtn = btn;
            row.addView(btn, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(38)));
        } else {
            boolean isOffOn = (o.labelsEn.length == 2 && "OFF".equals(o.labelsEn[0]));
            P5Views.SegmentedControl seg = new P5Views.SegmentedControl(this, labelsOf(o), o.pick, isOffOn,
                    new P5Views.SegmentedControl.OnPickListener() {
                        @Override
                        public void onPick(int index) {
                            o.pick = index;
                            if (!save()) { refresh(); return; }
                            syncOptionViews();
                        }
                    });
            if ("NX_TOUCH_HIDE".equals(o.key) || "NX_TOUCH_SHOW".equals(o.key))
                seg.flipOnReselect = false;
            o.segView = seg;
            row.addView(seg, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(36)));
        }

        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(6);
        parent.addView(row, lp);
    }

    private TextView addActionRow(LinearLayout parent, String titleText, String subText,
                                  String btn1Label, View.OnClickListener click1,
                                  String btn2Label, View.OnClickListener click2, boolean highlight) {
        P5Views.AngledRowLayout row = new P5Views.AngledRowLayout(this);
        row.setHighlight(highlight);

        LinearLayout textCol = new LinearLayout(this);
        textCol.setOrientation(LinearLayout.VERTICAL);
        textCol.setPadding(dp(4), 0, dp(10), 0);

        TextView title = new TextView(this);
        title.setText(titleText);
        title.setTypeface(P5Theme.condensedBold());
        title.setTextSize(15.5f);
        title.setTextColor(P5Theme.PAPER_WHITE);
        textCol.addView(title);

        TextView sub = new TextView(this);
        sub.setText(subText);
        sub.setTypeface(P5Theme.bodyRegular());
        sub.setTextSize(11.5f);
        sub.setTextColor(P5Theme.MUTED_TEXT);
        textCol.addView(sub);

        row.addView(textCol, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));

        P5Views.SlashButton b1 = new P5Views.SlashButton(this, btn1Label, highlight, 38);
        b1.setOnClickListener(click1);
        b1.setEnabled(click1 != null);
        LinearLayout.LayoutParams lp1 = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, dp(38));
        row.addView(b1, lp1);

        if (btn2Label != null && click2 != null) {
            P5Views.SlashButton b2 = new P5Views.SlashButton(this, btn2Label, false, 38);
            b2.setOnClickListener(click2);
            LinearLayout.LayoutParams lp2 = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT, dp(38));
            lp2.leftMargin = dp(6);
            row.addView(b2, lp2);
        }

        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(6);
        parent.addView(row, lp);
        return sub;
    }

    // ---- Tab switching & Hybrid Pinned Play logic ----

    private void applySubTabVisibility(int tab, int subIdx) {
        LinearLayout list = (tab >= 0 && tab < TAB_COUNT) ? tabLists[tab] : null;
        if (list == null) return;
        for (int i = 0; i < list.getChildCount(); i++) {
            View child = list.getChildAt(i);
            Integer s = rowSubTabs.get(child);
            if (s != null) {
                child.setVisibility(s == subIdx ? View.VISIBLE : View.GONE);
            }
        }
        if (tab == TAB_CONTROLS && !TouchDeck.TOUCH.equals(TouchDeck.active(config))) {
            for (String key : ACTION_OPTIONS) {
                Option option = findOption(key);
                if (option.rowView != null) option.rowView.setVisibility(View.GONE);
            }
        }
    }

    private void animateVisibleRows(int tab) {
        LinearLayout list = (tab >= 0 && tab < TAB_COUNT) ? tabLists[tab] : null;
        if (list == null) return;
        int vis = 0;
        for (int r = 0; r < list.getChildCount(); r++) {
            View row = list.getChildAt(r);
            if (row.getVisibility() != View.VISIBLE) continue;
            row.animate().cancel();
            Object tag = row.getTag();
            float targetAlpha = (tag instanceof Float) ? (Float) tag : 1.0f;
            if (vis < 8) {
                row.setAlpha(0f);
                row.setTranslationX(dp(20));
                row.animate().alpha(targetAlpha).translationX(0f)
                        .setStartDelay(vis * 22L)
                        .setDuration(145)
                        .setInterpolator(new DecelerateInterpolator())
                        .start();
            } else {
                row.setAlpha(targetAlpha);
                row.setTranslationX(0f);
            }
            vis++;
        }
    }

    private void selectSubTab(int tab, int subIdx, boolean animate) {
        if (tab < 0 || tab >= TAB_COUNT || subTabCount[tab] <= 0) return;
        int clamped = Math.max(0, Math.min(subTabCount[tab] - 1, subIdx));
        if (animate && clamped == activeSubTab[tab]) return;
        activeSubTab[tab] = clamped;
        if (subTabBars[tab] != null) subTabBars[tab].setSelected(clamped);
        applySubTabVisibility(tab, clamped);
        if (tabScrolls[tab] != null) tabScrolls[tab].scrollTo(0, 0);
        if (animate) animateVisibleRows(tab);
        focusedRowIdx = 0;
        focusedBtnIdx = 0;
        if (controllerMode && tab == activeTab) {
            refreshControllerFocus(false);
            updateControllerHints();
        }
    }

    private void selectTab(int idx, boolean animate) {
        selectTab(idx, 0, animate);
    }

    private void selectTab(int idx, int subIdx, boolean animate) {
        if (animate && idx == activeTab && (subTabCount[idx] == 0 || subIdx == activeSubTab[idx])) return;
        boolean sameTab = (idx == activeTab);
        activeTab = idx;
        if (subTabCount[idx] > 0) {
            int clamped = Math.max(0, Math.min(subTabCount[idx] - 1, subIdx));
            activeSubTab[idx] = clamped;
            if (subTabBars[idx] != null) subTabBars[idx].setSelected(clamped);
            applySubTabVisibility(idx, clamped);
        }
        if (sameTab && animate) {
            if (tabScrolls[idx] != null) tabScrolls[idx].scrollTo(0, 0);
            animateVisibleRows(idx);
            focusedRowIdx = 0;
            focusedBtnIdx = 0;
            if (controllerMode) {
                refreshControllerFocus(false);
                updateControllerHints();
            }
            return;
        }
        if (animate) {
            P5Feedback.tab(this);
        }
        for (int i = 0; i < TAB_COUNT; i++) {
            navTabs[i].setActive(i == idx, animate);
            boolean show = (i == idx);
            View panel = tabPanels[i];
            if (show) {
                panel.setVisibility(View.VISIBLE);
                if (tabScrolls[i] != null) tabScrolls[i].scrollTo(0, 0);
                LinearLayout list = tabLists[i];
                if (animate && list != null) {
                    panel.animate().cancel();
                    panel.setAlpha(1f);
                    panel.setTranslationX(0f);
                    // Crisp slide-in on the section header
                    if (panel instanceof ViewGroup && ((ViewGroup) panel).getChildCount() > 0) {
                        View hdr = ((ViewGroup) panel).getChildAt(0);
                        hdr.animate().cancel();
                        hdr.setAlpha(0f);
                        hdr.setTranslationX(dp(14));
                        hdr.animate().alpha(1f).translationX(0f)
                                .setDuration(140).setInterpolator(new DecelerateInterpolator()).start();
                    }
                    // Staggered kinetic entrance for visible settings rows in active sub-tab
                    animateVisibleRows(i);
                } else if (animate) {
                    panel.animate().cancel();
                    panel.setAlpha(0f);
                    panel.setTranslationX(dp(18));
                    panel.animate().alpha(1f).translationX(0f)
                            .setDuration(170).setInterpolator(new DecelerateInterpolator()).start();
                } else {
                    panel.setAlpha(1f);
                    panel.setTranslationX(0f);
                }
            } else {
                panel.setVisibility(View.GONE);
            }
        }

        // Hybrid Play button: hidden on TAB_PLAY (Hero Play is on stage), pinned on Settings tabs
        boolean showPinned = (idx != TAB_PLAY);
        if (showPinned) {
            boolean wasHidden = pinnedPlay.getVisibility() != View.VISIBLE;
            pinnedPlay.setVisibility(View.VISIBLE);
            if (animate && wasHidden) {
                pinnedPlay.setAlpha(0f);
                pinnedPlay.setTranslationY(dp(14));
                pinnedPlay.animate().alpha(1f).translationY(0f)
                        .setDuration(160).setInterpolator(new DecelerateInterpolator()).start();
            } else {
                pinnedPlay.setAlpha(1f);
                pinnedPlay.setTranslationY(0f);
            }
        } else {
            pinnedPlay.setVisibility(View.GONE);
        }

        if (updateNotice != null)
            updateNotice.setVisibility(idx == TAB_PLAY && updateApkUrl != null ? View.VISIBLE : View.GONE);

        bgView.setSettingsMode(idx != TAB_PLAY, animate);

        focusedRowIdx = 0;
        focusedBtnIdx = 0;
        if (controllerMode) {
            refreshControllerFocus(false);
            updateControllerHints();
        }
    }

    // ---- Physical Controller Navigation Engine ----

    private void setControllerMode(boolean active) {
        if (controllerMode == active) return;
        controllerMode = active;
        P5Views.setControllerModeActive(active);
        for (int t = 0; t < TAB_COUNT; t++) {
            if (subTabBars[t] != null) subTabBars[t].setShowTriggers(active);
        }
        if (controllerHintBar != null) {
            controllerHintBar.setVisibility(active ? View.VISIBLE : View.GONE);
        }
        if (active) {
            refreshControllerFocus(true);
            updateControllerHints();
        } else {
            clearControllerFocusVisuals();
        }
    }

    private void clearControllerFocusVisuals() {
        if (heroPlay != null) heroPlay.setControllerFocused(false);
        for (int t = 0; t < TAB_COUNT; t++) {
            LinearLayout list = tabLists[t];
            if (list == null) continue;
            for (int i = 0; i < list.getChildCount(); i++) {
                View child = list.getChildAt(i);
                if (child instanceof P5Views.AngledRowLayout) {
                    P5Views.AngledRowLayout row = (P5Views.AngledRowLayout) child;
                    row.setControllerFocused(false);
                    setRowChildFocusVisuals(row, false, -1);
                }
            }
        }
    }

    private boolean isRowInteractive(P5Views.AngledRowLayout row) {
        if (row.getVisibility() != View.VISIBLE) return false;
        Object tag = row.getTag();
        if (tag instanceof Float && ((Float) tag) < 0.7f) return false;
        if (row.getAlpha() < 0.7f && tag == null) return false;
        for (int i = 0; i < row.getChildCount(); i++) {
            View c = row.getChildAt(i);
            if ((c instanceof P5Views.SegmentedControl || c instanceof P5Views.SlashButton) && c.isEnabled()) {
                return true;
            }
        }
        return false;
    }

    private List<P5Views.AngledRowLayout> getInteractiveRows(int tab) {
        List<P5Views.AngledRowLayout> out = new ArrayList<>();
        LinearLayout list = (tab >= 0 && tab < TAB_COUNT) ? tabLists[tab] : null;
        if (list == null) return out;
        for (int i = 0; i < list.getChildCount(); i++) {
            View child = list.getChildAt(i);
            if (child instanceof P5Views.AngledRowLayout && isRowInteractive((P5Views.AngledRowLayout) child)) {
                out.add((P5Views.AngledRowLayout) child);
            }
        }
        return out;
    }

    private P5Views.SegmentedControl findSegmentedInRow(P5Views.AngledRowLayout row) {
        for (int i = 0; i < row.getChildCount(); i++) {
            View c = row.getChildAt(i);
            if (c instanceof P5Views.SegmentedControl && c.isEnabled()) return (P5Views.SegmentedControl) c;
        }
        return null;
    }

    private List<P5Views.SlashButton> findButtonsInRow(P5Views.AngledRowLayout row) {
        List<P5Views.SlashButton> out = new ArrayList<>();
        for (int i = 0; i < row.getChildCount(); i++) {
            View c = row.getChildAt(i);
            if (c instanceof P5Views.SlashButton && c.isEnabled()) out.add((P5Views.SlashButton) c);
        }
        return out;
    }

    private void setRowChildFocusVisuals(P5Views.AngledRowLayout row, boolean rowFocused, int btnIdx) {
        int seenBtn = 0;
        for (int i = 0; i < row.getChildCount(); i++) {
            View c = row.getChildAt(i);
            if (c instanceof P5Views.SegmentedControl) {
                ((P5Views.SegmentedControl) c).setControllerFocused(rowFocused);
            } else if (c instanceof P5Views.SlashButton) {
                boolean bf = rowFocused && (seenBtn == btnIdx);
                ((P5Views.SlashButton) c).setControllerFocused(bf);
                seenBtn++;
            }
        }
    }

    private void refreshControllerFocus(boolean scrollIntoView) {
        clearControllerFocusVisuals();
        if (!controllerMode) return;
        if (activeTab == TAB_PLAY) {
            if (heroPlay != null) heroPlay.setControllerFocused(true);
            return;
        }
        List<P5Views.AngledRowLayout> rows = getInteractiveRows(activeTab);
        if (rows.isEmpty()) return;
        if (focusedRowIdx < 0) focusedRowIdx = 0;
        if (focusedRowIdx >= rows.size()) focusedRowIdx = rows.size() - 1;
        final P5Views.AngledRowLayout row = rows.get(focusedRowIdx);
        List<P5Views.SlashButton> btns = findButtonsInRow(row);
        if (focusedBtnIdx < 0 || focusedBtnIdx >= btns.size()) focusedBtnIdx = 0;
        row.setControllerFocused(true);
        setRowChildFocusVisuals(row, true, focusedBtnIdx);

        if (scrollIntoView && tabScrolls[activeTab] != null) {
            final ScrollView sc = tabScrolls[activeTab];
            sc.post(new Runnable() {
                @Override
                public void run() {
                    int targetY = Math.max(0, row.getTop() - sc.getHeight() / 2 + row.getHeight() / 2);
                    sc.smoothScrollTo(0, targetY);
                }
            });
        }
    }

    private void updateControllerHints() {
        if (controllerHintBar == null) return;
        String okLbl = "A";
        String backLbl = "B";
        if (activeTab == TAB_PLAY) {
            controllerHintBar.setSplitHints(
                    new String[] {okLbl + " / START"},
                    new String[] {t("JUGAR", "PLAY")},
                    new String[] {"LB / RB", "▲▼"},
                    new String[] {t("PESTAÑAS", "TABS"), t("MENÚ", "MENU")});
            return;
        }
        List<P5Views.AngledRowLayout> rows = getInteractiveRows(activeTab);
        P5Views.AngledRowLayout row = (!rows.isEmpty() && focusedRowIdx >= 0 && focusedRowIdx < rows.size())
                ? rows.get(focusedRowIdx) : null;
        boolean hasSeg = row != null && findSegmentedInRow(row) != null;
        List<P5Views.SlashButton> btns = row != null ? findButtonsInRow(row) : java.util.Collections.<P5Views.SlashButton>emptyList();

        // Fixed right-aligned global controls (never shift horizontally when moving Up/Down)
        String[] rk = new String[] {"LB / RB", backLbl, "START"};
        String[] rl = new String[] {t("PESTAÑAS", "TABS"), t("INICIO", "HOME"), t("JUGAR", "PLAY")};

        // Contextual left-aligned row action only
        if (hasSeg) {
            controllerHintBar.setSplitHints(
                    new String[] {"◀▶"},
                    new String[] {t("AJUSTAR", "ADJUST")},
                    rk, rl);
        } else if (btns.size() > 1) {
            controllerHintBar.setSplitHints(
                    new String[] {"◀▶", okLbl},
                    new String[] {t("BOTÓN", "BTN"), t("OK", "SELECT")},
                    rk, rl);
        } else {
            controllerHintBar.setSplitHints(
                    new String[] {okLbl},
                    new String[] {t("ABRIR", "OPEN")},
                    rk, rl);
        }
    }

    private void onControllerVertical(int dir) {
        setControllerMode(true);
        if (activeTab == TAB_PLAY) {
            int nextTab = (activeTab + dir + TAB_COUNT) % TAB_COUNT;
            selectTab(nextTab, true);
            return;
        }
        List<P5Views.AngledRowLayout> rows = getInteractiveRows(activeTab);
        if (rows.isEmpty()) return;
        focusedRowIdx = (focusedRowIdx + dir + rows.size()) % rows.size();
        focusedBtnIdx = 0;
        P5Feedback.tick(this);
        refreshControllerFocus(true);
        updateControllerHints();
    }

    private void onControllerHorizontal(int dir) {
        setControllerMode(true);
        if (activeTab == TAB_PLAY) return;
        List<P5Views.AngledRowLayout> rows = getInteractiveRows(activeTab);
        if (rows.isEmpty() || focusedRowIdx >= rows.size()) return;
        P5Views.AngledRowLayout row = rows.get(focusedRowIdx);
        P5Views.SegmentedControl seg = findSegmentedInRow(row);
        if (seg != null) {
            seg.step(dir);
            return;
        }
        List<P5Views.SlashButton> btns = findButtonsInRow(row);
        if (btns.size() > 1) {
            int next = (focusedBtnIdx + dir + btns.size()) % btns.size();
            if (next != focusedBtnIdx) {
                focusedBtnIdx = next;
                P5Feedback.tick(this);
                refreshControllerFocus(false);
            }
        }
    }

    private void fireTriggerOnce(int dir) {
        long now = android.os.SystemClock.uptimeMillis();
        if (now - lastTriggerMs < 180L) return;
        lastTriggerMs = now;
        onControllerSectionJump(dir);
    }

    private void onControllerSectionJump(int dir) {
        setControllerMode(true);
        if (activeTab == TAB_PLAY || subTabCount[activeTab] <= 1) return;
        int cur = activeSubTab[activeTab];
        int next = Math.max(0, Math.min(subTabCount[activeTab] - 1, cur + dir));
        if (next == cur) return;
        P5Feedback.tab(this);
        selectSubTab(activeTab, next, true);
    }

    private void onControllerConfirm() {
        setControllerMode(true);
        if (activeTab == TAB_PLAY) {
            onPlayClicked();
            return;
        }
        List<P5Views.AngledRowLayout> rows = getInteractiveRows(activeTab);
        if (rows.isEmpty() || focusedRowIdx >= rows.size()) return;
        P5Views.AngledRowLayout row = rows.get(focusedRowIdx);
        P5Views.SegmentedControl seg = findSegmentedInRow(row);
        if (seg != null) {
            seg.cycle();
            return;
        }
        List<P5Views.SlashButton> btns = findButtonsInRow(row);
        if (!btns.isEmpty()) {
            int bi = Math.max(0, Math.min(btns.size() - 1, focusedBtnIdx));
            btns.get(bi).performClick();
        }
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent ev) {
        if (ev.getAction() == MotionEvent.ACTION_DOWN && controllerMode) {
            setControllerMode(false);
        }
        return super.dispatchTouchEvent(ev);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        int keyCode = event.getKeyCode();
        int action = event.getAction();
        boolean handledKey =
                keyCode == KeyEvent.KEYCODE_BUTTON_L1 || keyCode == KeyEvent.KEYCODE_BUTTON_R1
                || keyCode == KeyEvent.KEYCODE_BUTTON_L2 || keyCode == KeyEvent.KEYCODE_BUTTON_R2
                || keyCode == KeyEvent.KEYCODE_BUTTON_START
                || keyCode == KeyEvent.KEYCODE_DPAD_UP || keyCode == KeyEvent.KEYCODE_DPAD_DOWN
                || keyCode == KeyEvent.KEYCODE_DPAD_LEFT || keyCode == KeyEvent.KEYCODE_DPAD_RIGHT
                || keyCode == KeyEvent.KEYCODE_DPAD_CENTER || keyCode == KeyEvent.KEYCODE_ENTER
                || keyCode == KeyEvent.KEYCODE_BUTTON_A || keyCode == KeyEvent.KEYCODE_BUTTON_B
                || keyCode == KeyEvent.KEYCODE_BUTTON_X || keyCode == KeyEvent.KEYCODE_BUTTON_Y;

        if (!handledKey) return super.dispatchKeyEvent(event);
        if (action == KeyEvent.ACTION_UP) {
            if (keyCode == KeyEvent.KEYCODE_BUTTON_L2) ltDown = false;
            if (keyCode == KeyEvent.KEYCODE_BUTTON_R2) rtDown = false;
            return true;
        }
        if (action != KeyEvent.ACTION_DOWN) return super.dispatchKeyEvent(event);

        // Never repeat bumpers, triggers, Start, Confirm, or Back on hold
        boolean allowRepeat = (keyCode == KeyEvent.KEYCODE_DPAD_UP || keyCode == KeyEvent.KEYCODE_DPAD_DOWN
                || keyCode == KeyEvent.KEYCODE_DPAD_LEFT || keyCode == KeyEvent.KEYCODE_DPAD_RIGHT);
        if (!allowRepeat && event.getRepeatCount() > 0) return true;

        if (keyCode == KeyEvent.KEYCODE_BUTTON_L1) {
            setControllerMode(true);
            selectTab((activeTab + TAB_COUNT - 1) % TAB_COUNT, true);
            return true;
        }
        if (keyCode == KeyEvent.KEYCODE_BUTTON_R1) {
            setControllerMode(true);
            selectTab((activeTab + 1) % TAB_COUNT, true);
            return true;
        }
        if (keyCode == KeyEvent.KEYCODE_BUTTON_L2) {
            if (!ltDown) {
                ltDown = true;
                fireTriggerOnce(-1);
            }
            return true;
        }
        if (keyCode == KeyEvent.KEYCODE_BUTTON_R2) {
            if (!rtDown) {
                rtDown = true;
                fireTriggerOnce(1);
            }
            return true;
        }
        if (keyCode == KeyEvent.KEYCODE_BUTTON_START) {
            setControllerMode(true);
            onPlayClicked();
            return true;
        }
        if (keyCode == KeyEvent.KEYCODE_DPAD_UP) {
            onControllerVertical(-1);
            return true;
        }
        if (keyCode == KeyEvent.KEYCODE_DPAD_DOWN) {
            onControllerVertical(1);
            return true;
        }
        if (keyCode == KeyEvent.KEYCODE_DPAD_LEFT) {
            onControllerHorizontal(-1);
            return true;
        }
        if (keyCode == KeyEvent.KEYCODE_DPAD_RIGHT) {
            onControllerHorizontal(1);
            return true;
        }
        if (P5Views.isConfirmKey(this, event)) {
            onControllerConfirm();
            return true;
        }
        if (P5Views.isBackKey(this, event)) {
            setControllerMode(true);
            if (activeTab != TAB_PLAY) {
                P5Feedback.cancel(this);
                selectTab(TAB_PLAY, true);
            }
            return true;
        }
        return true;
    }

    @Override
    public boolean onGenericMotionEvent(MotionEvent event) {
        if ((event.getSource() & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                || (event.getSource() & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD) {
            float hatX = event.getAxisValue(MotionEvent.AXIS_HAT_X);
            float hatY = event.getAxisValue(MotionEvent.AXIS_HAT_Y);
            float lx = event.getAxisValue(MotionEvent.AXIS_X);
            float ly = event.getAxisValue(MotionEvent.AXIS_Y);
            float x = Math.abs(hatX) > 0.3f ? hatX : lx;
            float y = Math.abs(hatY) > 0.3f ? hatY : ly;

            int newY = (y > 0.55f) ? 1 : (y < -0.55f) ? -1 : (Math.abs(y) < 0.30f ? 0 : stickDirY);
            int newX = (x > 0.55f) ? 1 : (x < -0.55f) ? -1 : (Math.abs(x) < 0.30f ? 0 : stickDirX);

            if (newY != stickDirY) {
                stickDirY = newY;
                stickRepeatHandler.removeCallbacks(stickRepeatTask);
                if (stickDirY != 0) {
                    onControllerVertical(stickDirY);
                    stickRepeatHandler.postDelayed(stickRepeatTask, 320L);
                }
            }
            if (newX != stickDirX) {
                stickDirX = newX;
                if (stickDirY == 0) {
                    stickRepeatHandler.removeCallbacks(stickRepeatTask);
                    if (stickDirX != 0) {
                        onControllerHorizontal(stickDirX);
                        stickRepeatHandler.postDelayed(stickRepeatTask, 320L);
                    }
                }
            }

            // Analog triggers L2 / R2 for sub-tab switching (strictly 1 step per pull, shared latch with digital L2/R2)
            float lt = Math.max(event.getAxisValue(MotionEvent.AXIS_LTRIGGER), event.getAxisValue(MotionEvent.AXIS_BRAKE));
            float rt = Math.max(event.getAxisValue(MotionEvent.AXIS_RTRIGGER), event.getAxisValue(MotionEvent.AXIS_GAS));
            if (lt > 0.55f && !ltDown) {
                ltDown = true;
                fireTriggerOnce(-1);
            } else if (lt < 0.20f) {
                ltDown = false;
            }
            if (rt > 0.55f && !rtDown) {
                rtDown = true;
                fireTriggerOnce(1);
            } else if (rt < 0.20f) {
                rtDown = false;
            }

            // Right stick vertical smooth scroll on active settings tab
            float rz = event.getAxisValue(MotionEvent.AXIS_RZ);
            if (Math.abs(rz) > 0.22f && activeTab != TAB_PLAY && tabScrolls[activeTab] != null) {
                tabScrolls[activeTab].scrollBy(0, Math.round(rz * dp(18)));
            }
            return true;
        }
        return super.onGenericMotionEvent(event);
    }

    // ---- Launch action ----

    private final View.OnLongClickListener sceneTestListener = new View.OnLongClickListener() {
        @Override public boolean onLongClick(View button) { return showSceneTests(); }
    };

    private boolean showSceneTests() {
        File folder = new File(dataDir(), "mods/_P5RSceneBench");
        if (launchingGame) return false;
        java.util.ArrayList<String> labels = new java.util.ArrayList<>();
        java.util.ArrayList<Integer> modes = new java.util.ArrayList<>();
        if (new File(getFilesDir(), "p5r-bookmark.bin").isFile()) {
            labels.add(t("Reproducir marcador", "Replay bookmark"));
            modes.add(13);
        }
        labels.add(t("Grabar desde el título", "Record from title · fast"));
        modes.add(12);
        if (new File(folder, "150.CPK").isFile()) {
            labels.add(t("Casino · Transformación del hombre de negro", "Casino tutorial · Black suit transformation"));
            modes.add(150);
        }
        if (new File(folder, "101.CPK").isFile() && new File(folder, "104.CPK").isFile()) {
            labels.add(t("Interrogatorio · Inicio", "Interrogation · Opening"));
            modes.add(101);
            labels.add(t("Interrogatorio · Mesa", "Interrogation · At the table"));
            modes.add(104);
        }
        labels.add(t("Grabar desde el inicio normal", "Record from normal start"));
        modes.add(11);
        P5Views.showPickerDialog(this, t("Escenas y marcadores de depuración", "Scene tests and debug bookmarks"), labels.toArray(new String[0]), 0,
                new P5Views.OnModalPick() {
                    @Override public void onPick(int index) {
                        onPlayClicked(modes.get(index));
                    }
                });
        return true;
    }

    private void launchGameWithSlash(int scene, boolean testPad) {
        if (launchingGame) return;
        launchingGame = true;
        P5Feedback.confirm(this);
        if (!testPad && !save()) { launchingGame = false; return; }
        Intent game = new Intent(Launcher.this, GameActivity.class).putExtra("p5r_scene_test", scene)
                .putExtra("p5r_test_pad", testPad);
        if (rootFrame == null) {
            startActivity(game);
            return;
        }
        if (launchOverlay != null) rootFrame.removeView(launchOverlay);
        launchOverlay = new P5Views.LaunchSlashOverlayView(this);
        rootFrame.addView(launchOverlay, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        launchOverlay.play(new Runnable() {
            @Override
            public void run() {
                startActivity(game);
                overridePendingTransition(0, 0);
            }
        });
    }

    private void onPlayClicked() {
        onPlayClicked(0);
    }

    private void onPlayClicked(int scene) {
        onPlayClicked(scene, false);
    }

    private void onPlayClicked(int scene, boolean testPad) {
        if (launchingGame) return;
        if (!hasAccess()) {
            askAccess();
            return;
        }
        if (autoScanRunning) { pendingPlay = scene; return; }
        if (gameUri() != null) {
            if (!gameReadable()) pick(PICK_GAME, "*/*", false);
            else if (!hasKeys()) pick(PICK_KEYS, "*/*", true);
            else if (!prepared()) prepare();
            else if (openGameForRuntime()) {
                launchGameWithSlash(scene, testPad);
            } else {
                tell(t("No se pudo abrir el juego", "The game could not be opened"), gameName());
            }
            return;
        }
        if (!hasData()) {
            pick(PICK_GAME, "*/*", false);
            return;
        }
        if (wrongBuild() != null) {
            refresh();
            return;
        }
        launchGameWithSlash(scene, testPad);
    }

    // ---- State sync ----

    void refresh() {
        load();
        for (Option o : options) {
            String v = config.get(o.key);
            if ("RESOLUTION".equals(o.key) && v == null) {
                String hh = config.get("NX_HANDHELD");
                if ("0".equals(hh)) v = "1080p";
                else {
                    String r = config.get("resolution");
                    if (r != null && r.contains("360")) v = "360p";
                    else if (r != null && r.contains("480")) v = "480p";
                    else if (r != null && r.contains("540")) v = "540p";
                    else v = "720p";
                }
            }
            if ("SHARPEN_MODE".equals(o.key) && v == null) {
                if ("1".equals(config.get("NX_FSR"))) v = "fsr";
                else if ("1".equals(config.get("NX_CAS"))) v = "cas";
                else v = "off";
            }
            if ("NX_MAX_ANISO".equals(o.key) && v == null) {
                v = "auto";
            }
            if ("NX_TOUCH_CAMERA_SENS".equals(o.key) && v == null) v = "375";
            for (int k = 0; v != null && k < o.values.length; k++) {
                if (o.values[k].equals(v)) o.pick = k;
            }
        }
        syncOptionViews();
        updateWallpaperUi();
        showDriver();
        updateReadiness();
    }

    private void syncOptionViews() {
        Option shadows = findOption("NX_SHADOWS");
        boolean shadowsOn = shadows != null && "1".equals(shadows.values[shadows.pick]);
        Option uw = findOption("NX_ULTRAWIDE");
        boolean uwOn = uw != null && "1".equals(uw.values[uw.pick]);
        Option stretchOpt = findOption("NX_STRETCH");
        if (uwOn && stretchOpt != null) stretchOpt.pick = 0;
        Option touchShow = findOption("NX_TOUCH_SHOW");
        boolean touchOn = touchShow == null || "1".equals(touchShow.values[touchShow.pick]);
        Option cameraMode = findOption("NX_CAMERA_MODE");
        String cameraModeValue = cameraMode == null ? "float" : cameraMode.values[cameraMode.pick];
        Option sharpModeOpt = findOption("SHARPEN_MODE");
        boolean sharpenOn = sharpModeOpt != null && !"off".equals(sharpModeOpt.values[sharpModeOpt.pick]);
        Option gpLayoutOpt = findOption("NX_GAMEPAD_LAYOUT");
        P5Views.setXboxGamepadLayout(gpLayoutOpt != null && "1".equals(gpLayoutOpt.values[gpLayoutOpt.pick]));

        for (Option o : options) {
            if (o.segView != null) o.segView.setSelectedIndex(o.pick);
            if (o.modalBtn != null) o.modalBtn.setText(label(o) + " ▾");

            boolean enabled = true;
            if ("NX_MALI_LOW_SHADOWS".equals(o.key)) enabled = shadowsOn;
            else if ("SHARPEN_STRENGTH".equals(o.key)) enabled = sharpenOn;
            else if ("NX_UW_STRETCH_UI".equals(o.key)) enabled = uwOn;
            else if ("NX_STRETCH".equals(o.key)) enabled = !uwOn;
            else if ("NX_TOUCH_HIDE".equals(o.key)
                    || "NX_TOUCH_OPACITY".equals(o.key)
                    || "NX_TOUCH_IDLE_DIM".equals(o.key)
                    || "NX_TOUCH_HAPTICS".equals(o.key)
                    || "NX_STICK_SENSITIVITY".equals(o.key)) enabled = touchOn;
            else if ("NX_CAMERA_SENSITIVITY".equals(o.key)) enabled = touchOn && !"touch".equals(cameraModeValue);
            else if ("NX_TOUCH_CAMERA_SENS".equals(o.key)) enabled = "touch".equals(cameraModeValue);
            else if ("NX_TOUCH_HIDE_MOUSE".equals(o.key)) enabled = "touch".equals(cameraModeValue);

            if (o.rowView != null) {
                float alpha = enabled ? 1.0f : 0.36f;
                o.rowView.setTag(alpha);
                o.rowView.setAlpha(alpha);
            }
            if (o.segView != null) o.segView.setEnabled(enabled);
            if (o.modalBtn != null) o.modalBtn.setEnabled(enabled);
        }

        applySubTabVisibility(TAB_CONTROLS, activeSubTab[TAB_CONTROLS]);
        // Update Home hero spec badges
        Option resOpt = findOption("RESOLUTION");
        Option fpsOpt = findOption("NX_FPS_CAP");
        Option gfxOpt = findOption("GRAPHICS");
        Option sharpOpt = findOption("SHARPEN_MODE");
        Option fxaaOpt = findOption("NX_FXAA");

        if (specRes != null && resOpt != null) {
            String resolution = resOpt.values[resOpt.pick];
            String badge = "2160p".equals(resolution) ? "4K"
                    : "1440p".equals(resolution) ? "2K" : resolution.toUpperCase(Locale.ROOT);
            specRes.setValue(badge, true);
        }
        if (specView != null) {
            String viewVal = uwOn ? "HOR+" : (stretchOpt != null && "1".equals(stretchOpt.values[stretchOpt.pick]) ? "STRETCH" : "16:9");
            specView.setValue(viewVal, uwOn);
        }
        if (specFps != null && fpsOpt != null) {
            specFps.setValue(fpsOpt.values[fpsOpt.pick], false);
        }
        if (specGfx != null && gfxOpt != null) {
            specGfx.setValue(gfxOpt.values[gfxOpt.pick].toUpperCase(Locale.ROOT), false);
        }
        if (specExtra != null) {
            String sm = (sharpOpt != null) ? sharpOpt.values[sharpOpt.pick] : "off";
            boolean fxaaOn = fxaaOpt != null && "1".equals(fxaaOpt.values[fxaaOpt.pick]);
            String enhVal;
            if ("fsr".equals(sm)) enhVal = "FSR";
            else if ("cas".equals(sm) && fxaaOn) enhVal = "CAS+AA";
            else if ("cas".equals(sm)) enhVal = "CAS";
            else if (fxaaOn) enhVal = "FXAA";
            else enhVal = "OFF";
            specExtra.setValue(enhVal, !"OFF".equals(enhVal));
        }
    }

    private void buildUpdateNotice(FrameLayout root) {
        updateNotice = new P5Views.AngledRowLayout(this);
        updateNotice.setHighlight(true);
        updateNotice.setOrientation(LinearLayout.HORIZONTAL);
        updateNotice.setGravity(Gravity.CENTER_VERTICAL);
        updateNotice.setPadding(dp(14), dp(8), dp(10), dp(8));

        LinearLayout copy = new LinearLayout(this);
        copy.setOrientation(LinearLayout.VERTICAL);
        copy.setGravity(Gravity.CENTER_VERTICAL);
        updateNoticeTitle = new TextView(this);
        updateNoticeTitle.setTypeface(P5Theme.monoBold());
        updateNoticeTitle.setTextColor(P5Theme.ACID_YELLOW);
        updateNoticeTitle.setTextSize(10.5f);
        updateNoticeTitle.setSingleLine(true);
        copy.addView(updateNoticeTitle);
        updateNoticeBody = new TextView(this);
        updateNoticeBody.setTypeface(P5Theme.bodyRegular());
        updateNoticeBody.setTextColor(P5Theme.PAPER_WHITE);
        updateNoticeBody.setTextSize(11.5f);
        updateNoticeBody.setSingleLine(true);
        updateNoticeBody.setEllipsize(android.text.TextUtils.TruncateAt.END);
        copy.addView(updateNoticeBody);
        updateNotice.addView(copy, new LinearLayout.LayoutParams(0, dp(40), 1f));

        updateNoticeAction = new P5Views.SlashButton(this, t("ACTUALIZAR", "UPDATE"), true, 38);
        updateNoticeAction.setPrimarySlashVisible(false);
        updateNoticeAction.setPrimaryLabelSizeDp(13);
        updateNoticeAction.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { startUpdateDownload(); }
        });
        LinearLayout.LayoutParams actionParams = new LinearLayout.LayoutParams(dp(112), dp(38));
        actionParams.leftMargin = dp(8);
        updateNotice.addView(updateNoticeAction, actionParams);
        updateNotice.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { startUpdateDownload(); }
        });
        updateNotice.setVisibility(View.GONE);
        FrameLayout.LayoutParams params = new FrameLayout.LayoutParams(dp(350), dp(64), Gravity.BOTTOM | Gravity.END);
        params.rightMargin = dp(24);
        params.bottomMargin = dp(80);
        root.addView(updateNotice, params);
    }

    private void registerUpdateDownloadReceiver() {
        IntentFilter filter = new IntentFilter(DownloadManager.ACTION_DOWNLOAD_COMPLETE);
        updateDownloadReceiver = new BroadcastReceiver() {
            @Override public void onReceive(Context context, Intent intent) {
                if (intent == null || !DownloadManager.ACTION_DOWNLOAD_COMPLETE.equals(intent.getAction())) return;
                long id = intent.getLongExtra(DownloadManager.EXTRA_DOWNLOAD_ID, -1L);
                if (id == updateDownloadId) onUpdateDownloadComplete(id);
            }
        };
        if (Build.VERSION.SDK_INT >= 33)
            registerReceiver(updateDownloadReceiver, filter, Context.RECEIVER_NOT_EXPORTED);
        else registerReceiver(updateDownloadReceiver, filter);
    }

    private void checkForUpdatesOnLaunch() {
        Thread check = new Thread(new Runnable() {
            @Override public void run() {
                HttpURLConnection connection = null;
                try {
                    connection = (HttpURLConnection) new URL(RELEASES_API).openConnection();
                    connection.setConnectTimeout(8000);
                    connection.setReadTimeout(8000);
                    connection.setRequestProperty("Accept", "application/vnd.github+json");
                    connection.setRequestProperty("User-Agent", "P5RP-Android");
                    if (connection.getResponseCode() != HttpURLConnection.HTTP_OK) return;

                    StringBuilder response = new StringBuilder();
                    try (BufferedReader reader = new BufferedReader(
                            new InputStreamReader(connection.getInputStream(), "UTF-8"))) {
                        char[] buffer = new char[4096];
                        int count;
                        while ((count = reader.read(buffer)) != -1) response.append(buffer, 0, count);
                    }
                    String installedVersion = "0";
                    try {
                        installedVersion = getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
                    } catch (Exception ignored) {}

                    JSONArray releases = new JSONArray(response.toString());
                    String newestVersion = null;
                    String newestUrl = null;
                    for (int i = 0; i < releases.length(); i++) {
                        JSONObject release = releases.optJSONObject(i);
                        if (release == null || release.optBoolean("draft", false)) continue;
                        String tag = release.optString("tag_name", "");
                        if (compareVersions(tag, installedVersion) <= 0) continue;
                        JSONArray assets = release.optJSONArray("assets");
                        if (assets == null) continue;
                        for (int a = 0; a < assets.length(); a++) {
                            JSONObject asset = assets.optJSONObject(a);
                            if (asset == null) continue;
                            String name = asset.optString("name", "");
                            if (!"P5R-Shift.apk".equalsIgnoreCase(name)) continue;
                            String url = asset.optString("browser_download_url", "");
                            if (!url.startsWith("https://github.com/liulianpi716-ui/P5R-Shift/releases/download/")) continue;
                            if (newestVersion == null || compareVersions(tag, newestVersion) > 0) {
                                newestVersion = tag;
                                newestUrl = url;
                            }
                        }
                    }
                    if (newestVersion == null || newestUrl == null) return;
                    final String foundVersion = newestVersion.replaceFirst("^[vV]", "");
                    final String foundUrl = newestUrl;
                    runOnUiThread(new Runnable() {
                        @Override public void run() { showUpdateNotice(foundVersion, foundUrl); }
                    });
                } catch (Exception ignored) {
                    // Offline launch is normal; check again the next time the user opens P5RP.
                } finally {
                    if (connection != null) connection.disconnect();
                }
            }
        }, "p5rp-release-check");
        check.setDaemon(true);
        check.start();
    }

    private int compareVersions(String first, String second) {
        String a = first == null ? "" : first.replaceFirst("^[vV]", "");
        String b = second == null ? "" : second.replaceFirst("^[vV]", "");
        String[] left = a.split("\\.");
        String[] right = b.split("\\.");
        if (left.length == 0 || right.length == 0) return -1;
        for (int i = 0; i < Math.max(left.length, right.length); i++) {
            int x, y;
            try { x = i < left.length ? Integer.parseInt(left[i].replaceAll("[^0-9].*$", "")) : 0; }
            catch (Exception e) { return -1; }
            try { y = i < right.length ? Integer.parseInt(right[i].replaceAll("[^0-9].*$", "")) : 0; }
            catch (Exception e) { return -1; }
            if (x != y) return x < y ? -1 : 1;
        }
        return 0;
    }

    private void showUpdateNotice(String version, String apkUrl) {
        if (isFinishing() || updateNotice == null) return;
        updateVersion = version;
        updateApkUrl = apkUrl;
        updateNoticeTitle.setText(t("ACTUALIZACIÓN DISPONIBLE", "UPDATE AVAILABLE"));
        updateNoticeBody.setText(Lang.f("P5RP v%s · Descargar e instalar", "P5RP v%s · Download and install", version));
        updateNoticeAction.setText(t("ACTUALIZAR", "UPDATE"));
        updateNoticeAction.setEnabled(true);
        updateNotice.setVisibility(activeTab == TAB_PLAY ? View.VISIBLE : View.GONE);
    }

    private boolean canRequestPackageInstalls() {
        return Build.VERSION.SDK_INT < 26 || getPackageManager().canRequestPackageInstalls();
    }

    private void startUpdateDownload() {
        if (updateApkUrl == null) return;
        if (!canRequestPackageInstalls()) {
            try {
                waitingForUpdatePermission = true;
                Intent settings = new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                        Uri.parse("package:" + getPackageName()));
                startActivity(settings);
            } catch (Exception e) {
                waitingForUpdatePermission = false;
                Toast.makeText(this, t("No se pudo abrir el permiso de instalación", "Could not open install permission settings"),
                        Toast.LENGTH_LONG).show();
            }
            return;
        }
        beginUpdateDownload();
    }

    private void beginUpdateDownload() {
        DownloadManager manager = (DownloadManager) getSystemService(DOWNLOAD_SERVICE);
        if (manager == null || updateApkUrl == null) return;
        try {
            DownloadManager.Request request = new DownloadManager.Request(Uri.parse(updateApkUrl));
            request.setTitle("P5RP v" + updateVersion);
            request.setDescription(t("Descargando actualización", "Downloading update"));
            request.setNotificationVisibility(DownloadManager.Request.VISIBILITY_VISIBLE_NOTIFY_COMPLETED);
            request.setDestinationInExternalFilesDir(this, Environment.DIRECTORY_DOWNLOADS,
                    "p5rp-update-" + updateVersion + "-" + System.currentTimeMillis() + ".apk");
            updateDownloadId = manager.enqueue(request);
            updateNoticeTitle.setText(t("DESCARGANDO ACTUALIZACIÓN", "DOWNLOADING UPDATE"));
            updateNoticeBody.setText(t("Android te pedirá confirmar la instalación.",
                    "Android will ask you to confirm installation."));
            updateNoticeAction.setText(t("DESCARGANDO", "DOWNLOADING"));
            updateNoticeAction.setEnabled(false);
        } catch (Exception e) {
            updateNoticeBody.setText(t("No se pudo iniciar la descarga.", "Could not start the download."));
            updateNoticeAction.setEnabled(true);
        }
    }

    private void onUpdateDownloadComplete(long id) {
        DownloadManager manager = (DownloadManager) getSystemService(DOWNLOAD_SERVICE);
        if (manager == null) return;
        try (Cursor cursor = manager.query(new DownloadManager.Query().setFilterById(id))) {
            if (cursor == null || !cursor.moveToFirst()) return;
            int status = cursor.getInt(cursor.getColumnIndexOrThrow(DownloadManager.COLUMN_STATUS));
            if (status == DownloadManager.STATUS_SUCCESSFUL) {
                Uri apkUri = manager.getUriForDownloadedFile(id);
                if (apkUri == null) throw new IllegalStateException("Downloaded APK URI is missing");
                Intent install = new Intent(Intent.ACTION_INSTALL_PACKAGE);
                install.setDataAndType(apkUri, "application/vnd.android.package-archive");
                install.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
                install.putExtra(Intent.EXTRA_RETURN_RESULT, true);
                startActivity(install);
            } else if (status == DownloadManager.STATUS_FAILED) {
                updateNoticeTitle.setText(t("DESCARGA FALLIDA", "DOWNLOAD FAILED"));
                updateNoticeBody.setText(t("Comprueba tu conexión y vuelve a intentarlo.",
                        "Check your connection and try again."));
                updateNoticeAction.setText(t("REINTENTAR", "RETRY"));
                updateNoticeAction.setEnabled(true);
            }
        } catch (Exception e) {
            updateNoticeTitle.setText(t("NO SE PUDO INSTALAR", "INSTALL COULD NOT START"));
            updateNoticeBody.setText(t("Abre Descargas e intenta instalar P5RP manualmente.",
                    "Open Downloads and try installing P5RP manually."));
            updateNoticeAction.setText(t("REINTENTAR", "RETRY"));
            updateNoticeAction.setEnabled(true);
        }
    }

    private String buildVersionStamp() {
        try {
            String ver = getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
            if (ver != null && !ver.isEmpty()) return "v" + ver;
        } catch (Exception ignored) {
        }
        return "P5RP";
    }

    private String cleanReadySummary() {
        String drv = activeDriver(this);
        String drvLabel = drv.isEmpty() ? t("Driver del sistema", "System Driver") : drv;
        return "Persona 5 Royal 1.0.0 · " + drvLabel;
    }

    private void updateReadiness() {
        String playLabel;
        String title;
        String body;
        boolean warn = false;

        if (!hasAccess()) {
            warn = true;
            title = t("PERMISO REQUERIDO", "ACCESS REQUIRED");
            body = t("Hace falta acceso a todos los archivos para leer los datos del juego.",
                    "All-files access is required to read your Persona 5 Royal data.");
            playLabel = t("DAR PERMISO", "GRANT ACCESS");
        } else if (autoScanRunning) {
            title = t("Buscando el juego…", "Checking game files…");
            body = gameName();
            playLabel = t("INICIAR", "PLAY");
        } else if (gameUri() != null && !gameReadable()) {
            warn = true;
            title = t("ARCHIVO NO LEGIBLE", "GAME FILE UNREADABLE");
            body = Lang.f("No se puede leer %s. Vuelve a elegir el archivo.",
                    "Cannot read %s. Please select the file again.", gameName());
            playLabel = t("ELEGIR JUEGO", "CHOOSE GAME");
        } else if (gameUri() != null && !hasKeys()) {
            warn = true;
            title = t("FALTA PROD.KEYS", "MISSING PROD.KEYS");
            body = t("Elige el archivo prod.keys de tu consola en Archivos.",
                    "Select your console's prod.keys file to decrypt the game.");
            playLabel = t("ELEGIR KEYS", "CHOOSE KEYS");
        } else if (gameUri() != null && !prepared()) {
            warn = true;
            title = t("PREPARACIÓN PENDIENTE", "PREPARATION NEEDED");
            body = Lang.f("Juego: %s. Falta traducir los shaders una sola vez.",
                    "Game: %s. One-time shader translation is needed.", gameName());
            playLabel = t("PREPARAR", "PREPARE GAME");
        } else if (gameUri() != null) {
            title = t("LISTO PARA JUGAR", "READY TO PLAY");
            body = cleanReadySummary();
            playLabel = t("JUGAR  ▶", "PLAY  ▶");
        } else if (!hasData()) {
            warn = true;
            title = t("SIN DATOS DE JUEGO", "NO GAME DATA");
            body = t("Elige tu archivo .nsp / .xci (Persona 5 Royal 1.0.0) y prod.keys.",
                    "Choose your Persona 5 Royal 1.0.0 .nsp / .xci and prod.keys.");
            playLabel = t("ELEGIR JUEGO", "CHOOSE GAME");
        } else if (wrongBuild() != null) {
            warn = true;
            title = t("VERSIÓN NO COMPATIBLE", "UNSUPPORTED BUILD");
            body = Lang.f("exefs/main build %s no es P5R 1.0.0 base.",
                    "exefs/main build %s is not base P5R 1.0.0.", wrongBuild());
            playLabel = t("REINTENTAR", "CHECK AGAIN");
        } else {
            title = t("LISTO PARA JUGAR", "READY TO PLAY");
            body = cleanReadySummary();
            playLabel = t("JUGAR  ▶", "PLAY  ▶");
        }

        heroPlay.setText(playLabel);
        heroPlay.setWarningStyle(warn);
        pinnedPlay.setText(playLabel);
        pinnedPlay.setWarningStyle(warn);

        heroStatusCard.setHighlight(warn);
        heroStatusTitle.setTextColor(warn ? P5Theme.ACID_YELLOW : P5Theme.PAPER_WHITE);
        heroStatusTitle.setText(title);
        heroStatusBody.setText(body);

        railStatusText.setTextColor(warn ? P5Theme.ACID_YELLOW : P5Theme.MUTED_TEXT);
        railStatusText.setText(warn ? ("! " + title) : buildVersionStamp());

        if (gameSub != null) {
            gameSub.setText(gameUri() != null ? gameName()
                    : (hasData() ? t("Carpeta de datos: " + dataDir().getName(), "Data folder: " + dataDir().getName())
                    : t("Ningún archivo elegido", "No game file selected")));
        }
        if (keysSub != null) {
            keysSub.setText(hasKeys() ? t("prod.keys instalado", "prod.keys installed")
                    : t("prod.keys no encontrado", "prod.keys not installed"));
        }
    }

    // ---- Dialogs & Activity results ----

    void tell(String title, String message) {
        P5Views.showMessageDialog(this, title, message, "OK", null, null, null, null);
    }

    void askImport() {
        P5Views.showMessageDialog(this,
                t("Importar partidas", "Import Saves"),
                t("Elige un archivo ZIP o una carpeta con partidas de Persona 5 Royal (DATA01, DATA02... y SYSTEM). Se guarda copia de seguridad de tus partidas actuales.",
                        "Pick a ZIP file or folder with Persona 5 Royal saves (DATA01, DATA02... and SYSTEM). Your current saves are backed up first."),
                t("ZIP", "ZIP FILE"),
                new Runnable() {
                    @Override
                    public void run() {
                        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                        i.addCategory(Intent.CATEGORY_OPENABLE);
                        i.setType("*/*");
                        i.putExtra(Intent.EXTRA_MIME_TYPES, new String[] {
                                "application/zip", "application/x-zip-compressed", "application/octet-stream"});
                        startActivityForResult(i, PICK_ZIP);
                    }
                },
                t("CARPETA", "FOLDER"),
                new Runnable() {
                    @Override
                    public void run() {
                        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK_FOLDER);
                    }
                },
                t("CANCELAR", "CANCEL"));
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == PREPARE) {
            refresh();
            return;
        }
        if (result != RESULT_OK || data == null) return;
        if (request == PICK_KEYS) {
            onKeysPicked(data);
            refresh();
            return;
        }
        if (request == PICK_CPK) {
            new PatchManager(this).open(data);
            return;
        }
        if (data.getData() == null) return;
        if (request == SkinManager.IMPORT || request == SkinManager.EXPORT) {
            new SkinManager(this).result(request, data.getData());
            return;
        }
        if (request == PICK_GAME) {
            onGamePicked(data.getData());
            refresh();
            return;
        }
        if (request == PICK_ICON) {
            onIconPicked(data.getData());
            return;
        }
        if (request == PICK_WALLPAPER) {
            onWallpaperPicked(data.getData());
            return;
        }
        if (request == PICK_DRIVER) {
            importDriver(data.getData());
            return;
        }
        try {
            SaveFiles.Result r = request == PICK_ZIP ? SaveFiles.importZip(getContentResolver(), data.getData())
                    : request == PICK_FOLDER ? SaveFiles.importTree(getContentResolver(), data.getData()) : null;
            if (r == null) {
                tell(t("No hay partidas", "No saves found"),
                        t("Ahí no encontré partidas de Persona 5 Royal: busca DATA01, DATA02... o SYSTEM.",
                                "No Persona 5 Royal saves found there: look for DATA01, DATA02... or SYSTEM."));
                return;
            }
            String slots = r.slots.isEmpty() ? t("solo ajustes del sistema", "system settings only")
                    : Lang.f("ranuras %s", "slots %s", android.text.TextUtils.join(", ", r.slots));
            String kept = r.backup == null ? "" : Lang.f("\n\nTus partidas anteriores quedaron en user/%s.",
                    "\n\nYour previous saves are in user/%s.", r.backup);
            tell(t("Partidas importadas", "Saves imported"),
                    Lang.f("%d archivos (%s). Ábrelas desde Cargar partida.", "%d files (%s). Open them from Load Game.",
                            r.files, slots) + kept);
        } catch (Exception e) {
            tell(t("No se pudo importar", "Import failed"), String.valueOf(e.getMessage()));
        }
    }

    void exportSaves() {
        try {
            File out = SaveFiles.export();
            if (out != null) {
                android.media.MediaScannerConnection.scanFile(this, new String[] {out.getPath()}, null, null);
            }
            if (out == null) {
                tell(t("No hay partidas", "No saves"), t("Todavía no hay partidas guardadas.", "There are no saves yet."));
            } else {
                tell(t("Partidas exportadas", "Saves exported"),
                        Lang.f("Guardadas en Descargas/%s. Se importan tal cual con el botón Importar.",
                                "Saved to Download/%s. Use Import to restore.", out.getName()));
            }
        } catch (Exception e) {
            tell(t("No se pudo exportar", "Export failed"), String.valueOf(e.getMessage()));
        }
    }

    void askAccess() {
        if (Build.VERSION.SDK_INT < 30) {
            requestPermissions(new String[] {
                    android.Manifest.permission.READ_EXTERNAL_STORAGE,
                    android.Manifest.permission.WRITE_EXTERNAL_STORAGE
            }, 100);
            return;
        }
        try {
            startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + getPackageName())));
        } catch (Exception e) {
            startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
        }
    }

    // ---- config.txt persistence (identical format to original Launcher) ----

    static Map<String, String> readConfig(File f) {
        Map<String, String> out = new LinkedHashMap<>();
        if (!f.canRead()) {
            TouchDeck.normalizeVisibility(out);
            return out;
        }
        try (BufferedReader r = new BufferedReader(new FileReader(f))) {
            for (String line; (line = r.readLine()) != null; ) {
                line = line.trim();
                int eq = line.indexOf('=');
                if (eq > 0) out.put(line.substring(0, eq), line.substring(eq + 1));
            }
        } catch (Exception ignored) {
        }
        TouchDeck.normalizeVisibility(out);
        if ("90".equals(out.get("NX_FPS_CAP"))) out.put("NX_FPS_CAP", "60");
        return out;
    }

    static boolean writeConfig(File f, Map<String, String> config) {
        try (FileWriter w = new FileWriter(f)) {
            for (Map.Entry<String, String> e : config.entrySet()) w.write(e.getKey() + "=" + e.getValue() + "\n");
            return true;
        } catch (Exception e) {
            return false;
        }
    }

    static void applyResolutionConfig(Map<String, String> config) {
        String res = config.get("RESOLUTION");
        if (res == null || res.isEmpty()) res = "720p";
        config.put("RESOLUTION", res);
        // Use the console output for every preset. Only the game's 3D targets change.
        config.put("NX_HANDHELD", "0");
        config.put("NX_HUD_1080", "0");
        config.put("NX_LOW_3D", "0");
        config.put("resolution", "1080p");
        config.put("NX_RENDER_RES", "1080p");
        config.put("NX_RES", "1080p");
    }

    static boolean normalizeRemovedResolutionOptions(Map<String, String> config) {
        boolean changed = false;
        if ("native".equals(config.get("RESOLUTION"))) {
            config.put("RESOLUTION", "1080p");
            changed = true;
        }
        String hud = config.get("NX_HUD_RES");
        if ("2160p".equals(hud)) {
            config.put("NX_HUD_RES", "1440p");
            changed = true;
        } else if ("native".equals(hud)) {
            config.put("NX_HUD_RES", "1080p");
            changed = true;
        }
        return changed;
    }

    static boolean syncNative3DBootConfig(Map<String, String> config) {
        String resolution = config.get("RESOLUTION");
        int width = 0, height = 0;
        if ("360p".equals(resolution)) { width = 640; height = 360; }
        else if ("480p".equals(resolution)) { width = 854; height = 480; }
        else if ("540p".equals(resolution)) { width = 960; height = 540; }
        else if ("720p".equals(resolution)) { width = 1280; height = 720; }
        else if ("1080p".equals(resolution)) { width = 1920; height = 1080; }
        else if ("1440p".equals(resolution)) { width = 2560; height = 1440; }
        else if ("2160p".equals(resolution)) { width = 3840; height = 2160; }
        File dir = new File(dataDir(), "extract/romfs/app_config");
        File xmlFile = new File(dir, "boot_config.xml");
        File backup = new File(dir, "boot_config.nx_3d_original.xml");
        File written = new File(dir, "boot_config.nx_3d_written.xml");
        try {
            if (width == 0) {
                if (!backup.isFile()) return true;
                if (!written.isFile() || !java.util.Arrays.equals(readBytes(xmlFile), readBytes(written))) return false;
                byte[] original = readBytes(backup);
                if (original.length == 0) xmlFile.delete();
                else try (FileOutputStream out = new FileOutputStream(xmlFile)) { out.write(original); }
                backup.delete();
                written.delete();
                config.remove("NX_3D_RES");
                return true;
            }
            if (!dir.isDirectory() && !dir.mkdirs()) return false;
            if (!backup.exists()) {
                if (xmlFile.isFile()) {
                    try (FileOutputStream out = new FileOutputStream(backup)) { out.write(readBytes(xmlFile)); }
                } else {
                    try (FileOutputStream out = new FileOutputStream(backup)) { out.write(new byte[0]); }
                }
            }
            DocumentBuilderFactory factory = DocumentBuilderFactory.newInstance();
            javax.xml.parsers.DocumentBuilder builder = factory.newDocumentBuilder();
            builder.setEntityResolver(new EntityResolver() {
                @Override public InputSource resolveEntity(String publicId, String systemId) {
                    return new InputSource(new StringReader(""));
                }
            });
            Document doc;
            if (xmlFile.isFile() && xmlFile.length() > 0) {
                try (FileInputStream in = new FileInputStream(xmlFile)) { doc = builder.parse(in); }
            } else {
                doc = builder.newDocument();
                doc.appendChild(doc.createElement("Application"));
                String mode = config.get("NX_CAMERA_MODE");
                if ("touch".equals(mode) || "swipe".equals(mode)) {
                    Element params = doc.createElement("params");
                    Element mouse = doc.createElement("param");
                    mouse.setAttribute("name", "enable-mouse");
                    mouse.setTextContent("true");
                    params.appendChild(mouse);
                    doc.getDocumentElement().appendChild(params);
                }
            }
            Element root = doc.getDocumentElement();
            Element platforms = firstChild(root, "Platforms");
            if (platforms == null) { platforms = doc.createElement("Platforms"); root.appendChild(platforms); }
            Element platform = findPlatform(platforms);
            if (platform == null) {
                platform = doc.createElement("Platform");
                platform.setAttribute("name", "NX");
                platform.setAttribute("mode", "console");
                platforms.appendChild(platform);
            }
            Element params = firstChild(platform, "params");
            if (params == null) { params = doc.createElement("params"); platform.appendChild(params); }
            setParam(doc, params, "resolution-width-3d", Integer.toString(width));
            setParam(doc, params, "resolution-height-3d", Integer.toString(height));
            File temp = new File(dir, "boot_config.nx_3d_tmp.xml");
            javax.xml.transform.Transformer transformer = TransformerFactory.newInstance().newTransformer();
            transformer.setOutputProperty(OutputKeys.ENCODING, "UTF-8");
            transformer.setOutputProperty(OutputKeys.INDENT, "no");
            try (FileOutputStream out = new FileOutputStream(temp)) {
                transformer.transform(new DOMSource(doc), new StreamResult(out));
            }
            if (!temp.renameTo(xmlFile)) {
                try (FileInputStream in = new FileInputStream(temp); FileOutputStream out = new FileOutputStream(xmlFile)) {
                    byte[] buf = new byte[4096];
                    for (int n; (n = in.read(buf)) > 0;) out.write(buf, 0, n);
                }
                temp.delete();
            }
            try (FileOutputStream out = new FileOutputStream(written)) { out.write(readBytes(xmlFile)); }
            config.put("NX_3D_RES", width + "x" + height);
            return true;
        } catch (Exception e) {
            android.util.Log.e("P5R_RES", "boot_config sync failed", e);
            return false;
        }
    }

    private static byte[] readBytes(File file) throws Exception {
        try (FileInputStream in = new FileInputStream(file); java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream()) {
            byte[] buf = new byte[4096];
            for (int n; (n = in.read(buf)) > 0;) out.write(buf, 0, n);
            return out.toByteArray();
        }
    }

    private static Element firstChild(Element parent, String name) {
        for (Node n = parent.getFirstChild(); n != null; n = n.getNextSibling())
            if (n instanceof Element && name.equals(n.getNodeName())) return (Element) n;
        return null;
    }

    private static Element findPlatform(Element platforms) {
        for (Node n = platforms.getFirstChild(); n != null; n = n.getNextSibling()) {
            if (n instanceof Element && "Platform".equals(n.getNodeName())
                    && "NX".equals(((Element) n).getAttribute("name"))
                    && "console".equals(((Element) n).getAttribute("mode"))) return (Element) n;
        }
        return null;
    }

    private static void setParam(Document doc, Element params, String name, String value) {
        NodeList nodes = params.getElementsByTagName("param");
        Element target = null;
        for (int i = 0; i < nodes.getLength(); i++) {
            Element e = (Element) nodes.item(i);
            if (name.equals(e.getAttribute("name"))) { target = e; break; }
        }
        if (target == null) { target = doc.createElement("param"); target.setAttribute("name", name); params.appendChild(target); }
        target.setTextContent(value);
    }

    void load() {
        config.clear();
        config.putAll(readConfig(new File(dataDir(), "config.txt")));
        String oldTouchMouse = config.remove("NX_TOUCH_MOUSE");
        String oldCameraMode = config.get("NX_CAMERA_MODE");
        boolean migrate = PadStyle.migrate(config) || oldTouchMouse != null || "swipe".equals(oldCameraMode);
        boolean migrateResolution = normalizeRemovedResolutionOptions(config);
        if (migrateResolution) {
            applyResolutionConfig(config);
            migrate = true;
        }
        if ("1".equals(oldTouchMouse) || "swipe".equals(oldCameraMode))
            config.put("NX_CAMERA_MODE", "touch");
        if (migrate) {
            File f = new File(dataDir(), "config.txt");
            if ((!migrateResolution || syncNative3DBootConfig(config)) && writeConfig(f, config))
                syncTouchMouseBootConfig();
        }
    }

    // 全新安装时的默认配置：首次启动若没有 config.txt，就按这份写出，新玩家直接是调好的画质设置，
    // 不用自己逐项调。只在“完全没有 config.txt”时生效——已有的配置（无论多旧）一律不动。
    // Preserve saved native gains. The previous 150% (375) is the new reference.
    static final String[] TOUCH_SENS_VALUES = {"0", "63", "125", "188", "250", "313", "375", "438", "500", "563", "625"};
    static final String[] TOUCH_SENS_LABELS = {"0%", "17%", "33%", "50%", "67%", "83%", "100%", "117%", "133%", "150%", "167%"};

    private static final String[] DEFAULT_CONFIG = {
        "RESOLUTION=1080p",
        "NX_HUD_RES=1080p",
        "SHARPEN_MODE=cas",
        "SHARPEN_STRENGTH=strong",
        "NX_FXAA=0",
        "NX_COLOR_PROFILE=0",
        "NX_ULTRAWIDE=0",
        "NX_UW_STRETCH_UI=0",
        "NX_STRETCH=0",
        "language=zh-Hans",
        "NX_FPS_CAP=60",
        "NX_REPLAY_THREAD=0",
        "NX_ASYNC_PIPELINES=2",
        "GRAPHICS=high",
        "NX_SHADOWS=0",
        "NX_MALI_LOW_SHADOWS=0",
        "NX_DISABLE_BLOOM=1",
        "NX_NO_CROWD=0",
        "NX_SHOW_FPS=0",
        "NX_ENABLE_LOG=1",
        "NX_TOUCH_SHOW=1",
        "NX_TOUCH_HIDE=0",
        "NX_TOUCH_MIRROR=0",
        "NX_TOUCH_IDLE_DIM=1",
        "NX_TOUCH_OPACITY=100",
        "NX_TOUCH_HAPTICS=0",
        "NX_TOUCH_ACTION_EYE=1",
        "NX_TOUCH_ACTION_RUN=1",
        "NX_TOUCH_ACTION_SOUND=1",
        "NX_TOUCH_ACTION_GUIDE=0",
        "NX_STICK_SENSITIVITY=100",
        "NX_CAMERA_SENSITIVITY=100%",
        "NX_TOUCH_CAMERA_SENS=375",
        "NX_TOUCH_HIDE_MOUSE=1",
        "NX_CAMERA_MODE=touch",
        "NX_P5R_PROMPT_STYLE=auto",
        "NX_P5R_PAD_STYLE=xbox",
        "NX_P5R_SKIP_INTRO=0",
        "NX_STICK_DPAD_UD=0",
        "NX_HANDHELD=0",
        "resolution=1080p",
        "NX_RENDER_RES=1080p",
        "NX_LOW_3D=0",
        "NX_3D_RES=1920x1080",
        "NX_RES=1080p",
        "NX_HUD_1080=0",
        "NX_FSR=0",
        "NX_CAS=1",
        "NX_CAS_STRENGTH=1.00",
        "NX_FSR_SHARP=0.00",
        "NX_TOUCH_PROFILE_VERSION=5",
        "NX_TOUCH_LAYOUT=" + PadStyle.preset("xbox", false),
        "NX_MAX_ANISO=4",
    };

    void writeDefaultConfigIfMissing() {
        if (!hasAccess()) return;
        File f = new File(dataDir(), "config.txt");
        if (f.exists() && f.length() > 0) return;  // 已有配置就是玩家的，这里绝不覆盖
        dataDir().mkdirs();
        Map<String, String> defaults = new LinkedHashMap<>();
        for (String line : DEFAULT_CONFIG) {
            int eq = line.indexOf('=');
            if (eq > 0) defaults.put(line.substring(0, eq), line.substring(eq + 1));
        }
        TouchDeck.preset(TouchDeck.TOUCH, false).save(defaults);
        if (writeConfig(f, defaults)) config.putAll(defaults);
    }

    boolean save() { return save(false); }

    private boolean save(boolean resetDeck) {
        if (!hasAccess()) return false;
        dataDir().mkdirs();
        if (!dataDir().isDirectory()) return false;
        load();
        String previousStyle = PadStyle.current(config);
        config.remove("NX_GAMEPAD_MAP");
        for (Option o : options) config.put(o.key, o.values[o.pick]);
        TouchDeck.setHidden(config, "1".equals(config.get("NX_TOUCH_HIDE")));
        if (resetDeck) TouchDeck.preset("xbox", false).save(config);
        else PadStyle.select(config, previousStyle);
        applyResolutionConfig(config);
        for (String k : new String[] {"RENDER_SCALE", "NX_ANISO_MAX", "NX_LOD_BIAS"}) config.remove(k);
        if ("auto".equals(config.get("NX_MAX_ANISO"))) config.remove("NX_MAX_ANISO");
        applySharpening(config);
        if ("1".equals(config.get("NX_ULTRAWIDE"))) config.put("NX_STRETCH", "0");
        final String preset = config.get("GRAPHICS");
        if ("low".equals(preset)) config.put("NX_LOD_BIAS", "1");
        else if ("medium".equals(preset)) config.put("NX_LOD_BIAS", "0.5");
        else if ("sharp".equals(preset)) config.put("NX_LOD_BIAS", "-0.5");
        if (!syncNative3DBootConfig(config) || !writeConfig(new File(dataDir(), "config.txt"), config)) {
            Toast.makeText(this, t("No se pudo guardar la configuración.", "Could not save the configuration."),
                    Toast.LENGTH_LONG).show();
            return false;
        }
        syncTouchMouseBootConfig();
        return true;
    }

    private void syncTouchMouseBootConfig() {
        final String xml = "<Application><params><param name=\"enable-mouse\">true</param></params></Application>\n";
        File dir = new File(dataDir(), "extract/romfs/app_config");
        File xmlFile = new File(dir, "boot_config.xml");
        File marker = new File(dir, "boot_config.nx_touch_mouse_created");
        boolean enabled = "touch".equals(config.get("NX_CAMERA_MODE"))
                || "swipe".equals(config.get("NX_CAMERA_MODE"));
        try {
            if (enabled) {
                if (xmlFile.exists()) return; // Preserve user/game files; only create the known-missing file.
                if (!dir.isDirectory() && !dir.mkdirs()) return;
                try (FileWriter w = new FileWriter(xmlFile)) { w.write(xml); }
                try (FileWriter w = new FileWriter(marker)) { w.write("NX_CAMERA_MODE=touch\n"); }
            } else if (marker.isFile() && xmlFile.isFile()) {
                StringBuilder existing = new StringBuilder();
                try (BufferedReader r = new BufferedReader(new FileReader(xmlFile))) {
                    for (String line; (line = r.readLine()) != null; ) existing.append(line).append('\n');
                }
                if (xml.equals(existing.toString())) xmlFile.delete();
                marker.delete();
            }
        } catch (Exception ignored) { }
    }

    int dp(int v) { return Math.round(v * getResources().getDisplayMetrics().density); }

    // ---- custom GPU driver ----

    static File driverDir(Context host) {
        File d = new File(host.getFilesDir(), "gpu_driver");
        if (!d.exists()) d.mkdirs();
        return d;
    }

    static String activeDriver(Context host) {
        try (BufferedReader r = new BufferedReader(new FileReader(new File(driverDir(host), "active.txt")))) {
            String line = r.readLine();
            return line == null ? "" : line.trim();
        } catch (Exception e) {
            return "";
        }
    }

    // What the native side did with that driver ("loaded <file>" / "failed"), written on every start: active.txt alone
    // says only what was picked, and a driver that fails to open silently falls back to the system one.
    static String driverStatus(Context host) {
        try (BufferedReader r = new BufferedReader(new FileReader(new File(driverDir(host), "status.txt")))) {
            String line = r.readLine();
            return line == null ? "" : line.trim();
        } catch (Exception e) {
            return "";
        }
    }

    void showDriver() {
        if (driverSub == null) return;
        String a = activeDriver(this);
        if (a.isEmpty()) {
            driverSub.setText(t("Driver del sistema", "System driver"));
            return;
        }
        if (driverStatus(this).startsWith("failed"))
            a += " — " + t("no se pudo cargar, se usa el driver del sistema",
                    "failed to load, the system driver is used");
        driverSub.setText(a);
    }

    void removeDriver() {
        File[] files = driverDir(this).listFiles();
        if (files != null) for (File f : files) f.delete();
        showDriver();
        updateReadiness();
        Toast.makeText(this, t("Driver del sistema activado", "System driver restored"), Toast.LENGTH_LONG).show();
    }

    static void copy(InputStream in, File dest) throws java.io.IOException {
        try (OutputStream out = new FileOutputStream(dest)) {
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
    }

    void importDriver(Uri uri) {
        try {
            String picked = displayName(uri);
            File dir = driverDir(this);
            File[] old = dir.listFiles();
            if (old != null) for (File f : old) f.delete();
            String libName = null;
            if (picked.toLowerCase(Locale.ROOT).endsWith(".zip")) {
                String soEntry = null, wanted = null;
                try (java.util.zip.ZipInputStream zin = new java.util.zip.ZipInputStream(getContentResolver().openInputStream(uri))) {
                    java.util.zip.ZipEntry e;
                    while ((e = zin.getNextEntry()) != null) {
                        String base = new File(e.getName()).getName();
                        if (e.isDirectory()) continue;
                        if (base.equals("meta.json")) {
                            java.io.ByteArrayOutputStream bo = new java.io.ByteArrayOutputStream();
                            byte[] buf = new byte[8192];
                            int n;
                            while ((n = zin.read(buf)) > 0) bo.write(buf, 0, n);
                            java.util.regex.Matcher m = java.util.regex.Pattern.compile("\"libraryName\"\\s*:\\s*\"([^\"]+)\"")
                                    .matcher(bo.toString("UTF-8"));
                            if (m.find()) wanted = m.group(1);
                        } else if (base.endsWith(".so")) {
                            copy(zin, new File(dir, base));
                            if (soEntry == null) soEntry = base;
                        }
                    }
                }
                libName = wanted != null && new File(dir, wanted).exists() ? wanted : soEntry;
            } else {
                libName = picked.endsWith(".so") ? picked : picked + ".so";
                try (InputStream in = getContentResolver().openInputStream(uri)) {
                    if (in == null) throw new java.io.IOException("Cannot open selected file");
                    copy(in, new File(dir, libName));
                }
            }
            if (libName == null) throw new java.io.IOException(t("No hay ningun .so dentro", "No .so file inside"));
            try (FileWriter w = new FileWriter(new File(dir, "active.txt"))) {
                w.write(libName + "\n");
            }
            showDriver();
            updateReadiness();
            tell(t("Driver importado", "Driver imported"),
                    Lang.f("%s\n\nCierra la app por completo y ábrela de nuevo.",
                            "%s\n\nClose the app completely and start it again.", libName));
        } catch (Exception e) {
            tell(t("No se pudo importar el driver", "Driver import failed"), String.valueOf(e.getMessage()));
        }
    }

    private static void appendCappedFile(StringBuilder sb, String title, File f, int maxHeadLines, int maxTailLines) {
        if (!f.exists() || !f.isFile()) return;
        sb.append("\n=== ").append(title)
                .append(" (").append(f.length()).append(" bytes, modified ")
                .append(new java.util.Date(f.lastModified())).append(") ===\n");
        try (BufferedReader br = new BufferedReader(new FileReader(f))) {
            java.util.ArrayList<String> head = new java.util.ArrayList<>(Math.min(maxHeadLines, 512));
            java.util.ArrayDeque<String> tail = new java.util.ArrayDeque<>(Math.min(maxTailLines, 2048));
            int total = 0;
            String line;
            while ((line = br.readLine()) != null) {
                total++;
                if (head.size() < maxHeadLines) {
                    head.add(line);
                } else if (maxTailLines > 0) {
                    if (tail.size() == maxTailLines) tail.removeFirst();
                    tail.addLast(line);
                }
            }
            for (String s : head) sb.append(s).append("\n");
            int skipped = total - head.size() - tail.size();
            if (skipped > 0) {
                sb.append("... [omitted ").append(skipped).append(" middle lines] ...\n");
            }
            for (String s : tail) sb.append(s).append("\n");
        } catch (Exception e) {
            sb.append("read error: ").append(e.getMessage()).append("\n");
        }
    }

    private static boolean exporting;

    void exportLogs() {
        exportLogs(this, options, null);
    }

    static void exportGameLogs(Activity host, Map<String, String> saved) {
        // The pause menu hides startup-only options. Include those, but never dump arbitrary config keys.
        List<Option> all = new ArrayList<>();
        initOptions(all);
        exportLogs(host, all, saved);
    }

    private static void exportLogs(Activity host, List<Option> options, Map<String, String> saved) {
        if (exporting) return;
        exporting = true;
        StringBuilder settings = new StringBuilder();
        for (Option o : options) {
            String val = (o.pick >= 0 && o.pick < o.values.length) ? o.values[o.pick] : "?";
            if (saved != null) val = saved.getOrDefault(o.key, val);
            settings.append(o.key).append("=").append(val).append("\n");
        }
        LocalDiagnostics.worker.execute(() -> writeReport(host, settings));
    }

    private static void writeReport(Activity host, StringBuilder settings) {
        try {
            File dl = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS);
            if (!dl.exists()) dl.mkdirs();
            File out = new File(dl, "p5r-log.txt");
            StringBuilder sb = new StringBuilder();
            sb.append("=== Persona 5 Royal Recomp Log Export ===\n");
            try {
                android.content.pm.PackageInfo pi = host.getPackageManager().getPackageInfo(host.getPackageName(), 0);
                long vc = Build.VERSION.SDK_INT >= 28 ? pi.getLongVersionCode() : pi.versionCode;
                sb.append("App: ").append(pi.versionName).append(" (versionCode ").append(vc).append(")\n");
            } catch (Exception ignored) {}
            LocalDiagnostics.append(host, sb);
            String soc = Build.HARDWARE + " / " + Build.BOARD;
            if (Build.VERSION.SDK_INT >= 31 && Build.SOC_MODEL != null && !Build.SOC_MODEL.isEmpty()) {
                soc = Build.SOC_MODEL + " (" + soc + ")";
            }
            sb.append("Device: ").append(Build.MANUFACTURER).append(" ").append(Build.MODEL).append("\n");
            sb.append("SoC / Board: ").append(soc).append("\n");
            sb.append("Android: ").append(Build.VERSION.RELEASE).append(" (API ").append(Build.VERSION.SDK_INT).append(")\n");
            try {
                android.app.ActivityManager am = (android.app.ActivityManager) host.getSystemService(Context.ACTIVITY_SERVICE);
                if (am != null) {
                    android.app.ActivityManager.MemoryInfo mi = new android.app.ActivityManager.MemoryInfo();
                    am.getMemoryInfo(mi);
                    sb.append("Memory: ").append(mi.availMem / (1024L * 1024L)).append(" MB free / ")
                            .append(mi.totalMem / (1024L * 1024L)).append(" MB total\n");
                }
            } catch (Exception ignored) {}
            String drv = activeDriver(host);
            String drvStatus = driverStatus(host);
            sb.append("GPU Driver: ").append(drv.isEmpty() ? "System driver" : drv)
                    .append(" (").append(drvStatus.isEmpty() ? "not opened yet" : drvStatus).append(")").append("\n");
            sb.append("Date: ").append(new java.util.Date().toString()).append("\n");

            sb.append("\n=== Settings at export ===\n").append(settings);
            appendCappedFile(sb, "Java main", new File(host.getNoBackupFilesDir(), "java-main.txt"), 150, 0);
            appendCappedFile(sb, "Java import", new File(host.getNoBackupFilesDir(), "java-import.txt"), 150, 0);

            sb.append("\n=== Mods ===\n");
            File modsDir = new File(dataDir(), "mods");
            File[] modEntries = modsDir.isDirectory() ? modsDir.listFiles() : null;
            if (modEntries != null && modEntries.length > 0) {
                java.util.Arrays.sort(modEntries);
                for (File m : modEntries) {
                    sb.append("- ").append(m.getName()).append(m.isDirectory() ? "/" : "").append("\n");
                }
            } else {
                sb.append("(none)\n");
            }

            appendCappedFile(sb, "GPU capabilities (last recorded launch)", new File(dataDir(), "gpu-capabilities.txt"), 48, 0);
            appendCappedFile(sb, "nx_crash.log", new File(dataDir(), "nx_crash.log"), 300, 300);
            appendCappedFile(sb, "nx.log", new File(dataDir(), "nx.log"), 120, 500);
            appendCappedFile(sb, "nx.log.prev", new File(dataDir(), "nx.log.prev"), 80, 300);

            sb.append("\n=== logcat (filtered, last 400 lines) ===\n");
            try {
                Process p = Runtime.getRuntime().exec(new String[] {
                        "logcat", "-d", "-t", "400", "-s",
                        "p5r:V", "AndroidRuntime:E", "DEBUG:V", "libc:F", "vulkan:W", "*:E"
                });
                try (BufferedReader br = new BufferedReader(new java.io.InputStreamReader(p.getInputStream()))) {
                    String line;
                    while ((line = br.readLine()) != null) sb.append(line).append("\n");
                }
            } catch (Exception e) {
                sb.append("logcat capture error: ").append(e.getMessage()).append("\n");
            }

            try (FileWriter fw = new FileWriter(out)) {
                fw.write(LocalDiagnostics.redact(sb.toString()));
            }

            host.runOnUiThread(() -> {
                exporting = false;
                if (host.isFinishing() || host.isDestroyed()) return;
                boolean zh = Lang.current().startsWith("zh");
                P5Views.showMessageDialog(host, zh ? "诊断报告已保存" : "Report saved",
                        "Download/p5r-log.txt" + (zh ? "\n仅保存在本机，分享前请检查内容。" : "\nLocal only. Review before sharing."),
                        zh ? "完成" : "Done", null, zh ? "分享" : "Share", () -> shareReport(host, out), null);
            });
        } catch (Exception e) {
            host.runOnUiThread(() -> {
                exporting = false;
                if (!host.isFinishing() && !host.isDestroyed()) P5Views.showMessageDialog(host, Lang.t("Error de exportación","Export failed"), String.valueOf(e.getMessage()), "OK", null, null, null, null);
            });
        }
    }

    private static void shareReport(Activity host, File out) {
        try {
            Uri logUri = Uri.parse("content://" + host.getPackageName() + ".logprovider" + out.getAbsolutePath());
            Intent share = new Intent(Intent.ACTION_SEND);
            share.setType("text/plain");
            share.putExtra(Intent.EXTRA_STREAM, logUri);
            share.putExtra(Intent.EXTRA_SUBJECT, "Persona 5 Royal Debug Log");
            share.setClipData(ClipData.newRawUri("Log", logUri));
            share.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            host.startActivity(Intent.createChooser(share, Lang.t("Compartir archivo de registros", "Share log file")));
        } catch (Exception e) {
            P5Views.showMessageDialog(host, Lang.t("Error al compartir","Share failed"), String.valueOf(e.getMessage()), "OK", null, null, null, null);
        }
    }

    static void applySharpening(Map<String,String> config) {
        final String sharpMode = config.get("SHARPEN_MODE");
        config.put("NX_FSR", "fsr".equals(sharpMode) ? "1" : "0");
        config.put("NX_CAS", "cas".equals(sharpMode) ? "1" : "0");
        final String sharpStr = config.get("SHARPEN_STRENGTH");
        if ("subtle".equals(sharpStr)) {
            config.put("NX_CAS_STRENGTH", "0.42");
            config.put("NX_FSR_SHARP", "0.60");
        } else if ("strong".equals(sharpStr)) {
            config.put("NX_CAS_STRENGTH", "1.00");
            config.put("NX_FSR_SHARP", "0.00");
        } else {
            config.put("NX_CAS_STRENGTH", "0.72");
            config.put("NX_FSR_SHARP", "0.25");
        }
    }
}
