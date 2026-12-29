package port.launcher;

import android.content.Context;
import android.media.MediaScannerConnection;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.zip.CRC32;

/** Where a distribution's parts are and how they get there: case-insensitive checks of the files a
 *  part needs, discovery in a folder the player points at, a plan of what a ZIP archive holds, and
 *  the jobs that unpack, copy or move a part into place. Copies and unpacking stage at ".part";
 *  moves use a recoverable name so an interrupted rename never discards the player's source. */
final class Install {
    static final String PART = ".part", OLD = ".old", MOVE = ".move", MOVEADD = ".moveadd";

    private Install() { }

    /* ------------------------------------------------------------- paths */

    /** A path inside an archive relative to the part's root, '/' separated; "" for the root itself,
     *  null if it would leave the root. */
    static String relative(String name) {
        String path = name.replace('\\', '/');
        if (path.indexOf('\0') >= 0 || path.startsWith("/") || path.matches("^[A-Za-z]:.*")) return null;
        StringBuilder out = new StringBuilder();
        for (String part : path.split("/")) {
            if (part.isEmpty() || part.equals(".")) continue;
            if (part.equals("..")) return null;
            if (out.length() > 0) out.append('/');
            out.append(part);
        }
        return out.toString();
    }

    static boolean wanted(String path, List<Glob> needed) {
        if (needed.isEmpty()) return true;
        for (Glob g : needed) if (g.matches(path)) return true;
        return false;
    }

    /** root/path with every name matched ignoring case, as Windows games expect; null if absent. */
    static File child(File root, String path) {
        File at = root;
        for (String part : path.split("/")) {
            if (part.isEmpty()) continue;
            if (at == null) return null;
            File direct = new File(at, part);
            if (direct.exists()) { at = direct; continue; }
            File[] children = at.listFiles();
            at = null;
            if (children != null) for (File item : children) if (item.getName().equalsIgnoreCase(part)) { at = item; break; }
        }
        return at;
    }

    static List<String> missing(Spec.Part part, File folder) {
        List<String> result = new ArrayList<>();
        for (String path : part.required) {
            File found = folder != null ? child(folder, path) : null;
            boolean ok = found != null && (path.endsWith("/") ? found.isDirectory() : found.isFile() && found.canRead());
            if (!ok) result.add(path);
            else if (part.sizes.containsKey(path) && found.length() != part.sizes.get(path)) result.add(path + " (wrong size)");
            else if (!path.endsWith("/") && found.length() == 0) result.add(path + " (0 B)");
        }
        return result;
    }

    static boolean present(Spec.Part part, File folder) {
        return folder != null && folder.isDirectory() && missing(part, folder).isEmpty();
    }

    /** Only empty, missing content directories; existing content is never replaced. */
    static void createUserFolders(File root, java.util.Collection<String> paths) {
        for (String path : paths) try {
            String clean = relative(path);
            if (clean == null || clean.isEmpty() || !clean.equals(path)) throw new IOException("Invalid user folder: " + path);
            File boundary = root.getCanonicalFile(), target = boundary;
            for (String name : path.split("/")) {
                File existing = child(target, name);
                target = existing != null ? existing : new File(target, name);
                if (isLink(target) || !target.getCanonicalFile().toPath().startsWith(boundary.toPath()))
                    throw new IOException("User folder leaves the game: " + path);
            }
            if (!target.isDirectory() && !target.mkdirs() && !target.isDirectory())
                throw new IOException("Cannot create user folder: " + target);
        } catch (IOException | SecurityException failure) {
            Work.warn("cannot prepare user folder " + path, failure);
        }
    }

    /** Called by the launcher's startup worker, after choices and storage access are available. */
    static void ensureUserFolders(Context context, Spec spec) {
        for (Spec.Distribution d : spec.distributions) for (Spec.Part p : d.parts) {
            if (p.userFolders.isEmpty() || !mount(context, d, p).isEmpty() || ambiguous(context, spec, d, p)) continue;
            File root = folder(context, spec, d, p);
            if ((!Storage.own(context, root) && !Storage.allFiles(context)) || !present(p, root)) continue;
            createUserFolders(root, p.userFolders.keySet());
        }
    }

    /* ------------------------------------------------ where parts live now */

    static String key(Spec.Distribution d, Spec.Part p) { return "part." + (p.folderGroup.isEmpty() ? d.id : p.folderGroup) + "." + p.id; }

    /** Old per-edition choices are kept. A single legacy location is adopted by the shared root;
     * conflicting locations require an explicit choice, without moving or deleting either copy. */
    static List<File> legacyFolders(Context context, Spec spec, Spec.Part part) {
        List<File> result = new ArrayList<>();
        if (part.folderGroup.isEmpty()) return result;
        for (Spec.Distribution d : spec.distributions) for (Spec.Part p : d.parts) if (part.folderGroup.equals(p.folderGroup)) {
            String path = State.get(context, State.CHOICES, "part." + d.id + "." + p.id, "");
            if (path.isEmpty()) continue;
            File file = new File(path);
            boolean duplicate = false;
            for (File previous : result) try { duplicate |= previous.getCanonicalFile().equals(file.getCanonicalFile()); }
                catch (IOException ignored) { duplicate |= previous.equals(file); }
            if (!duplicate) result.add(file);
        }
        return result;
    }

    static boolean ambiguous(Context context, Spec spec, Spec.Distribution d, Spec.Part p) {
        return !p.folderGroup.isEmpty() && State.get(context, State.CHOICES, key(d, p), "").isEmpty()
            && legacyFolders(context, spec, p).size() > 1;
    }

