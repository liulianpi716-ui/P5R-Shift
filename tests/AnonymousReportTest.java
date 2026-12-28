package io.github.p5rrecomp;

public class AnonymousReportTest {
    private static void same(String expected, String actual) {
        if (!expected.equals(actual)) throw new AssertionError(actual);
    }

    public static void main(String[] args) {
        String signal = "CRASH: signal 11, fault address 0x123456789\n";
        same("native / signal 11", AnonymousReport.signal(signal));
        same("\nPC: main+1028dbc", AnonymousReport.detail(signal +
                "  in guest code at main+1028dbc, lr main+111111, sp 123456\n  x0 private", true));
        same("\npc: libp5r.so+0x1234\nlr: libc.so+0x45", AnonymousReport.detail(signal +
                "  host pc 0xaaaaaa (/data/user/0/private-account/libp5r.so+0x1234 foo+0x3)\n" +
                "  host lr 0xbbbbbb (/system/lib64/libc.so+0x45 ?+0)\n/sdcard/private.nsp", true));
        same("", AnonymousReport.detail(signal + "  host pc 0xaaa (/private/secret.so+0x77 ?+0)", true));
        same("\nJava: NullPointerException\n  Launcher.java:123", AnonymousReport.detail(
                "1234567890\nP5RP private pid=4\njava.lang.NullPointerException\n" +
                "  at io.github.p5rrecomp.Launcher.run(Launcher.java:123)\n" +
                "  at private.Account.name(Username.java:456)\ncontent://private/prod.keys", false));
        same("0x5143/0x7030002  Driver 0x80267062\nVulkan 1.1.128",
                AnonymousReport.gpu("GPU: secret vendor=0x5143 device=0x7030002 driver=0x80267062 Vulkan=1.1.128"));
        same("unknown", AnonymousReport.gpu("GPU: /sdcard/user/private.xci"));
        same("P5R-Shift / unknown\nAndroid API 35 / unknown\nGPU unknown\nExit: none",
                AnonymousReport.format("private\nfile", 35, "/data/secret", "unknown", "none"));
    }
}
