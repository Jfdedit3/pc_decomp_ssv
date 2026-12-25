package org.splitsecond.port;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.*;
import java.util.regex.*;

/** Every launch merges enabled QA settings into a pristine, once-only baseline. */
public final class QaParams {
    /** Setting, section and name in the file, value; null: the value given for the setting (a speed). */
    private static final String[][] ROWS = {
        {"slow_motion", "Physics/Change Phys dt", "Slow motion activated", "true"},
        {"slow_motion", "Physics/Change Phys dt", "Slow Motion cheat speed", null},
        {"fast_motion", "Physics/Change Phys dt", "Fast motion activated", "true"},
        {"fast_motion", "Physics/Change Phys dt", "Fast Motion cheat speed", null},
        {"ai_full_power_bar", "SSAI/Debug Cheats", "AI Full Power Bar", "true"}
    };
    public static String merge(String original, Map<String,String> enabled) {
        String result = original;
        String nl = original.contains("\r\n") ? "\r\n" : "\n";
        for (String[] row : ROWS) {
            if (!enabled.containsKey(row[0])) continue;
            String wanted = row[3] != null ? row[3] : enabled.get(row[0]);
            String section = ""; boolean found = false;
            String[] lines = result.split("(?<=\\n)", -1);
            for (int i=0; i<lines.length; i++) {
                Matcher heading = Pattern.compile("^\\s*([^'\\r\\n]+?)/:\\s*(?:#.*)?$").matcher(lines[i].trim());
                if (heading.matches()) section = heading.group(1).replaceFirst("^/", "");
                if (!section.equalsIgnoreCase(row[1])) continue;
                Matcher value = Pattern.compile("^(\\s*'"+Pattern.quote(row[2])+"'\\s*=\\s*)[^;]+(;.*)$", Pattern.CASE_INSENSITIVE | Pattern.DOTALL).matcher(lines[i]);
                if (value.matches()) { lines[i] = value.group(1)+wanted+value.group(2); found = true; }
            }
            result = String.join("", lines);
            if (!found) result += (result.isEmpty() || result.endsWith("\n") ? "" : nl)+row[1]+"/:"+nl+"\t'"+row[2]+"' = "+wanted+";"+nl;
        }
        return result;
    }
    public static synchronized void write(File file, Map<String,String> enabled) throws IOException {
        Path original = new File(file.getPath()+".orig").toPath();
        if (!Files.exists(original)) {
            try { Files.copy(file.toPath(), original); }
            catch (FileAlreadyExistsException ignored) { }
        }
        byte[] baseline = Files.readAllBytes(original);
        byte[] merged = merge(new String(baseline, StandardCharsets.ISO_8859_1), enabled).getBytes(StandardCharsets.ISO_8859_1);
        if (!Arrays.equals(Files.readAllBytes(file.toPath()), merged)) SaveInstaller.atomicWrite(file.toPath(), merged);
    }
}
