package io.github.p5rrecomp;

import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.Context;
import android.util.AtomicFile;
import android.os.Build;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Date;
import java.util.Map;
import java.util.concurrent.Executor;
import java.util.concurrent.Executors;

/** No polling. Each process tags its launch, the launcher checks history on return. */
final class LocalDiagnostics {
    static final Executor worker = Executors.newSingleThreadExecutor();
    private static String build;
    private static volatile String stage = "";
    private static boolean hooked;

    static synchronized String build(Context c) {
        if (build == null) {
            try (BufferedReader r = new BufferedReader(new InputStreamReader(c.getAssets().open("p5r-build.txt")))) {
                build = r.readLine();
            } catch (IOException ignored) { build = "unmarked"; }
        }
        return build;
    }

    static void enter(Context c, String phase) {
        Context app = c.getApplicationContext();
        if (!hooked) {
            Thread.UncaughtExceptionHandler previous = Thread.getDefaultUncaughtExceptionHandler();
            if (previous != null) {
                File file = new File(app.getNoBackupFilesDir(), "java-" + ("import".equals(phase) ? "import" : "main") + ".txt");
                Thread.setDefaultUncaughtExceptionHandler((thread, error) -> {
                    try (PrintWriter out = new PrintWriter(file)) {
                        out.println(System.currentTimeMillis());
                        out.println(stage + " pid=" + android.os.Process.myPid());
                        Throwable cause = error;
                        for (int j=0; j<5 && cause!=null; j++, cause=cause.getCause()) {
                            out.println(cause.getClass().getName());
                            StackTraceElement[] frames = cause.getStackTrace();
                            for (int i=0; i<Math.min(32,frames.length); i++) out.println("  at " + frames[i]);
                        }
                    } catch (Throwable ignored) {
                    } finally { previous.uncaughtException(thread, error); }
                });
                hooked = true;
            }
        }
        String tag = "P5RP " + build(app) + " " + phase;
        if ("game".equals(phase)) {
            Map<String,String> cfg = Launcher.readConfig(new File(Launcher.dataDir(),"config.txt"));
            tag += " res=" + cfg.get("RESOLUTION") + " fps=" + cfg.get("NX_FPS_CAP");
        }
        if (tag.equals(stage)) return;
        stage = tag;
        if (Build.VERSION.SDK_INT >= 30) {
            try { Api30.mark(app, tag); } catch (RuntimeException ignored) {}
        }
    }

    private static final class History {
        final StringBuilder lines = new StringBuilder();
        long event;
        String notice;
        String summary = "none";
        int reason;
    }

    private static final class Api30 {
        static void mark(Context c, String tag) {
            byte[] bytes = tag.getBytes(StandardCharsets.UTF_8);
            if (bytes.length <= 128) c.getSystemService(ActivityManager.class).setProcessStateSummary(bytes);
        }

        static void collect(Context c, History h, long installed) {
            String pkg = c.getPackageName();
            for (ApplicationExitInfo x : c.getSystemService(ActivityManager.class)
                    .getHistoricalProcessExitReasons(pkg, 0, 12)) {
                String process = x.getProcessName();
                if (!pkg.equals(process) && !(pkg+":import").equals(process)) continue;
                byte[] bytes = x.getProcessStateSummary();
                String state = bytes == null ? "" : new String(bytes, StandardCharsets.UTF_8);
                if (!state.startsWith("P5RP ")) state = "unmarked";
                int reason=x.getReason(), status=x.getStatus();
                String label=ExitReasons.label(reason,status);
                h.lines.append(new Date(x.getTimestamp())).append(" pid=").append(x.getPid())
                        .append(" ").append(process).append(" ").append(label)
                        .append(" reason=").append(reason).append(" status=").append(status)
                        .append(" importance=").append(x.getImportance())
                        .append(" PSS_KiB=").append(x.getPss()).append(" RSS_KiB=").append(x.getRss())
                        .append(" state=").append(state).append('\n');
                if (x.getTimestamp() >= installed && x.getTimestamp() > h.event && ExitReasons.abnormal(reason,status)) {
                    h.event=x.getTimestamp();
                    String phase = state.contains(" game ") ? "游戏运行 / Game" :
                            state.endsWith(" import") ? "准备游戏 / Import" :
                            state.endsWith(" launcher") ? "启动器 / Launcher" : process;
                    h.notice=label + "\n" + phase;
                    String where = state.contains(" game ") ? "game" : state.endsWith(" import") ? "import" :
                            state.endsWith(" launcher") ? "launcher" : "unknown";
                    h.reason = reason;
                    h.summary = where + " / " + label + " (" + reason + "," + status + ")";
                }
            }
        }
    }