    /** The part's folder: the fixed one, else the player's choice, else the template's default. */
    static File folder(Context context, Spec spec, Spec.Distribution d, Spec.Part p) {
        File fallback = p.fallbackFolder.isEmpty() ? null : spec.resolve(context, p.fallbackFolder);
        /* An optional part declared inside the required part's folder follows
         * that selection until the player explicitly chooses its own source. */
        if (!p.fixed && p.optional && State.get(context, State.CHOICES, key(d, p), "").isEmpty())
            for (Spec.Part base : d.parts)
                if (!base.fixed && !base.optional && p.folder.equals(base.folder) && p.folderGroup.equals(base.folderGroup))
                    return folder(context, spec, d, base);
        if (p.fixed && !mount(context, d, p).isEmpty()) {
            String chosen = State.get(context, State.CHOICES, key(d, p), "");
            if (!chosen.isEmpty()) return new File(chosen);
        }
        if (!p.fixed) {
            String chosen = State.get(context, State.CHOICES, key(d, p), "");
            if (!chosen.isEmpty()) {
                File saved = new File(chosen);
                if (fallback == null || !mount(context, d, p).isEmpty()) return saved;
                File primary = spec.resolve(context, p.folder);
                if (!saved.equals(fallback) && !saved.equals(primary)) {
                    // A stored picker path may use /sdcard for /storage/emulated/0.
                    try {
                        File actual = saved.getCanonicalFile();
                        if (!actual.equals(fallback.getCanonicalFile()) && !actual.equals(primary.getCanonicalFile())) return saved;
                    } catch (IOException e) { return saved; }
                }
            }
            List<File> old = legacyFolders(context, spec, p);
            if (old.size() == 1) return old.get(0);
        }
        File primary = spec.resolve(context, p.folder);
        if (fallback != null && (!Storage.allFiles(context) || !present(p, primary))) return fallback;
        return primary;
    }

    static File defaultImportTarget(Context context, Spec spec, Spec.Part part) {
        if (!part.optional && !part.fixed) for (Spec.Distribution d : spec.distributions)
            if (d.parts.contains(part)) for (Spec.Part addon : d.parts)
                if (coupledBase(d, addon) == part && mount(context, d, addon).isEmpty()) {
                    File waiting = folder(context, spec, d, addon);
                    if (onlyAddons(d, part, waiting)) return waiting;
                }
        boolean dualLayout = !part.fallbackFolder.isEmpty();
        File target = spec.resolve(context, dualLayout && !Storage.allFiles(context) ? part.fallbackFolder : part.folder);
        if (part.fixed || !target.exists() || present(part, target)) return target;
        String[] contents = dualLayout ? target.list() : null;
        if (contents != null && contents.length == 0) return target;
        return target(target.getParentFile(), target.getName());
    }

    /** A base archive may join an unpacked addition without replacing its files. */
    static boolean onlyAddons(Spec.Distribution d, Spec.Part base, File root) {
        if (base.optional || base.fixed || base.folder == null || present(base, root)) return false;
        List<Glob> allowed = new ArrayList<>();
        for (Spec.Part addon : d.parts) if (coupledBase(d, addon) == base && present(addon, root))
            for (String path : addon.required) allowed.add(new Glob(path));
        return !allowed.isEmpty() && onlyAddonFiles(root, "", allowed);
    }

    private static boolean onlyAddonFiles(File root, String prefix, List<Glob> allowed) {
        File[] files = root.listFiles();
        if (files == null || isLink(root)) return false;
        for (File file : files) {
            String path = prefix + file.getName();
            if (isLink(file)) return false;
            if (file.isDirectory()) {
                if (!onlyAddonFiles(file, path + "/", allowed)) return false;
            } else if (!path.equals(NO_MEDIA) && !wanted(path, allowed)) return false;
        }
        return true;
    }

    /** The archive a mounted part is played from (its content URI), "" when it is a folder. */
    static String mount(Context context, Spec.Distribution d, Spec.Part p) {
        return State.get(context, State.CHOICES, key(d, p) + ".mount", "");
    }

    static File archiveIndex(Context context, Spec.Distribution d, Spec.Part p) {
        return new File(State.folder(context), "mount-" + d.id + "-" + p.id + ".zmi");
    }

    /** The folder of a part played from its archive: the unpacked, the changed and the converted files. */
    static File sidecar(Context context, Spec.Distribution d, Spec.Part p) {
        return new File(State.folder(context), "mount-" + d.id + "-" + p.id);
    }

    static android.os.ParcelFileDescriptor openArchive(Context context, String source) throws IOException {
        android.os.ParcelFileDescriptor fd = source.startsWith("content:")
            ? context.getContentResolver().openFileDescriptor(android.net.Uri.parse(source), "r")
            : android.os.ParcelFileDescriptor.open(new File(source), android.os.ParcelFileDescriptor.MODE_READ_ONLY);
        if (fd == null) throw new java.io.FileNotFoundException(source);
        return fd;
    }

    static boolean archiveAvailable(Context context, Spec.Distribution d, Spec.Part p, String source) {
        if (!archiveIndex(context, d, p).isFile()) return false;
        try (android.os.ParcelFileDescriptor fd = openArchive(context, source)) {
            return playable(context, d, p, fd);
        } catch (IOException | RuntimeException e) {
            android.util.Log.w("Launcher", "archive " + source + ": " + e);
            return false;
        }
    }

    /** The archive can be read at any place and still is the one the index was made of. */
    static boolean playable(Context context, Spec.Distribution d, Spec.Part p, android.os.ParcelFileDescriptor fd) throws IOException {
        File index = archiveIndex(context, d, p);
        if (!index.isFile() || !Storage.seekable(fd)) return false;
        /* Not closed: the stream would close the descriptor with it. */
        boolean same = StoredArchive.matches(index, new FileInputStream(fd.getFileDescriptor()).getChannel());
        if (!same) android.util.Log.w("Launcher", "the archive is not the one of " + index);
        return same;
    }

