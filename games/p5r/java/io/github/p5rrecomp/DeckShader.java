package io.github.p5rrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.opengl.GLES30;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

final class DeckShader implements AutoCloseable {
    private static final String TAG = "P5RDeck";
    private static final int ATLAS_BYTES = 8192;
    private static final int MAX_RADIUS = 192;
    private final Context context;
    private EGLDisplay display = EGL14.EGL_NO_DISPLAY;
    private EGLContext contextEgl = EGL14.EGL_NO_CONTEXT;
    private EGLSurface surface = EGL14.EGL_NO_SURFACE;
    private int program;
    private int texture, loadedPage = -1;
    private int uSize, uRadius, uId, uAlpha;
    private boolean closed;

    DeckShader(Context context) { this.context = context.getApplicationContext(); }

    Bitmap render(TouchDeck.Key key, int radius, int globalOpacity, int rim) {
        if (closed) return null;
        int rr = Math.max(1, Math.min(MAX_RADIUS, radius));
        boolean stick = key.source < 4 && key.code == 14;
        int slot = 0, page = key.source;
        if (key.source == 4) {
            String label = key.label();
            int screen = indexOf(PadStyle.SCREEN_KEYS, label);
            if (screen >= 0) slot = screen;
            else {
                int extra = extraIndex(label);
                if (extra < 0) return fail("No keyboard atlas slot for " + label);
                page = 5 + extra / 21;
                int tile = extra % 21;
                slot = tile < 9 ? tile : tile + 1;
            }
        } else if (!stick) {
            slot = key.code > 14 ? key.code - 1 : key.code;
        }
        int id = stick ? 0 : 1024 + Math.min(4,page) * 64 + slot;
        float alpha = stick ? .08f * key.alpha / 100f * Math.max(10, Math.min(100, globalOpacity)) / 85f
                : .2f * Math.max(10, Math.min(100, globalOpacity)) / 85f * key.alpha / 100f;
        int width = rr * (key.source == 4 && key.label().equals("Space") ? 5 : 2);
        width += 2 * rim;
        int height = (rr + rim) * 2;
        try {
            ensureGl();
            EGLDisplay oldDisplay = EGL14.eglGetCurrentDisplay();
            EGLContext oldContext = EGL14.eglGetCurrentContext();
            EGLSurface oldDraw = EGL14.eglGetCurrentSurface(EGL14.EGL_DRAW);
            EGLSurface oldRead = EGL14.eglGetCurrentSurface(EGL14.EGL_READ);
            try {
                if (!EGL14.eglMakeCurrent(display, surface, surface, contextEgl))
                    return fail("eglMakeCurrent failed: 0x" + Integer.toHexString(EGL14.eglGetError()));
                if (loadedPage != page) {
                    byte[] atlas = readAtlas(page);
                    ByteBuffer upload = ByteBuffer.allocateDirect(ATLAS_BYTES * 2);
                    for (byte value : atlas) {
                        upload.put((byte)((value & 15) * 17));
                        upload.put((byte)(((value & 255) >>> 4) * 17));
                    }
                    upload.position(0);
                    GLES30.glBindTexture(GLES30.GL_TEXTURE_2D, texture);
                    GLES30.glTexImage2D(GLES30.GL_TEXTURE_2D,0,GLES30.GL_R8,128,128,0,GLES30.GL_RED,GLES30.GL_UNSIGNED_BYTE,upload);
                    loadedPage = page;
                }
                GLES30.glUseProgram(program);
                GLES30.glUniform2f(uSize, width, height);
                GLES30.glUniform1f(uRadius, rr);
                GLES30.glUniform1f(uId, id);
                GLES30.glUniform1f(uAlpha, alpha);
                GLES30.glViewport(0, 0, width, height);
                GLES30.glDisable(GLES30.GL_BLEND);
                GLES30.glDisable(GLES30.GL_DITHER);
                GLES30.glClearColor(0, 0, 0, 0);
                GLES30.glClear(GLES30.GL_COLOR_BUFFER_BIT);
                GLES30.glDrawArrays(GLES30.GL_TRIANGLES, 0, 3);
                GLES30.glPixelStorei(GLES30.GL_PACK_ALIGNMENT, 1);
                ByteBuffer pixels = ByteBuffer.allocateDirect(width * height * 4).order(ByteOrder.nativeOrder());
                GLES30.glReadPixels(0, 0, width, height, GLES30.GL_RGBA, GLES30.GL_UNSIGNED_BYTE, pixels);
                Bitmap bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
                pixels.position(0);
                bitmap.copyPixelsFromBuffer(pixels);
                int error = GLES30.glGetError();
                if (error != GLES30.GL_NO_ERROR) {
                    bitmap.recycle();
                    return fail("GLES render failed: 0x" + Integer.toHexString(error));
                }
                return bitmap;
            } finally {
                if (oldDisplay == EGL14.EGL_NO_DISPLAY || oldContext == EGL14.EGL_NO_CONTEXT) {
                    EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
                } else {
                    EGL14.eglMakeCurrent(oldDisplay, oldDraw, oldRead, oldContext);
                }
            }
        } catch (Throwable e) {
            Log.e(TAG, "GPU control preview failed", e);
            return null;
        }
    }

