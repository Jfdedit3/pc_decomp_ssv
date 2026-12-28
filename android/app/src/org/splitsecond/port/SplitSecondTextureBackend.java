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

    static File readCache(File game, File cache) {
        return !new File(cache, "port_textures/textures.sstc").isFile()
            && new File(game, "port_textures/textures.sstc").isFile() ? game : cache;
    }

    private static String cacheProblem(File game, File cache) {
        try {
            if (game == null || cache == null || cache.getCanonicalFile().toPath().startsWith(game.getCanonicalFile().toPath()))
                return "Texture caches must be outside the game folder, in user data.";
            return null;
        } catch (java.io.IOException error) { return "Cannot resolve the texture cache folder: " + error.getMessage(); }
    }

    @Override public boolean canEncode(int format) { return format == ASTC; }
    @Override public boolean selective() { return true; }

    @Override public Scan scan(File game) { return scan(game, game, null, -1); }

    @Override public Scan scan(File game, File cache, File index, int archiveFd) {
        Scan scan = new Scan();
        scan.failure = cacheProblem(game, cache);
        if (scan.failure != null) return scan;
        if (!available()) {
            scan.failure = "libsstexconv.so";
            return scan;
        }
        synchronized (operation) {
            long[] v = nativeScan(path(game), path(readCache(game, cache)), path(index), archiveFd);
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

    @Override public int convert(File game, int format, int threads) {
        message = "Choose a separate user-data cache for texture conversion."; return 1;
    }

    @Override public int convert(File game, File cache, int format, int threads, File index, int archiveFd) {
        message = cacheProblem(game, cache);
        if (message != null) return 1;
        if (!cache.isDirectory() && !cache.mkdirs()) { message = "Cannot create texture cache in user data."; return 1; }
        if (format != ASTC) {
            message = "Unknown texture format";
            return 1;
        }
        return run(() -> nativeConvert(path(game), path(cache), path(index), archiveFd, Math.max(1, threads)));
    }

    @Override public int undo(File game) {
        message = "Choose the user-data texture cache to remove converted textures."; return 1;
    }
    @Override public int undo(File game, File cache) {
        message = cacheProblem(game, cache);
        return message != null ? 1 : run(() -> {
            int result = nativeRemove(path(cache));
            if (result != 0) return result;
            return new File(game, "port_textures/textures.sstc").isFile() ? nativeRemove(path(game)) : 0;
        });
    }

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