    /** A file of a part for the port's own reading and changing. A file that is only in an archive played in place is
     *  copied into the part's folder first; the game reads it there from then on. */
    static File partFile(Context context, Spec spec, Spec.Distribution d, Spec.Part p, String path) throws IOException {
        File file = new File(folder(context, spec, d, p), path);
        String source = mount(context, d, p);
        if (source.isEmpty() || file.isFile()) return file;
        try (android.os.ParcelFileDescriptor fd = openArchive(context, source)) {
            if (!playable(context, d, p, fd)) throw new IOException("the archive has changed: " + source);
            StoredArchive.extract(archiveIndex(context, d, p), new FileInputStream(fd.getFileDescriptor()).getChannel(), path, file);
        }
        return file;
    }

    static List<File> downloadArchives(File downloads, String prefix) {
        if (prefix.isEmpty()) return java.util.Collections.emptyList();
        String lowerPrefix = prefix.toLowerCase(Locale.ROOT);
        File[] found = downloads.listFiles(file -> {
            String name = file.getName().toLowerCase(Locale.ROOT);
            return name.startsWith(lowerPrefix) && name.endsWith(".zip") && file.isFile() && file.canRead();
        });
        if (found == null) return java.util.Collections.emptyList();
        java.util.Arrays.sort(found, java.util.Comparator.comparing(File::getName, String.CASE_INSENSITIVE_ORDER));
        return java.util.Arrays.asList(found);
    }

    static File textureCacheRoot(Context context, Spec spec, Spec.Distribution d, File game) {
        File override = PortHooks.of(context).textureCacheRoot(context, d.id, game);
        if (override != null) return override;
        if (!spec.separateTextureCache) return game;
        File source = game;
        try { source = game.getCanonicalFile(); } catch (IOException ignored) { }
        boolean removable = false;
        try { removable = android.os.Environment.isExternalStorageRemovable(source); }
        catch (IllegalArgumentException ignored) { }
        // A single cache can exceed FAT32's file limit, and media folders can restrict writes.
        if (!removable && game.canWrite()) return game;
        String identity = d.id + "\n" + source.getAbsolutePath() + "\n" + mount(context, d, d.parts.get(0));
        String key = java.util.UUID.nameUUIDFromBytes(identity.getBytes(java.nio.charset.StandardCharsets.UTF_8)).toString();
        return new File(context.getFilesDir(), "texture-caches/" + key);
    }

    static Spec.Part coupledBase(Spec.Distribution d, Spec.Part p) {
        if (!p.optional) return null;
        for (Spec.Part base : d.parts)
            if (!base.optional && base.fixed == p.fixed && base.folder.equals(p.folder)
                    && base.folderGroup.equals(p.folderGroup)) return base;
        return null;
    }

    static void record(Context context, Spec.Distribution d, Spec.Part p, File folder, String source) {
        State.update(context, State.CHOICES, values -> {
            String previous = values.getProperty(key(d, p), "");
            String previousMount = values.getProperty(key(d, p) + ".mount", "");
            values.setProperty(key(d, p), folder.getAbsolutePath());
            if (source.isEmpty()) values.remove(key(d, p) + ".mount");
            else values.setProperty(key(d, p) + ".mount", source);
            if (!previous.equals(folder.getAbsolutePath()) || !previousMount.equals(source))
                for (Spec.Part part : d.parts) if (coupledBase(d, part) == p) {
                    String addon = key(d, part);
                    // The launcher may offer this ZIP before the player selects the base game.
                    if (part.firstArchiveOffer != null && previous.isEmpty() && previousMount.isEmpty()
                            && !values.getProperty(addon + ".mount", "").isEmpty()) continue;
                    values.remove(addon + ".mount");
                    if (present(part, folder)) values.setProperty(addon, folder.getAbsolutePath());
                    else values.remove(addon);
                }
        });
    }

    static void choose(Context context, Spec.Distribution d, Spec.Part p, File folder) {
        String oldMount = mount(context, d, p);
        record(context, d, p, folder, "");
        if (oldMount.isEmpty()) return;
        File side = sidecar(context, d, p);
        try {
            java.nio.file.Path boundary = side.getCanonicalFile().toPath();
            java.util.Properties choices = State.read(context, State.CHOICES);
            for (String name : choices.stringPropertyNames()) {
                if (!name.startsWith("part.") || name.endsWith(".mount")) continue;
                String path = choices.getProperty(name, "");
                if (path.isEmpty()) continue;
                java.nio.file.Path selected = new File(path).getCanonicalFile().toPath();
                if (selected.startsWith(boundary) || boundary.startsWith(selected)) return;
            }
        } catch (IOException | SecurityException failure) {
            Work.warn("cannot check archive sidecar " + side, failure);
            return;
        }
        delete(side);
        delete(archiveIndex(context, d, p));
    }

    static boolean ready(Context context, Spec spec, Spec.Distribution d) {
        for (Spec.Part p : d.parts) {
            if (ambiguous(context, spec, d, p)) return false;
            String source = mount(context, d, p);
            if (!source.isEmpty()) {
                if (!p.optional && !archiveAvailable(context, d, p, source)) return false;
                continue;
            }
            if (!present(p, folder(context, spec, d, p))) return false;
        }
        return true;
    }

    /* ------------------------------------------------------- discovery */

    static final class Found {
        final Spec.Distribution distribution;
        final Spec.Part part;
        final File folder;

        Found(Spec.Distribution distribution, Spec.Part part, File folder) {
            this.distribution = distribution;
            this.part = part;
            this.folder = folder;
        }
    }