    private byte[] readAtlas(int page) throws Exception {
        String asset = page >= 5 ? "controls/keyboard-extra.bin" :
                page == 4 ? "controls/keyboard.bin" : "controls/" + PadStyle.VALUES[page] + ".bin";
        try (ZipFile apk = new ZipFile(context.getPackageCodePath())) {
            ZipEntry item = apk.getEntry("assets/" + asset);
            int offset = page >= 5 ? (page - 5) * ATLAS_BYTES : 0;
            int expected = page >= 5 ? 4 * ATLAS_BYTES : ATLAS_BYTES;
            if (item == null || item.getSize() != expected) throw new java.io.IOException("Invalid asset " + asset);
            byte[] data = new byte[expected];
            try (DataInputStream in = new DataInputStream(apk.getInputStream(item))) { in.readFully(data); }
            byte[] atlas = new byte[ATLAS_BYTES];
            System.arraycopy(data, offset, atlas, 0, ATLAS_BYTES);
            return atlas;
        }
    }

    private void ensureGl() throws Exception {
        if (program != 0) return;
        display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
        int[] version = new int[2];
        if (display == EGL14.EGL_NO_DISPLAY || !EGL14.eglInitialize(display, version, 0, version, 1))
            throw new java.io.IOException("EGL initialize failed");
        int[] attrs = {EGL14.EGL_RED_SIZE,8,EGL14.EGL_GREEN_SIZE,8,EGL14.EGL_BLUE_SIZE,8,EGL14.EGL_ALPHA_SIZE,8,
                EGL14.EGL_SURFACE_TYPE,EGL14.EGL_PBUFFER_BIT,EGL14.EGL_RENDERABLE_TYPE,0x40,EGL14.EGL_NONE};
        EGLConfig[] configs = new EGLConfig[1]; int[] count = new int[1];
        if (!EGL14.eglChooseConfig(display, attrs, 0, configs, 0, 1, count, 0) || count[0] == 0)
            throw new java.io.IOException("No RGBA8 ES3 EGL config");
        int[] ctxAttrs = {EGL14.EGL_CONTEXT_CLIENT_VERSION,3,EGL14.EGL_NONE};
        contextEgl = EGL14.eglCreateContext(display, configs[0], EGL14.EGL_NO_CONTEXT, ctxAttrs, 0);
        int[] surfaceAttrs = {EGL14.EGL_WIDTH,MAX_RADIUS*5,EGL14.EGL_HEIGHT,MAX_RADIUS*2+40,EGL14.EGL_NONE};
        surface = EGL14.eglCreatePbufferSurface(display, configs[0], surfaceAttrs, 0);
        if (contextEgl == EGL14.EGL_NO_CONTEXT || surface == EGL14.EGL_NO_SURFACE)
            throw new java.io.IOException("EGL pbuffer creation failed");
        EGLDisplay oldDisplay = EGL14.eglGetCurrentDisplay();
        EGLContext oldContext = EGL14.eglGetCurrentContext();
        EGLSurface oldDraw = EGL14.eglGetCurrentSurface(EGL14.EGL_DRAW);
        EGLSurface oldRead = EGL14.eglGetCurrentSurface(EGL14.EGL_READ);
        try {
            if (!EGL14.eglMakeCurrent(display, surface, surface, contextEgl)) throw new java.io.IOException("EGL make current failed");
            String overlay = new String(readAsset("controls/overlay.frag"), java.nio.charset.StandardCharsets.UTF_8);
            program = link(vertexSource(), fragmentSource(overlay));
            int[] ids = new int[1];
            GLES30.glGenTextures(1,ids,0);
            texture=ids[0];
            GLES30.glBindTexture(GLES30.GL_TEXTURE_2D,texture);
            GLES30.glTexParameteri(GLES30.GL_TEXTURE_2D,GLES30.GL_TEXTURE_MIN_FILTER,GLES30.GL_NEAREST);
            GLES30.glTexParameteri(GLES30.GL_TEXTURE_2D,GLES30.GL_TEXTURE_MAG_FILTER,GLES30.GL_NEAREST);
            uSize = GLES30.glGetUniformLocation(program, "uSize");
            uRadius = GLES30.glGetUniformLocation(program, "uRadius");
            uId = GLES30.glGetUniformLocation(program, "uId");
            uAlpha = GLES30.glGetUniformLocation(program, "uAlpha");
        } finally {
            if (oldDisplay == EGL14.EGL_NO_DISPLAY || oldContext == EGL14.EGL_NO_CONTEXT)
                EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
            else EGL14.eglMakeCurrent(oldDisplay, oldDraw, oldRead, oldContext);
        }
    }

