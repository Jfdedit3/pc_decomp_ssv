package org.splitsecond.port;

import java.io.File;
import java.io.IOException;

/** Game data is read-only. Mutable roots must never be inside the chosen tree. */
final class GameFolders {
    /** Existing installations keep their modes until the user switches them off. */
    static boolean xboxModesEnabled(String option) {
        return !"0".equals(option);
    }

    static final class Addon {
        final String id;
        final File folder;
        final boolean mounted, planned;

        Addon(String id, File folder, boolean mounted, boolean planned) {
            this.id = id;
            this.folder = folder;
            this.mounted = mounted;
            this.planned = planned;
        }
    }

    static String problem(File game, File data, File privateData, boolean gameMounted, Addon... addons) {
        if (game == null) return "Select the game folder first.";
        try {
            File source = game.getCanonicalFile();
            for (File mutable : new File[]{data, privateData}) {
                File target = mutable.getCanonicalFile();
                if (!gameMounted && (within(target, source) || within(source, target)))
                    return "Choose a game folder separate from the port's user data and app storage.";
            }
            // ZIPs share the game's virtual namespace. Loose files only resolve under the game root.
            for (Addon addon : addons) {
                if (addon.mounted || addon.folder == null) continue;
                boolean modes = "modes".equals(addon.id);
                if (!modes && !"quarry".equals(addon.id)) continue;
                String marker = modes ? "modes/deadline.bin" : "data/environments/levels/Quarry.ark";
                if (!addon.planned && !new File(addon.folder, marker).isFile()) continue;
                File target = addon.folder.getCanonicalFile();
                if (source.equals(target)) continue;
                // Older versions kept the default unpacked Quarry choice after mounting the base.
                if (!modes && gameMounted && !addon.planned &&
                        target.equals(new File(data.getParentFile(), "game").getCanonicalFile())) continue;
                if (modes)
                    return "Use the same folder for the game and extra modes, or play the modes from their uncompressed ZIP.";
                return "The game and Quarry must use the same folder. Put the add-on in the game copy, then select that folder for both parts.";
            }
            return null;
        } catch (IOException error) {
            return "Cannot open the selected game folder. Select it again.";
        }
    }

    static String translate(String language, String problem) {
        String russian = problem;
        if (problem.equals("Select the game folder first.")) russian = "Сначала выберите папку игры.";
        else if (problem.equals("Choose a game folder separate from the port's user data and app storage."))
            russian = "Выберите папку игры вне папок данных пользователя и приложения.";
        else if (problem.startsWith("The game and Quarry"))
            russian = "Скопируйте Quarry в папку игры и выберите эту папку для обеих частей или подключите архив Quarry.";
        else if (problem.startsWith("Use the same folder"))
            russian = "Выберите одну папку для игры и дополнительных режимов или подключите ZIP с режимами без сжатия.";
        else if (problem.startsWith("Cannot open")) russian = "Не удалось открыть папку игры. Выберите её ещё раз.";
        return PortText.get(language, problem, russian);
    }

    private static boolean within(File child, File parent) {
        return child.equals(parent) || child.getPath().startsWith(parent.getPath() + File.separator);
    }
}