    /** Parts in a chosen folder: the folder itself or one of its three parents, else the shallowest
     *  match among at most 512 folders four levels below it. Links never lead outside it. */
    static List<Found> discover(Spec spec, File source) { return discover(spec.distributions, source); }

    /** A folder picked for one edition must never reconfigure the other editions. */
    static List<Found> discover(Spec.Distribution distribution, File source) {
        return discover(java.util.Collections.singletonList(distribution), source);
    }

    static List<Found> discover(List<Spec.Distribution> distributions, Spec.Distribution choosing, File source) {
        if (choosing.parts.size() != 1 || choosing.parts.get(0).folderGroup.isEmpty()) return discover(choosing, source);
        Spec.Part original = choosing.parts.get(0), combined = new Spec.Part();
        combined.id = original.id; combined.marker = original.marker;
        for (Spec.Distribution d : distributions) for (Spec.Part p : d.parts) if (original.folderGroup.equals(p.folderGroup))
            for (String required : p.required) if (!combined.required.contains(required)) combined.required.add(required);
        Spec.Distribution group = new Spec.Distribution(); group.id = choosing.id; group.parts.add(combined);
        List<Found> result = new ArrayList<>();
        for (Found found : discover(group, source)) result.add(new Found(choosing, original, found.folder));
        return result;
    }

    /** The other distributions' parts in a folder picked for one, as the games' own launchers took
     *  them (Heroes V: one pick of the folder that holds the shared original + add-on folder and
     *  Tribes of the East beside it): each folder group once, no fixed part (that needs an import),
     *  and never a folder found for the chosen distribution or one that holds it too (The Void's
     *  original needs a subset of its add-on's files), so one installation is never taken for
     *  another distribution. The launcher takes only those whose distribution is not ready yet. */
    static List<Found> others(List<Spec.Distribution> distributions, Spec.Distribution choosing, File source, List<Found> chosen) {
        List<Found> result = new ArrayList<>();
        HashSet<String> keys = new HashSet<>();
        for (Spec.Part p : choosing.parts) keys.add(key(choosing, p));
        for (Spec.Distribution d : distributions) {
            if (d.id.equals(choosing.id)) continue;
            boolean open = false;
            for (Spec.Part p : d.parts) open |= !p.fixed && !keys.contains(key(d, p));
            if (!open) continue;
            for (Found f : discover(distributions, d, source))
                if (!f.part.fixed && keys.add(key(f.distribution, f.part)) && !holds(choosing, chosen, f.folder)) result.add(f);
        }
        return result;
    }

    private static boolean holds(Spec.Distribution choosing, List<Found> chosen, File folder) {
        for (Spec.Part p : choosing.parts) if (present(p, folder)) return true;
        for (Found f : chosen) {
            try {
                if (f.folder.getCanonicalFile().equals(folder.getCanonicalFile())) return true;
            } catch (IOException unreadable) {
                if (f.folder.equals(folder)) return true;
            }
        }
        return false;
    }

    static List<Found> discover(List<Spec.Distribution> distributions, File source) {
        List<Found> result = new ArrayList<>();
        HashSet<String> done = new HashSet<>();
        File up = source;
        for (int i = 0; i <= 3 && up != null; ++i, up = up.getParentFile()) collect(distributions, up, result, done);
        if (source == null || !source.isDirectory()) return result;
        String boundary;
        try { boundary = source.getCanonicalPath(); } catch (IOException unreadable) { return result; }
        String prefix = boundary.endsWith(File.separator) ? boundary : boundary + File.separator;
        ArrayDeque<File> folders = new ArrayDeque<>();
        ArrayDeque<Integer> depths = new ArrayDeque<>();
        HashSet<String> seen = new HashSet<>();
        folders.add(source);
        depths.add(0);
        int count = 0;
        while (!folders.isEmpty() && count++ < 512) {
            File folder = folders.removeFirst();
            int depth = depths.removeFirst();
            String canonical;
            try { canonical = folder.getCanonicalPath(); } catch (IOException unreadable) { continue; }
            if ((!canonical.equals(boundary) && !canonical.startsWith(prefix)) || !seen.add(canonical)) continue;
            collect(distributions, folder, result, done);
            if (depth >= 4) continue;
            File[] children = folder.listFiles(File::isDirectory);
            if (children == null) continue;
            Arrays.sort(children);
            for (File child : children) if (!child.getName().startsWith(".")) { folders.add(child); depths.add(depth + 1); }
        }
        return result;
    }

    private static void collect(List<Spec.Distribution> distributions, File folder, List<Found> result, HashSet<String> done) {
        for (Spec.Distribution d : distributions)
            for (Spec.Part p : d.parts) {
                String id = d.id + "/" + p.id;
                if (!done.contains(id) && present(p, folder)) { done.add(id); result.add(new Found(d, p, folder)); }
            }
    }

    /* ------------------------------------------------------- archives */

    static final class ArchivePart {
        final Spec.Distribution distribution;
        final Spec.Part part;
        final String root;
        final List<Zip.Entry> entries = new ArrayList<>();
        final List<String> paths = new ArrayList<>();
        /** Other parts unpacked with this one into the same folder (merge). */
        final List<ArchivePart> also = new ArrayList<>();
        long size, compressed;      /* bytes in all, and in entries that are not stored */

        ArchivePart(Spec.Distribution distribution, Spec.Part part, String root) {
            this.distribution = distribution;
            this.part = part;
            this.root = root;
        }

        /** This part and the ones it is unpacked for. */
        List<ArchivePart> served() {
            List<ArchivePart> all = new ArrayList<>();
            all.add(this);
            all.addAll(also);
            return all;
        }
    }

    /** The parts an archive holds: for each, the shallowest folder where all its required paths are;
     *  parts of several distributions in one folder become one (merge). */
    static List<ArchivePart> plan(Zip zip, Spec spec) throws IOException { return plan(zip, spec.distributions); }