    private static History history(Context c) {
        History h = new History();
        try {
            long installed=c.getPackageManager().getPackageInfo(c.getPackageName(),0).lastUpdateTime;
            if (Build.VERSION.SDK_INT >= 30) {
                try { Api30.collect(c,h,installed); }
                catch (RuntimeException e) { h.lines.append("Exit history unavailable\n"); }
            } else h.lines.append("Android 10: system exit history unavailable\n");
            if (h.event == 0) {
                for (File f : new File[]{new File(c.getNoBackupFilesDir(),"java-main.txt"),
                        new File(c.getNoBackupFilesDir(),"java-import.txt"),new File(Launcher.dataDir(),"nx_crash.log")}) {
                    if (!f.isFile() || f.lastModified()<installed || f.lastModified()<=h.event || f.length()==0) continue;
                    try (BufferedReader in=new BufferedReader(new FileReader(f))) {
                        String line=in.readLine();
                        if (line==null || (f.getName().equals("nx_crash.log") && !line.contains("CRASH: signal"))) continue;
                        h.event=f.lastModified();
                        h.notice=f.getName()+" / "+line;
                        h.summary = f.getName().equals("nx_crash.log") ? AnonymousReport.signal(line) :
                                (f.getName().equals("java-import.txt") ? "import" : "main") + " / Java crash";
                    } catch (IOException ignored) {}
                }
            }
        } catch (Exception ignored) { h.lines.append("Diagnosis unavailable\n"); }
        return h;
    }

    // One acknowledgement per installation. Keep reports out of Android Auto Backup.
    private static AtomicFile record(Context c) {
        return new AtomicFile(new File(c.getNoBackupFilesDir(), "last-exit.txt"));
    }

    private static volatile long acknowledged;
    private static volatile String last = "none";
    private static void loadRecord(Context c) {
        if (acknowledged != 0) return;
        try (DataInputStream in = new DataInputStream(record(c).openRead())) {
            long time = in.readLong();
            last = in.readUTF();
            acknowledged = time;
        } catch (IOException ignored) {}
    }

    private static void remember(Context c, long time, String notice) {
        AtomicFile file = record(c);
        FileOutputStream stream = null;
        try {
            stream = file.startWrite();
            DataOutputStream out = new DataOutputStream(stream);
            out.writeLong(time);
            out.writeUTF(notice);
            file.finishWrite(stream);
        } catch (IOException e) { file.failWrite(stream); }
    }

    static void check(Launcher host) {
        worker.execute(() -> {
            History h=history(host);
            loadRecord(host);
            if (h.notice==null || h.event<=acknowledged) return;
            host.runOnUiThread(() -> {
                if (host.isFinishing() || host.isDestroyed() || !host.hasWindowFocus()
                        || h.event<=acknowledged) return;
                final String notice = new Date(h.event)+" "+h.notice;
                last = notice;
                acknowledged = h.event;
                worker.execute(() -> remember(host, h.event, notice));
                boolean zh=Lang.current().startsWith("zh");
                P5Views.showMessageDialog(host,zh?"检测到异常退出":"Unexpected exit",
                        new Date(h.event)+"\n"+h.notice+(zh?"\n报告只保存在本机。":"\nReports stay on this device."),
                        zh?"匿名预览":"Preview",() -> preview(host),zh?"完整日志":"Full log",host::exportLogs,zh?"关闭":"Close");
            });
        });
    }

    private static String crashDetail(Context c, History h, long installed) {
        if (h.event == 0 || (h.reason != 0 && h.reason != 2 && h.reason != 4 && h.reason != 5)) return "";
        File best = null;
        long gap = 10001;
        for (File f : new File[]{new File(c.getNoBackupFilesDir(), "java-main.txt"),
                new File(c.getNoBackupFilesDir(), "java-import.txt"), new File(Launcher.dataDir(), "nx_crash.log")}) {
            boolean nativeLog = f.getName().equals("nx_crash.log");
            if ((h.reason == 4 && nativeLog) || (h.reason == 5 && !nativeLog)) continue;
            long time = f.lastModified(), delta = Math.abs(h.event - time);
            if (time >= installed && delta < gap) {
                gap = delta;
                best = f;
            }
        }
        if (best == null) return "";
        try (Reader r = new FileReader(best)) {
            char[] prefix = new char[8192];
            int n = r.read(prefix);
            if (n > 0) return AnonymousReport.detail(new String(prefix, 0, n), best.getName().equals("nx_crash.log"));
        } catch (IOException ignored) {}
        return "";
    }

