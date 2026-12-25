package org.splitsecond.port;

import java.io.File;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import org.splitsecond.port.launcher.TextureBackend;

/** The launcher's texture card (port.json "textures.backend") over the port's converter (android/texconv,
 *  libsstexconv.so). The game does not need it: the renderer converts DXT to ASTC while a track loads. The
 *  converter does the same in advance for the DXT4 and DXT5 textures, with a search that is too slow for loading
 *  and keeps their transparency more exact, and writes port_textures/textures.sstc under the launcher's cache
 *  root; the renderer looks there first (android/host/d3d9_astc.inc). The game's archives stay as they are,
 *  removing the conversion deletes that file, and a stopped conversion goes on where it was. */
public final class SplitSecondTextureBackend implements TextureBackend {
    private static final List<String> FORMATS = Arrays.asList("DXT4", "DXT5");
    /** The DXT4 and DXT5 textures of the game's archives and their size, counted once on the PC version. */
    private static final long TEXTURES = 3386, BYTES = 464L << 20;

    private static native long[] nativeScan(String game, String cache, String index, int archiveFd);
    private static native int nativeConvert(String game, String cache, String index, int archiveFd, int threads);
    private static native int nativeRemove(String cache);
    private static native void nativeCancel();
    private static native long[] nativeProgress();
    private static native String nativeMessage();

    private static Boolean loaded;
    private static final Object operation = new Object();
    private volatile String message = "";
    private volatile long needed;
    private volatile boolean running;

    /** GameActivity asks this; the port never had a build with the game's files inside. */
    public static boolean isEmbedded() { return false; }

    private static synchronized boolean available() {
        if (loaded == null) {
            try {
                System.loadLibrary("sstexconv");
                loaded = true;
            } catch (Throwable e) {
                android.util.Log.w("SplitSecond", "texture converter: " + e);
                loaded = false;
            }
        }
        return loaded;
    }

    private static String path(File file) { return file == null ? null : file.getAbsolutePath(); }

    @Override public boolean canEncode(int format) { return format == ASTC; }
    @Override public boolean selective() { return true; }

    @Override public Scan scan(File game) { return scan(game, game, null, -1); }

    @Override public Scan scan(File game, File cache, File index, int archiveFd) {
        Scan scan = new Scan();
        if (!available()) {
            scan.failure = "libsstexconv.so";
            return scan;
        }
        synchronized (operation) {
            long[] v = nativeScan(path(game), path(cache), path(index), archiveFd);
            if (v == null) {
                scan.failure = nativeMessage();
                return scan;
            }
            scan.textures = TEXTURES;
            scan.bytes = BYTES;
            scan.estimated = true;
            scan.storage = v[0];
            if (v[1] > 0 || v[3] != 0) {
                scan.converted = ASTC;
                scan.convertedTextures = v[1];
                scan.convertedBytes = v[2];
                /* A stopped conversion covers no format completely: the launcher offers to go on. */
                scan.convertedFormats = v[3] != 0 ? FORMATS : Collections.emptyList();
            }
        }
        return scan;
    }

    @Override public int convert(File game, int format, int threads) { return convert(game, game, format, threads, null, -1); }

    @Override public int convert(File game, File cache, int format, int threads, File index, int archiveFd) {
        if (format != ASTC) {
            message = "Unknown texture format";
            return 1;
        }
        return run(() -> nativeConvert(path(game), path(cache), path(index), archiveFd, Math.max(1, threads)));
    }

    @Override public int undo(File game) { return undo(game, game); }
    @Override public int undo(File game, File cache) { return run(() -> nativeRemove(path(cache))); }

    private interface Operation { int run(); }

    private int run(Operation what) {
        message = "";
        needed = 0;
        if (!available()) {
            message = "libsstexconv.so";
            return 1;
        }
        synchronized (operation) {
            running = true;
            try {
                int result = what.run();
                if (result == 0) return 0;
                if (result > 0) return 2;          /* stopped by cancel() */
                message = nativeMessage();
                needed = nativeProgress()[3];
                return 1;
            } finally {
                running = false;
            }
        }
    }

    @Override public void cancel() { if (available()) nativeCancel(); }
    @Override public long neededStorage() { return needed; }
    @Override public boolean keepsPartial() { return true; }

    @Override public long[] progress() {
        if (!running || !available()) return null;
        long[] p = nativeProgress();
        return new long[] {0, 0, p[0], p[1]};
    }

    @Override public String message() { return message; }
}