    static List<ArchivePart> plan(Zip zip, List<Spec.Distribution> distributions) throws IOException {
        List<String> names = new ArrayList<>(zip.entries.size());
        for (Zip.Entry e : zip.entries) {
            String path = relative(e.name);
            if (path == null) throw new Failure(Failure.UNSAFE, e.name);
            names.add(path.toLowerCase(Locale.ROOT) + (e.directory() ? "/" : ""));
        }
        List<ArchivePart> result = new ArrayList<>();
        for (Spec.Distribution d : distributions)
            for (Spec.Part p : d.parts) {
                String root = root(names, p);
                if (root == null) continue;
                ArchivePart plan = new ArchivePart(d, p, root);
                for (int i = 0; i < zip.entries.size(); ++i) {
                    Zip.Entry e = zip.entries.get(i);
                    if (e.directory() || !names.get(i).startsWith(root)) continue;
                    String path = strip(relative(e.name), root.split("/", -1).length - 1);
                    if (path.isEmpty() || !wanted(path, p.needed)) continue;
                    if (e.encrypted()) throw new Failure(Failure.ENCRYPTED, e.name);
                    if (!Zip.supported(e.method)) throw new Failure(Failure.METHOD, Zip.methodName(e.method));
                    plan.entries.add(e);
                    plan.paths.add(path);
                    plan.size += e.size;
                    if (e.method != Zip.STORED) plan.compressed += e.size;
                }
                inArchiveOrder(plan);
                result.add(plan);
            }
        return merge(result);
    }

    /** One pass over the archive, in the order its data lies. */
    private static void inArchiveOrder(ArchivePart plan) {
        Integer[] order = new Integer[plan.entries.size()];
        for (int i = 0; i < order.length; ++i) order[i] = i;
        Arrays.sort(order, (a, b) -> Long.compare(plan.entries.get(a).header, plan.entries.get(b).header));
        List<Zip.Entry> entries = new ArrayList<>(plan.entries);
        List<String> paths = new ArrayList<>(plan.paths);
        plan.entries.clear();
        plan.paths.clear();
        for (int i : order) { plan.entries.add(entries.get(i)); plan.paths.add(paths.get(i)); }
    }

    /** Merge non-fixed parts sharing an archive root, or fixed parts sharing a destination. */
    static List<ArchivePart> merge(List<ArchivePart> plans) {
        List<ArchivePart> result = new ArrayList<>();
        for (ArchivePart plan : plans) {
            ArchivePart into = null;
            for (ArchivePart r : result) if (plan.part.fixed == r.part.fixed &&
                (plan.part.fixed ? plan.part.folder.equals(r.part.folder) : r.root.equals(plan.root))) { into = r; break; }
            if (into == null) { result.add(plan); continue; }
            if (into.part.optional && !plan.part.optional) {
                int index = result.indexOf(into);
                result.set(index, plan);
                ArchivePart previous = into;
                into = plan;
                plan = previous;
            }
            into.also.add(plan);
            into.also.addAll(plan.also);
            plan.also.clear();
            HashSet<String> have = new HashSet<>(into.paths);
            for (int i = 0; i < plan.entries.size(); ++i) {
                Zip.Entry e = plan.entries.get(i);
                if (!have.add(plan.paths.get(i))) continue;
                into.entries.add(e);
                into.paths.add(plan.paths.get(i));
                into.size += e.size;
                if (e.method != Zip.STORED) into.compressed += e.size;
            }
            inArchiveOrder(into);
        }
        return result;
    }

    /** An optional part sharing its destination with a required part is an addition. */
    static boolean additive(Spec.Distribution d, Spec.Part p) {
        if (!p.optional) return false;
        for (Spec.Part other : d.parts)
            if (other.fixed == p.fixed && !other.optional && p.folder.equals(other.folder)
                    && p.folderGroup.equals(other.folderGroup)) return true;
        return false;
    }

    static boolean additive(ArchivePart plan) {
        for (ArchivePart served : plan.served()) if (!additive(served.distribution, served.part)) return false;
        return true;
    }

    static boolean mountable(ArchivePart plan) {
        if (!plan.part.mount) return false;
        for (ArchivePart other : plan.also)
            if (other.distribution != plan.distribution || !other.root.equals(plan.root) ||
                !other.part.folder.equals(plan.part.folder)) return false;
        return true;
    }

    /** Additions follow their base. Other non-fixed parts sharing a target get the
     *  next free name beside it ("game-2"). */
    static List<File> distinct(List<ArchivePart> plans, List<File> targets) {
        List<File> result = new ArrayList<>();
        HashSet<String> taken = new HashSet<>();
        for (int i = 0; i < targets.size(); ++i) {
            File target = targets.get(i);
            if (!plans.get(i).part.fixed && taken.contains(target.getAbsolutePath()) && !additive(plans.get(i))) {
                File parent = target.getParentFile();
                String name = target.getName();
                int n = 2;
                do target = new File(parent, name + "-" + n++);
                while (target.exists() || taken.contains(target.getAbsolutePath()));
            }
            if (!additive(plans.get(i))) taken.add(target.getAbsolutePath());
            result.add(target);
        }
        for (int i = 0; i < plans.size(); ++i) if (additive(plans.get(i))) {
            ArchivePart addition = plans.get(i);
            for (int j = 0; j < plans.size(); ++j) {
                ArchivePart base = plans.get(j);
                if (addition.distribution == base.distribution && !base.part.optional &&
                        addition.part.fixed == base.part.fixed && addition.part.folder.equals(base.part.folder) &&
                        addition.part.folderGroup.equals(base.part.folderGroup)) {
                    result.set(i, result.get(j));
                    break;
                }
            }
        }
        return result;
    }