    private byte[] readAsset(String name) throws Exception {
        try (ZipFile apk = new ZipFile(context.getPackageCodePath())) {
            ZipEntry item = apk.getEntry("assets/" + name);
            if (item == null) throw new java.io.IOException("Missing asset " + name);
            try (InputStream in = apk.getInputStream(item); ByteArrayOutputStream out = new ByteArrayOutputStream()) {
                byte[] chunk = new byte[4096]; int n;
                while ((n = in.read(chunk)) >= 0) out.write(chunk, 0, n);
                return out.toByteArray();
            }
        }
    }

    private int link(String vertex, String fragment) throws Exception {
        int vs = compile(GLES30.GL_VERTEX_SHADER, vertex), fs = compile(GLES30.GL_FRAGMENT_SHADER, fragment);
        int linked = GLES30.glCreateProgram();
        GLES30.glAttachShader(linked, vs); GLES30.glAttachShader(linked, fs); GLES30.glLinkProgram(linked);
        int[] ok = new int[1]; GLES30.glGetProgramiv(linked, GLES30.GL_LINK_STATUS, ok, 0);
        GLES30.glDeleteShader(vs); GLES30.glDeleteShader(fs);
        if (ok[0] == 0) throw new java.io.IOException("GL link: " + GLES30.glGetProgramInfoLog(linked));
        return linked;
    }

    private int compile(int type, String source) throws Exception {
        int shader = GLES30.glCreateShader(type); GLES30.glShaderSource(shader, source); GLES30.glCompileShader(shader);
        int[] ok = new int[1]; GLES30.glGetShaderiv(shader, GLES30.GL_COMPILE_STATUS, ok, 0);
        if (ok[0] == 0) throw new java.io.IOException("GL compile: " + GLES30.glGetShaderInfoLog(shader));
        return shader;
    }

