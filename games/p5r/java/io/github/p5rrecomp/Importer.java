package io.github.p5rrecomp;

/** The import on the phone (games/p5r/import/p5r_import_jni.cpp): only translation needs the separate import process. */
final class Importer {
    static {
        System.loadLibrary("p5rimport");
    }

    // Metadata only. Never start the shader translator in the launcher process.
    static native String identify(int fd, String name, String keys, String titleKeys);

    /** Blocking: 0 when the shaders are ready in dataDir/spirv, else see error(). */
    static native int run(int nspFd, String nspName, String keysPath, String titleKeysPath, String dataDir, String workDir,
                          int jobs);

    /** {phase, done, total, hasOldCache}: 1 opening the game, 2 extracting the shaders, 3 translating them, 4 cleaning cache, 5 done, 6 cleaning temp files. */
    static native int[] progress();

    static native String error();

    private Importer() {}
}