    /** The path without its first folders (lower-casing may change a name's length, not its folders). */
    static String strip(String path, int folders) {
        int at = 0;
        for (int i = 0; i < folders; ++i) at = path.indexOf('/', at) + 1;
        return path.substring(at);
    }

    /** The archive folder ("" or "a/b/", lower case) that holds every required path of the part. */
    private static String root(List<String> names, Spec.Part p) {
        String marker = p.marker.toLowerCase(Locale.ROOT);
        List<String> candidates = new ArrayList<>();
        for (String name : names) {
            int at = name.equals(marker) || (marker.endsWith("/") && name.startsWith(marker)) ? 0 : -1;
            if (at < 0) {
                int inner = name.indexOf("/" + marker);
                if (inner >= 0 && (marker.endsWith("/") || name.endsWith("/" + marker))) at = inner + 1;
            }
            if (at >= 0 && !candidates.contains(name.substring(0, at))) candidates.add(name.substring(0, at));
        }
        candidates.sort((a, b) -> Integer.compare(a.split("/", -1).length, b.split("/", -1).length));
        for (String root : candidates) {
            boolean all = true;
            for (String required : p.required) {
                String want = root + required.toLowerCase(Locale.ROOT);
                boolean found = false;
                for (String name : names) {
                    if (required.endsWith("/") ? name.startsWith(want) : name.equals(want)) { found = true; break; }
                }
                if (!found) { all = false; break; }
            }
            if (all) return root;
        }
        return null;
    }

    /* ------------------------------------------------------------ jobs */

    /** The folder a non-fixed part is unpacked into: an empty chosen folder itself, else a new
     *  folder named after the part inside it. */
    static File target(File chosen, String name) {
        String[] inside = chosen.list();
        if (inside == null || inside.length == 0) return chosen;
        File target = new File(chosen, name);
        for (int n = 2; target.exists(); ++n) target = new File(chosen, name + "-" + n);
        return target;
    }

    /** If the second rename fails, restore the target; a staged move itself remains recoverable. */
    static void commit(File staged, File target) throws IOException {
        File old = new File(target.getPath() + OLD);
        if (target.exists()) {
            if (old.exists()) delete(old); // The target is whole here: this is what an earlier swap left.
            if (!target.renameTo(old)) throw new Failure(Failure.READ_ONLY, target.getPath());
        }
        if (!staged.renameTo(target)) {
            if (old.exists()) old.renameTo(target);
            throw new Failure(Failure.READ_ONLY, target.getPath());
        }
        if (old.exists()) delete(old);
    }

    /** Add a completed staging tree without deleting unrelated destination files. */
    static void add(File staged, File target) throws IOException {
        if (isLink(target) || (target.exists() && !target.isDirectory())) throw new Failure(Failure.READ_ONLY, target.getPath());
        if (!target.isDirectory() && !target.mkdirs()) throw new Failure(Failure.READ_ONLY, target.getPath());
        File[] files = staged.listFiles();
        if (files == null) throw new Failure(Failure.IO, staged.getPath());
        for (File source : files) {
            File dest = new File(target, source.getName());
            if (source.isDirectory() && !isLink(source)) add(source, dest);
            else {
                if (isLink(dest) || dest.isDirectory() || (dest.exists() && !dest.delete()) || !source.renameTo(dest))
                    throw new Failure(Failure.READ_ONLY, dest.getPath());
            }
        }
        if (!staged.delete()) throw new Failure(Failure.READ_ONLY, staged.getPath());
    }

    private static boolean same(File a, File b) {
        try { return a.getCanonicalFile().equals(b.getCanonicalFile()); }
        catch (IOException e) { return a.getAbsoluteFile().equals(b.getAbsoluteFile()); }
    }

    private static boolean containsTarget(List<File> targets, int before, File target) {
        for (int i = 0; i < before; ++i) if (same(targets.get(i), target)) return true;
        return false;
    }

    /** Finish durable moves before cleaning disposable copy stages or considering the old target. */
    static boolean recover(File target) {
        boolean found = false;
        File move = new File(target.getPath() + MOVE), add = new File(target.getPath() + MOVEADD);
        File staged = new File(target.getPath() + PART), old = new File(target.getPath() + OLD);
        if (move.exists()) {
            found = true;
            try { commit(move, target); }
            catch (IOException failure) { Work.warn("cannot recover moved game " + target, failure); return true; }
        }
        // With no finished replacement to put in place, return an old target before applying an add.
        if (old.exists() && !target.exists()) {
            if (!old.renameTo(target)) { Work.warn("cannot restore old game " + target, null); return true; }
            found = true;
        }
        if (add.exists()) {
            found = true;
            try { add(add, target); }
            catch (IOException failure) { Work.warn("cannot recover moved addition " + target, failure); return true; }
        }
        if (staged.exists()) { delete(staged); found = true; }
        if (old.exists()) { delete(old); found = true; }
        return found;
    }

    static boolean unfinishedMove(File target) {
        return new File(target.getPath() + MOVE).exists() || new File(target.getPath() + MOVEADD).exists();
    }

    /** Retain only paths whose durable move still needs recovery, then add the new job's targets. */
    static String unfinishedImports(String previous) {
        List<String> paths = new ArrayList<>();
        for (String path : previous.split("\n"))
            if (!path.isEmpty() && unfinishedMove(new File(path)) && !paths.contains(path)) paths.add(path);
        return String.join("\n", paths);
    }

    static String importingTargets(String previous, File... targets) {
        List<String> paths = new ArrayList<>();
        String unfinished = unfinishedImports(previous);
        for (String path : unfinished.split("\n")) if (!path.isEmpty()) paths.add(path);
        for (File target : targets) {
            String path = target.getAbsolutePath();
            if (!paths.contains(path)) paths.add(path);
        }
        return String.join("\n", paths);
    }

