package org.splitsecond.port;

import java.io.File;
import java.io.IOException;

/** Game data is read-only. Mutable roots must never be inside the chosen tree. */
final class GameFolders {
    static String problem(File game, File data, File privateData, File quarry) {
        return problem(game, data, privateData, quarry, false, false);
    }
    static String problem(File game, File data, File privateData, File quarry, boolean gameMounted, boolean quarryMounted) {
        return problem(game, data, privateData, quarry, gameMounted, quarryMounted, false);
    }
    static String problem(File game, File data, File privateData, File quarry, boolean gameMounted, boolean quarryMounted, boolean quarryPlanned) {
        if (game == null) return "Select the game folder first.";
        try {
            File source = game.getCanonicalFile();
            for (File mutable : new File[]{data, privateData}) {
                File target = mutable.getCanonicalFile();
                if (!gameMounted && (within(target, source) || within(source, target)))
                    return "Choose a game folder separate from the port's user data and app storage.";
            }
            // Older versions kept the default unpacked Quarry choice after mounting the base.
            boolean staleQuarry = gameMounted && !quarryPlanned && quarry != null &&
                quarry.getCanonicalFile().equals(new File(data.getParentFile(), "game").getCanonicalFile());
            if (!staleQuarry && quarry != null && !quarryMounted && (quarryPlanned || new File(quarry, "data/environments/levels/Quarry.ark").isFile())
                    && !source.equals(quarry.getCanonicalFile()))
                return "The game and Quarry must use the same folder. Put the add-on in the game copy, then select that folder for both parts.";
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
        else if (problem.startsWith("Cannot open")) russian = "Не удалось открыть папку игры. Выберите её ещё раз.";
        return PortText.get(language, problem, russian);
    }

    private static boolean within(File child, File parent) {
        return child.equals(parent) || child.getPath().startsWith(parent.getPath() + File.separator);
    }
}