    static void preview(Launcher host) {
        worker.execute(() -> {
            History h = history(host);
            boolean chinese = Lang.current().startsWith("zh");
            String gpu = chinese ? "本版暂无记录" : "unavailable";
            String summary = h.event == 0 && chinese ? "本版未检测到异常退出" : h.summary;
            try {
                long installed = host.getPackageManager().getPackageInfo(host.getPackageName(), 0).lastUpdateTime;
                summary += crashDetail(host, h, installed);
                File file = new File(Launcher.dataDir(), "gpu-capabilities.txt");
                if (file.isFile() && file.lastModified() >= installed) {
                    try (BufferedReader r = new BufferedReader(new FileReader(file))) {
                        r.readLine();
                        gpu = AnonymousReport.gpu(r.readLine());
                    }
                }
            } catch (Exception ignored) {}
            String report = AnonymousReport.format(Build.MODEL, Build.VERSION.SDK_INT, build(host), gpu,
                    summary);
            host.runOnUiThread(() -> {
                if (host.isFinishing() || host.isDestroyed()) return;
                boolean zh = Lang.current().startsWith("zh");
                String title = zh ? "匿名崩溃报告" : "Anonymous crash report";
                String note = zh ? "仅分享下方文字。未收集账号、文件路径或完整日志。请另附出错前的操作。"
                        : "Only the text below is shared. No account, paths or raw logs. Please describe the steps separately.";
                P5Views.showMessageDialog(host, title, note + "\n\n" + report, zh ? "选择分享方式" : "Share via…", () -> {
                    android.content.Intent send = new android.content.Intent(android.content.Intent.ACTION_SEND)
                            .setType("text/plain").putExtra(android.content.Intent.EXTRA_TEXT, report);
                    host.startActivity(android.content.Intent.createChooser(send, title));
                }, null, null, zh ? "取消" : "Cancel");
            });
        });
    }

    static String redact(String text) {
        return text.replaceAll("(?im)^.*(?:prod[.]keys|title[.]keys|master_key_|header_key|content://|[.]nsp\\b|[.]xci\\b).*$","[private source omitted]")
                .replaceAll("(?i)/storage/emulated/[0-9]+/[^\\r\\n]*|/sdcard/[^\\r\\n]*", "[storage path omitted]");
    }

    static void append(Context c, StringBuilder out) {
        loadRecord(c);
        android.content.SharedPreferences touch = c.getSharedPreferences("touch-report",Context.MODE_PRIVATE);
        out.append("Touch snapshot: ").append(build(c).equals(touch.getString("build",""))
                ? touch.getString("snapshot","missing") : "not captured for this build").append('\n');
        if (build(c).equals(touch.getString("testBuild","")) && build(c).equals(touch.getString("normalBuild",""))) {
            out.append("Normal controls: ").append(touch.getString("normal","")).append('\n');
            out.append("Test controls: ").append(touch.getString("test","")).append('\n');
        }
        out.append("Package: ").append(c.getPackageName()).append("\nBuild: ").append(build(c)).append('\n');
        try (InputStream in = new FileInputStream(c.getApplicationInfo().sourceDir)) {
            MessageDigest hash=MessageDigest.getInstance("SHA-256");
            byte[] buf=new byte[65536];
            for (int n;(n=in.read(buf))!=-1;) hash.update(buf,0,n);
            out.append("APK SHA-256: ");
            for (byte b:hash.digest()) out.append(String.format(java.util.Locale.ROOT,"%02x",b & 255));
            out.append('\n');
        } catch (Exception e) { out.append("APK digest unavailable\n"); }
        out.append("Page bytes: ").append(android.system.Os.sysconf(android.system.OsConstants._SC_PAGESIZE))
                .append("\n=== Historical process exits (PSS/RSS last sampled, 0 = unavailable) ===\n")
                .append(history(c).lines).append("Last acknowledged abnormal exit: ")
                .append(last).append('\n');
        try {
            out.append("\n=== Managed CPK priority at export ===\n");
            for (PatchMods.Mod m:new PatchMods(Launcher.dataDir()).list)
                out.append(m.on?"ON ":"OFF ").append(m.name.replace('\n',' ')).append(" conflicts=")
                        .append(m.lost).append(" overridden\n");
        } catch (IOException | RuntimeException e) { out.append("Mod index unavailable\n"); }
    }
}