    static void delete(File file) {
        File[] children = file.isDirectory() && !isLink(file) ? file.listFiles() : null;
        if (children != null) for (File child : children) delete(child);
        if (!file.delete() && file.exists()) Work.warn("cannot delete " + file, null);
    }

    static boolean isLink(File file) {
        try {
            return java.nio.file.Files.isSymbolicLink(file.toPath());
        } catch (RuntimeException e) {
            return false;
        }
    }

    private static final String NO_MEDIA = ".nomedia";

    private static void protectStaging(File root) throws IOException {
        File marker = new File(root, NO_MEDIA);
        if (!marker.createNewFile()) throw new Failure(Failure.READ_ONLY, marker.getPath());
    }

    /** Called from the file inspection worker for complete folder installs. */
    static void backfillNoMedia(Context context, File root) {
        try {
            File marker = new File(root, NO_MEDIA);
            if (marker.exists() || !marker.createNewFile()) return;
            marker = marker.getCanonicalFile();
            // Older providers hide the subtree on marker insertion. Newer scanners can rescan the directory.
            MediaScannerConnection.scanFile(context.getApplicationContext(),
                new String[] {marker.getPath(), marker.getParent()}, null, null);
        } catch (IOException | RuntimeException e) {
            Work.warn("cannot backfill .nomedia in " + root, e);
        }
    }

    static File staging(File target) throws IOException {
        File staged = new File(target.getPath() + PART);
        if (staged.exists()) delete(staged);
        if (!staged.mkdirs()) throw new Failure(Failure.READ_ONLY, staged.getParent());
        return staged;
    }

    /** Unpacks parts of one archive, checking every file's CRC-32; the job owns the archive. */
    static final class UnpackJob extends Work.Job {
        final Context context;
        final Zip zip;
        final List<ArchivePart> plans;
        final List<File> targets;

        UnpackJob(Context context, Zip zip, List<ArchivePart> plans, List<File> targets) {
            super(Texts.t(context, Texts.JOB_UNPACK), targets.get(0));
            this.context = context != null ? context.getApplicationContext() : null;
            this.zip = zip;
            this.plans = plans;
            this.targets = targets;
            for (ArchivePart plan : plans) { total += plan.size; itemsTotal += plan.entries.size(); }
        }

        @Override void work() throws IOException {
            try {
                java.util.Map<String,File> planned = new java.util.HashMap<>();
                for (int i = 0; i < plans.size(); ++i) for (ArchivePart served : plans.get(i).served())
                    planned.put(served.part.id, targets.get(i));
                for (int i = 0; i < plans.size(); ++i) {
                    File target = targets.get(i);
                    if (additive(plans.get(i)) && target.exists() && !target.canWrite())
                        throw new Failure(Failure.READ_ONLY, target.getPath());
                    for (ArchivePart served : plans.get(i).served()) {
                        String problem = context == null ? null : PortHooks.of(context).installationProblem(context,
                            served.distribution.id, served.part.id, target, planned);
                        if (problem != null) throw new IOException(problem);
                    }
                }
                for (int i = 0; i < plans.size(); ++i) {
                    if (containsTarget(targets, i, targets.get(i))) continue;
                    List<ArchivePart> group = new ArrayList<>();
                    for (int j = i; j < plans.size(); ++j) if (same(targets.get(i), targets.get(j))) group.add(plans.get(j));
                    unpack(group, targets.get(i));
                }
            } finally {
                try { zip.close(); } catch (IOException ignored) { /* only read */ }
            }
        }

        private void unpack(List<ArchivePart> group, File target) throws IOException {
            long bytes = 0;
            boolean add = true;
            for (ArchivePart plan : group) {
                bytes += plan.size;
                add &= additive(plan) || onlyAddons(plan.distribution, plan.part, target);
            }
            long free = Storage.free(target.getParentFile()), required = bytes + (64L << 20);
            if (free < required) throw new Failure(Failure.FULL, null, required, free);
            if (add && target.exists() && !target.canWrite()) throw new Failure(Failure.READ_ONLY, target.getPath());
            File staged = staging(target);
            try {
                protectStaging(staged);
                byte[] buffer = new byte[1 << 20];
                for (ArchivePart plan : group) for (int i = 0; i < plan.entries.size(); ++i) {
                    Zip.Entry e = plan.entries.get(i);
                    String path = plan.paths.get(i);
                    if (NO_MEDIA.equalsIgnoreCase(path)) {
                        done += e.size;
                        ++itemsDone;
                        continue;
                    }
                    file = path;
                    File out = new File(staged, path);
                    File parent = out.getParentFile();
                    if (!parent.isDirectory() && !parent.mkdirs()) throw new Failure(Failure.READ_ONLY, parent.getPath());
                    CRC32 crc = new CRC32();
                    long written = 0;
                    try (InputStream in = zip.open(e); OutputStream o = new FileOutputStream(out)) {
                        for (int n; (n = in.read(buffer)) > 0;) {
                            check();
                            o.write(buffer, 0, n);
                            crc.update(buffer, 0, n);
                            written += n;
                            done += n;
                        }
                    }
                    if (written != e.size || crc.getValue() != e.crc) throw new Failure(Failure.CORRUPT, path);
                    if (e.time > 0) out.setLastModified(e.time);
                    ++itemsDone;
                }
                check();
                if (add) {
                    File durable = new File(target.getPath() + MOVEADD);
                    if (durable.exists() || !staged.renameTo(durable))
                        throw new Failure(Failure.READ_ONLY, durable.getPath());
                    add(durable, target);
                } else commit(staged, target);
            } catch (IOException | RuntimeException failure) {
                delete(staged);
                throw failure;
            }
        }
    }