    private static String vertexSource() {
        return "#version 300 es\nvoid main(){ vec2 p=gl_VertexID==0?vec2(-1.,-1.):gl_VertexID==1?vec2(3.,-1.):vec2(-1.,3.); gl_Position=vec4(p,0.,1.); }";
    }

    private static String fragmentSource(String source) throws Exception {
        int f = source.indexOf("// Keyboard atlas contains signed distances");
        int m = source.indexOf("void main()", f);
        int branch = source.indexOf("    if (id >= 1024.0)", m);
        int stick = source.indexOf("    float d = length(v);", branch);
        int end = source.lastIndexOf("\n}");
        if (f < 0 || m < 0 || branch < 0 || stick < 0 || end < stick) throw new java.io.IOException("Overlay shader sections missing");
        // Avoid dynamic uvec4 component selection on Adreno GLES. Each texel is one expanded 4-bit sample.
        String funcs = source.substring(f, m)
                .replace("uint bits = ov.icons[i >> 5u][(i >> 3u) & 3u];", "")
                .replace("float((bits >> (4u * (i & 7u))) & 15u) / 15.0", "texelFetch(atlas,ivec2(int(i&127u),int(i>>7u)),0).r");
        String keyBranch = source.substring(branch, stick).replace("return;", "frag=vec4(color.rgb,1.-color.a);return;");
        String stickBranch = source.substring(stick, end).replace("s.z + 0.005", "s.z + (uSize.y*.5-uRadius)/uRadius");
        return "#version 300 es\nprecision highp float;\nprecision highp int;\n"
                + "uniform highp sampler2D atlas;\n"
                + "uniform vec2 uSize; uniform float uRadius,uId,uAlpha; out vec4 frag;\n"
                + "float mul=1.0,add=0.0; void mix_to(float v,float t){mul*=1.0-t;add=add*(1.0-t)+v*t;}\n"
                + "float label(uint a,uint b,vec2 q){return 0.0;}\n" + funcs
                + "void main(){ vec4 s=vec4(0.,0.,1.,0.); float id=uId,a=uAlpha; "
                + "vec2 v=vec2(gl_FragCoord.x-uSize.x*.5,gl_FragCoord.y-uSize.y*.5)/uRadius; vec4 color;\n"
                + keyBranch + stickBranch + "frag=vec4(color.rgb,1.-color.a); }\n";
    }

    private static int indexOf(String[] values, String value) {
        for (int i=0;i<values.length;i++) if (values[i].equals(value)) return i;
        return -1;
    }

    private static int extraIndex(String label) {
        for (String screen : PadStyle.SCREEN_KEYS) if (screen.equals(label)) return -1;
        int n=0;
        for (String key : TouchDeck.KEYS) {
            boolean visible=false;
            for (String screen : PadStyle.SCREEN_KEYS) if (screen.equals(key)) { visible=true; break; }
            if (!visible) { if (key.equals(label)) return n; n++; }
        }
        return -1;
    }

    private Bitmap fail(String message) { Log.e(TAG, message); return null; }

    @Override public void close() {
        if (closed) return;
        closed = true;
        if (display != EGL14.EGL_NO_DISPLAY) {
            EGLDisplay oldDisplay = EGL14.eglGetCurrentDisplay(); EGLContext oldContext = EGL14.eglGetCurrentContext();
            EGLSurface oldDraw = EGL14.eglGetCurrentSurface(EGL14.EGL_DRAW), oldRead = EGL14.eglGetCurrentSurface(EGL14.EGL_READ);
            if (oldDisplay == display && oldContext == contextEgl)
                EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
            if (surface != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(display, surface);
            if (contextEgl != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(display, contextEgl);
            EGL14.eglTerminate(display);
            if (oldDisplay != EGL14.EGL_NO_DISPLAY && oldContext != EGL14.EGL_NO_CONTEXT && oldContext != contextEgl)
                EGL14.eglMakeCurrent(oldDisplay, oldDraw, oldRead, oldContext);
        }
    }
}
