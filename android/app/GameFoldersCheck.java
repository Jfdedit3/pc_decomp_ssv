package org.splitsecond.port;

import java.io.File;
import java.nio.file.Files;
import java.nio.file.Path;

public final class GameFoldersCheck {
    static void check(boolean value) { if (!value) throw new AssertionError(); }
    public static void main(String[] args) throws Exception {
        Path root = new File(args[0]).toPath();
        File game = Files.createDirectories(root.resolve("game")).toFile();
        File data = Files.createDirectories(root.resolve("userdata")).toFile();
        File app = Files.createDirectories(root.resolve("private")).toFile();
        File other = Files.createDirectories(root.resolve("other")).toFile();
        check(GameFolders.problem(game, data, app, null) == null);
        check(GameFolders.problem(game, data, app, other, false, true) == null);
        File mounted = new File(app, "files/launcher/mount-splitsecond-game");
        check(GameFolders.problem(mounted, data, app, mounted, true, true) == null);
        check(GameFolders.problem(mounted, data, app, mounted, true, false) == null);
        check(GameFolders.problem(mounted, data, app, null, false, false) != null);
        check(GameFolders.problem(root.toFile(), data, app, null) != null);
        check(GameFolders.problem(new File(data, "game"), data, app, null) != null);
        check(GameFolders.problem(new File(game, "../userdata"), data, app, null) != null);
        Path marker = other.toPath().resolve("data/environments/levels/Quarry.ark");
        Files.createDirectories(marker.getParent()); Files.write(marker, new byte[]{1});
        check(GameFolders.problem(mounted, data, app, other, true, false) != null);
        check(GameFolders.problem(mounted, data, app, other, true, false, true) != null);
        Path legacy = game.toPath().resolve("data/environments/levels/Quarry.ark");
        Files.createDirectories(legacy.getParent()); Files.write(legacy, new byte[]{2});
        check(GameFolders.problem(mounted, data, app, game, true, false) == null);
        check(GameFolders.problem(mounted, data, app, game, true, false, true) != null);
        check(Files.readAllBytes(legacy)[0] == 2);
        check(Files.readAllBytes(marker)[0] == 1);
        check(GameFolders.problem(game, data, app, other).contains("same folder"));
        check(GameFolders.problem(other, data, app, other) == null);
        check(GameFolders.problem(game, data, app, game) == null);
        File destination = new File(root.toFile(), "new-import");
        check(GameFolders.problem(destination, data, app, destination, false, false, true) == null);
        check(GameFolders.problem(game, data, app, destination, false, false, true) != null);
        String[] errors = {GameFolders.problem(null, data, app, null), GameFolders.problem(root.toFile(), data, app, null),
            GameFolders.problem(game, data, app, other), "Cannot open the selected game folder. Select it again."};
        for (String language : new String[]{"german", "french", "italian", "spanish", "polish", "russian"}) {
            for (String error : errors) check(!error.equals(GameFolders.translate(language, error)));
            check(!PortText.get(language, "Game session", "Игровой сеанс").equals("Game session"));
            check(!PortText.get(language, "The game is running. Tap to return.", "Игра запущена. Нажмите, чтобы вернуться.")
                .equals("The game is running. Tap to return."));
        }
        System.out.println("PASS: separate folders, canonical aliases, overlapping roots, Quarry mismatch");
    }
}