    /** Copies parts' folders (what each needs of them) into place. */
    static final class CopyJob extends Work.Job {
        final List<File> sources, targets;
        final List<List<Glob>> needed;
        final List<Boolean> additions;
        final List<Found> imported = new ArrayList<>();

        CopyJob(Context context, List<File> sources, List<File> targets, List<List<Glob>> needed) {
            this(context, sources, targets, needed, java.util.Collections.nCopies(sources.size(), false));
        }

        CopyJob(Context context, List<File> sources, List<File> targets, List<List<Glob>> needed, List<Boolean> additions) {
            super(Texts.t(context, Texts.JOB_COPY), targets.get(0));
            this.sources = sources;
            this.targets = targets;
            this.needed = needed;
            this.additions = additions;
        }

        @Override void work() throws IOException {
            List<List<String>> lists = new ArrayList<>();
            for (int i = 0; i < sources.size(); ++i) {
                List<String> files = new ArrayList<>();
                list(sources.get(i), "", files, needed.get(i));
                for (int j = 0; j < i; ++j)
                    if (same(sources.get(i), sources.get(j)) && same(targets.get(i), targets.get(j))) files.removeAll(lists.get(j));
                long bytes = 0;
                for (String path : files) bytes += new File(sources.get(i), path).length();
                long free = Storage.free(targets.get(i).getParentFile()), required = bytes + (64L << 20);
                if (free < required) throw new Failure(Failure.FULL, null, required, free);
                total += bytes;
                itemsTotal += files.size();
                lists.add(files);
            }
            for (int i = 0; i < sources.size(); ++i) {
                if (containsTarget(targets, i, targets.get(i))) continue;
                List<Integer> group = new ArrayList<>();
                for (int j = i; j < sources.size(); ++j) if (same(targets.get(i), targets.get(j))) group.add(j);
                copy(group, lists, targets.get(i));
            }
        }

        private void copy(List<Integer> group, List<List<String>> lists, File target) throws IOException {
            boolean add = true;
            long bytes = 0;
            for (int i : group) {
                add &= additions.get(i);
                for (String path : lists.get(i)) bytes += new File(sources.get(i), path).length();
            }
            long free = Storage.free(target.getParentFile()), required = bytes + (64L << 20);
            if (free < required) throw new Failure(Failure.FULL, null, required, free);
            File staged = staging(target);
            try {
                protectStaging(staged);
                byte[] buffer = new byte[1 << 20];
                for (int index : group) for (String path : lists.get(index)) {
                    file = path;
                    File in = new File(sources.get(index), path), out = new File(staged, path);
                    File parent = out.getParentFile();
                    if (!parent.isDirectory() && !parent.mkdirs()) throw new Failure(Failure.READ_ONLY, parent.getPath());
                    try (InputStream i = new FileInputStream(in); OutputStream o = new FileOutputStream(out)) {
                        for (int n; (n = i.read(buffer)) > 0;) {
                            check();
                            o.write(buffer, 0, n);
                            done += n;
                        }
                    }
                    out.setLastModified(in.lastModified());
                    ++itemsDone;
                }
                check();
                if (add) add(staged, target); else commit(staged, target);
            } catch (IOException | RuntimeException failure) {
                delete(staged);
                throw failure;
            }
        }

        private static void list(File folder, String prefix, List<String> out, List<Glob> needed) throws IOException {
            File[] children = folder.listFiles();
            if (children == null) throw new Failure(Failure.IO, folder.getPath());
            Arrays.sort(children);
            for (File child : children) {
                if (isLink(child)) continue;
                String path = prefix + child.getName();
                if (NO_MEDIA.equalsIgnoreCase(path)) continue;
                if (child.isDirectory()) list(child, path + "/", out, needed);
                else if (wanted(path, needed)) out.add(path);
            }
        }
    }

    /** Moves parts' folders into place: renames, when source and target share a volume. */
    static final class MoveJob extends Work.Job {
        final List<File> sources, targets;
        final List<Boolean> additions;
        final List<Found> imported = new ArrayList<>();

        MoveJob(Context context, List<File> sources, List<File> targets) {
            this(context, sources, targets, java.util.Collections.nCopies(sources.size(), false));
        }

        MoveJob(Context context, List<File> sources, List<File> targets, List<Boolean> additions) {
            super(Texts.t(context, Texts.JOB_MOVE), targets.get(0));
            this.sources = sources;
            this.targets = targets;
            this.additions = additions;
        }

        @Override void work() throws IOException {
            for (int i = 0; i < sources.size(); ++i) {
                File source = sources.get(i), target = targets.get(i);
                boolean done = false;
                for (int j = 0; j < i; ++j) if (same(source, sources.get(j)) && same(target, targets.get(j))) { done = true; break; }
                if (done) continue;
                check();
                File parent = target.getParentFile();
                if (!parent.isDirectory() && !parent.mkdirs()) throw new Failure(Failure.READ_ONLY, parent.getPath());
                File move = new File(target.getPath() + MOVE), add = new File(target.getPath() + MOVEADD);
                if (move.exists() || add.exists()) {
                    recover(target);
                    throw new Failure(Failure.READ_ONLY, target.getPath());
                }
                boolean adding = additions.get(i) || containsTarget(targets, i, target);
                File staged = new File(target.getPath() + (adding ? MOVEADD : MOVE));
                if (!source.renameTo(staged)) throw new Failure(Failure.READ_ONLY, source.getPath());
                try {
                    if (adding) add(staged, target); else commit(staged, target);
                } catch (IOException failure) {
                    staged.renameTo(source);
                    throw failure;
                }
            }
        }
    }
}
