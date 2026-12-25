package org.splitsecond.port;

import java.io.*;
import java.nio.file.*;
import java.text.SimpleDateFormat;
import java.util.*;

/** Copies an intact completed save, preserving every existing profile and its config. */
public final class SaveInstaller {
    public static synchronized String install(File source, File directory) throws IOException {
        byte[] bytes = Files.readAllBytes(source.toPath());
        if (bytes.length != 57484) throw new IOException("Expected _save.sav size 57484 B, got " + bytes.length);
        Files.createDirectories(directory.toPath());
        File[] profiles = directory.listFiles(f -> f.isFile() && f.getName().matches("_.*\\.sav"));
        if (profiles == null) throw new IOException("Cannot list profile saves");
        String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).format(new Date());
        // Back up ALL profiles before replacing any. A timestamp collision fails safely.
        for (File profile : profiles) Files.copy(profile.toPath(), new File(directory, profile.getName()+".bak-"+stamp).toPath());
        if (profiles.length == 0) profiles = new File[]{new File(directory, "_534446534446.sav")};
        for (File profile : profiles) atomicWrite(profile.toPath(), bytes);
        return "100% save installed: " + profiles.length + " profile(s). Existing profiles backed up; config preserved.";
    }
    static void atomicWrite(Path path, byte[] bytes) throws IOException {
        Path temp = Files.createTempFile(path.getParent(), "splitsecond-", ".tmp");
        try {
            try (FileOutputStream stream = new FileOutputStream(temp.toFile())) { stream.write(bytes); stream.getFD().sync(); }
            Files.move(temp, path, StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
        } finally { Files.deleteIfExists(temp); }
    }
}
