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
        check(GameFolders.problem(game, data, app, false) == null);
        check(GameFolders.problem(game, data, app, false, new GameFolders.Addon("quarry", other, true, false)) == null);
        File mounted = new File(app, "files/launcher/mount-splitsecond-game");
        check(GameFolders.problem(mounted, data, app, true, new GameFolders.Addon("quarry", mounted, true, false)) == null);
        check(GameFolders.problem(mounted, data, app, true, new GameFolders.Addon("quarry", mounted, false, false)) == null);
        check(GameFolders.problem(mounted, data, app, false) != null);
        check(GameFolders.problem(root.toFile(), data, app, false) != null);
        check(GameFolders.problem(new File(data, "game"), data, app, false) != null);
        check(GameFolders.problem(new File(game, "../userdata"), data, app, false) != null);
        Path marker = other.toPath().resolve("data/environments/levels/Quarry.ark");
        Files.createDirectories(marker.getParent()); Files.write(marker, new byte[]{1});
        check(GameFolders.problem(mounted, data, app, true, new GameFolders.Addon("quarry", other, false, false)) != null);
        check(GameFolders.problem(mounted, data, app, true, new GameFolders.Addon("quarry", other, false, true)) != null);
        Path legacy = game.toPath().resolve("data/environments/levels/Quarry.ark");
        Files.createDirectories(legacy.getParent()); Files.write(legacy, new byte[]{2});
        check(GameFolders.problem(mounted, data, app, true, new GameFolders.Addon("quarry", game, false, false)) == null);
        check(GameFolders.problem(mounted, data, app, true, new GameFolders.Addon("quarry", game, false, true)) != null);
        check(Files.readAllBytes(legacy)[0] == 2);
        check(Files.readAllBytes(marker)[0] == 1);
        check(GameFolders.problem(game, data, app, false, new GameFolders.Addon("quarry", other, false, false)).contains("same folder"));
        check(GameFolders.problem(other, data, app, false, new GameFolders.Addon("quarry", other, false, false)) == null);
        check(GameFolders.problem(game, data, app, false, new GameFolders.Addon("quarry", game, false, false)) == null);
        File destination = new File(root.toFile(), "new-import");
        check(GameFolders.problem(destination, data, app, false, new GameFolders.Addon("quarry", destination, false, true)) == null);
        check(GameFolders.problem(game, data, app, false, new GameFolders.Addon("quarry", destination, false, true)) != null);
        File modeZip = new File(app, "files/launcher/mount-splitsecond-modes");
        File quarryZip = new File(app, "files/launcher/mount-splitsecond-quarry");
        GameFolders.Addon modes = new GameFolders.Addon("modes", modeZip, true, false);
        GameFolders.Addon quarry = new GameFolders.Addon("quarry", quarryZip, true, false);
        check(GameFolders.problem(mounted, data, app, true, modes) == null);
        check(GameFolders.problem(mounted, data, app, true, quarry, modes) == null);
        check(GameFolders.problem(game, data, app, false, quarry, modes) == null);
        GameFolders.Addon loose = new GameFolders.Addon("modes", other, false, false);
        check(GameFolders.problem(game, data, app, false, loose) == null);
        GameFolders.Addon importing = new GameFolders.Addon("modes", destination, false, true);
        check(GameFolders.problem(destination, data, app, false, importing) == null);
        check(GameFolders.problem(game, data, app, false, importing) != null);
        check(GameFolders.problem(mounted, data, app, true, importing) != null);
        Path modeFile = other.toPath().resolve("modes/deadline.bin");
        Files.createDirectories(modeFile.getParent());
        Files.write(modeFile, new byte[]{3});
        check(GameFolders.xboxModesEnabled(null));
        check(GameFolders.xboxModesEnabled("1"));
        check(!GameFolders.xboxModesEnabled("0"));
        check(GameFolders.problem(other, data, app, false, loose, quarry) == null);
        check(GameFolders.problem(mounted, data, app, true, loose) != null);
        String mismatch = GameFolders.problem(game, data, app, false, quarry, loose);
        check(mismatch.contains("extra modes"));
        check(Files.readAllBytes(modeFile)[0] == 3 && Files.readAllBytes(marker)[0] == 1);
        String[] errors = {mismatch, GameFolders.problem(null, data, app, false), GameFolders.problem(root.toFile(), data, app, false),
            GameFolders.problem(game, data, app, false, new GameFolders.Addon("quarry", other, false, false)), "Cannot open the selected game folder. Select it again."};
        for (String language : new String[]{"german", "french", "italian", "spanish", "polish", "russian"}) {
            for (String error : errors) check(!error.equals(GameFolders.translate(language, error)));
            check(!PortText.get(language, "Game session", "Игровой сеанс").equals("Game session"));
            check(!PortText.get(language, "The game is running. Tap to return.", "Игра запущена. Нажмите, чтобы вернуться.")
                .equals("The game is running. Tap to return."));
        }
        System.out.println("PASS: separate folders, canonical aliases, overlapping roots, Quarry and extra modes in folders and ZIPs");
    }
}
