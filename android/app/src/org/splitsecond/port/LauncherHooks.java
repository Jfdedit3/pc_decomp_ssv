package org.splitsecond.port;

import android.app.*;
import android.content.*;
import android.widget.*;
import java.io.*;
import java.nio.file.*;
import java.util.*;
import org.splitsecond.port.launcher.*;

public final class LauncherHooks implements PortHooks {
    /** The values of the option "aspect" in the order of GameActivity's aspectMode. */
    static final String[] ASPECTS = {"device", "16:9", "5:4"};
    @Override public void migrate(Context context) {
        Map<String,String> previous = new HashMap<>();
        previous.put("part.splitsecond.game", "/sdcard/SplitSecond/game");
        /* Chosen in the game by an earlier version, now options of the launcher too. */
        SharedPreferences game = context.getSharedPreferences("port", Context.MODE_PRIVATE);
        if (game.contains("graphicsQuality")) previous.put("option.graphics_quality", Integer.toString(game.getInt("graphicsQuality", 0)));
        if (game.contains("aspectMode")) previous.put("option.aspect", ASPECTS[Math.max(0, Math.min(2, game.getInt("aspectMode", 0)))]);
        Launch.adopt(context, previous);
        if (org.splitsecond.port.launcher.GameOptions.retire(context).contains("option.guest_one_core"))
            new File(ProfileStorage.profile(context), "guest-one-core").delete();
    }
    /** The resolution as the game will show it (ss_scene.c, display.c): "1936 x 864 (80 %)". */
    @Override public String optionTitle(Context context, String key, String value, String title) {
        if (!"render_scale".equals(key) || !value.matches("\\d+")) return title;
        android.util.DisplayMetrics screen = new android.util.DisplayMetrics();
        ((android.view.WindowManager)context.getSystemService(Context.WINDOW_SERVICE)).getDefaultDisplay().getRealMetrics(screen);
        int w = Math.max(screen.widthPixels, screen.heightPixels), h = Math.min(screen.widthPixels, screen.heightPixels);
        String aspect = PortOptions.value(context, "aspect");
        int across = "16:9".equals(aspect) ? 16 : "5:4".equals(aspect) ? 5 : 0, down = across == 16 ? 9 : 4;
        if (across > 0 && w * down > h * across) w = h * across / down;
        else if (across > 0) h = w * down / across;
        ActivityManager.MemoryInfo memory = new ActivityManager.MemoryInfo();
        ((ActivityManager)context.getSystemService(Context.ACTIVITY_SERVICE)).getMemoryInfo(memory);
        if (memory.totalMem < 4L << 30 && h > 600) { w = (int)(w * 600.0 / h + 4) / 8 * 8; h = 600; }
        int percent = Integer.parseInt(value), lines = Math.max(360, (h * percent + 50) / 100);
        if (lines < h) { lines &= ~7; w = (int)((double)w * lines / h + 4) / 8 * 8; } else lines = h;
        return w + " x " + lines + " (" + percent + " %)";
    }
    @Override public void applyOption(Context context, String key, String value) throws IOException {
        String flag = null;
        if ("audio_profile".equals(key) && ("auto".equals(value) || "full".equals(value) || "light".equals(value))) flag = "audio-profile";
        if ("fmod_no_reverb".equals(key) && ("0".equals(value) || "1".equals(value))) flag = "fmod-no-reverb";
        if ("fmod_max_channels".equals(key) && ("24".equals(value) || "16".equals(value))) flag = "fmod-max-channels";
        if (flag != null) {
            File directory = ProfileStorage.profile(context);
            if (!directory.isDirectory() && !directory.mkdirs()) throw new IOException("Cannot create settings directory");
            Files.write(new File(directory, flag).toPath(), (value + "\n").getBytes(java.nio.charset.StandardCharsets.US_ASCII));
        }
    }
    /** A setting changed inside the game: stored for the launcher and ready for the next start, which may be the
     *  game's own restart and then does not come through prepare(). */
    static boolean store(Context context, String key, String value) {
        if (!PortOptions.set(context, key, value)) return false;
        try {
            new LauncherHooks().applyOption(context, key, value);
            writeCheats(context);
            return true;
        } catch (IOException error) { android.util.Log.e("SplitSecond", "Setting not written: " + key, error); return false; }
    }
    private static void writeCheats(Context context) throws IOException {
        Map<String,String> enabled = new HashMap<>();
        if ("1".equals(PortOptions.value(context, "ai_full_power_bar"))) enabled.put("ai_full_power_bar", "true");
        int speed = Integer.parseInt(PortOptions.value(context, "game_speed"));
        if (speed != 100) enabled.put(speed < 100 ? "slow_motion" : "fast_motion", Double.toString(speed / 100.0));
        File params;
        try { params = Launch.partFile(context, "splitsecond", "game", "SplitSecond.params"); }
        catch (IOException gone) {   /* only with the game in an archive: the start itself tells the player */
            android.util.Log.w("SplitSecond", "Game archive: " + gone);
            return;
        }
        QaParams.write(params, enabled);
    }
    @Override public void prepare(Context context, String distribution, Intent intent) {
        intent.putExtra("launcherFpsLimit", GameActivity.parseFps(Launch.option(context, "fps_limit")));
        intent.putExtra("graphicsQuality", Integer.parseInt(PortOptions.value(context, "graphics_quality")));
        intent.putExtra("aspectMode", Arrays.asList(ASPECTS).indexOf(PortOptions.value(context, "aspect")));
        /* Settings of earlier versions without an effect on the race: their stored values must not linger. */
        intent.putExtra("renderScale", 100).putExtra("upscaler", 0).putExtra("uiScale", 100);
        try {
            // Do not materialize defaults: retain auto profile and external test flags.
            for (String key : new String[]{"audio_profile", "fmod_no_reverb", "fmod_max_channels"}) {
                String value = Launch.savedOption(context, key);
                if (value != null) applyOption(context, key, value);
            }
            writeCheats(context);
        }
        catch (IOException error) { throw new IllegalStateException("Cannot prepare game settings", error); }
    }
    @Override public String logFile(Context context, String distribution) { return "/sdcard/SplitSecond/userdata/splitsecond.log"; }
    private static String text(Context context, String... words) {
        return GameOptions.text(context, words);
    }
    @Override public void addLauncherActions(Activity activity, LinearLayout parent) {
        String title = text(activity, "Install the 100 % save", "Установить сохранение 100 %", "100-%-Spielstand einspielen", "Zainstaluj zapis 100%",
            "Installer la sauvegarde 100 %", "Installa il salvataggio al 100%", "Instalar la partida al 100 %");
        Button save = new Button(activity); save.setText(title); parent.addView(save);
        save.setOnClickListener(v -> new AlertDialog.Builder(activity).setTitle(title)
            .setMessage(text(activity,
                "Every profile gets the finished game from the supplied save. Your present saves are kept as copies beside them, the settings stay. Without a profile, one named SDFSDF is made.",
                "Каждый профиль получит полностью пройденную игру из готового сохранения. Нынешние сохранения останутся рядом как копии, настройки не изменятся. Если профиля нет, появится профиль SDFSDF.",
                "Jedes Profil bekommt den fertigen Spielstand. Deine jetzigen Spielstände bleiben als Kopien daneben, die Einstellungen bleiben. Ohne Profil entsteht eines namens SDFSDF.",
                "Każdy profil dostanie ukończoną grę z gotowego zapisu. Obecne zapisy zostaną obok jako kopie, ustawienia się nie zmienią. Bez profilu powstanie profil SDFSDF.",
                "Chaque profil reçoit la partie terminée fournie. Vos sauvegardes actuelles sont conservées en copie, les réglages ne changent pas. Sans profil, un profil SDFSDF est créé.",
                "Ogni profilo riceve la partita completata fornita. I salvataggi attuali restano accanto come copie, le impostazioni non cambiano. Senza profili ne viene creato uno di nome SDFSDF.",
                "Cada perfil recibe la partida completada incluida. Tus partidas actuales quedan al lado como copias y los ajustes no cambian. Si no hay perfil, se crea uno llamado SDFSDF."))
            .setNegativeButton(android.R.string.cancel, null).setPositiveButton(text(activity, "Install", "Установить", "Einspielen", "Zainstaluj", "Installer", "Installa", "Instalar"), (d,w) -> {
                new Thread(() -> {
                    String result;
                    try {
                        result = SaveInstaller.install(Launch.partFile(activity, "splitsecond", "game", "_save.sav"),
                            new File("/sdcard/SplitSecond/userdata/Documents/Disney Interactive Studios/Split Second"));
                    } catch (IOException error) { result = "Save not installed: " + error.getMessage(); }
                    final String message = result;
                    activity.runOnUiThread(() -> new AlertDialog.Builder(activity).setTitle(title).setMessage(message).setPositiveButton(android.R.string.ok,null).show());
                }, "save-import").start();
            }).show());
    }
}
