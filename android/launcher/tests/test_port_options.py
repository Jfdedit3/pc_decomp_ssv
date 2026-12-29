"""Exercise launcher option dependencies and the stock FPS card on the JVM."""
import importlib.util
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

from test_group_ui import method


def check(root, folder):
    android = root.parent
    app = android / "app/src/org/splitsecond/port"
    base = root / "android/src/port/launcher"
    module = importlib.util.spec_from_file_location("launcher", root / "tools/launcher.py")
    launcher = importlib.util.module_from_spec(module)
    module.loader.exec_module(launcher)
    with tempfile.TemporaryDirectory(prefix="port-spec-", dir=folder) as temp:
        built = launcher.prepare(android / "port.json", android / "app/AndroidManifest.xml", Path(temp))
        spec = json.loads((Path(built["assets"]) / "launcher/port.json").read_text(encoding="utf-8"))
    assert spec["app"]["hooks"] == "org.splitsecond.port.LauncherHooks"
    assert spec["app"]["performanceHud"]
    assert [o for o in spec["options"] if o["key"] == "fps_counter"] == [launcher.FPS_COUNTER]
    options = {o["key"]: o for o in spec["options"]}
    online = {k for k, v in options.items() if v.get("section") == "online"}
    assert online == {"online", "online_name", "online_relay", "online_server"}
    assert options["online"]["default"] is False
    for key in online:
        option = options[key]
        assert set(option["hint"]) == set(option["title"]) == set("en ru de pl fr it es tr hu pt cs".split())
        for hint in option["hint"].values():
            assert hint.strip() and not re.search(r"restart|перезапуск|перезапуст|neu start|redémarr|riavvi|reinici", hint, re.I)
    levels = options["graphics_quality"]["choices"]
    assert [row["value"] for row in levels] == ["0", "1", "2", "3"]
    for row in levels:
        assert set(row["hint"]) == set(row["title"]) == set("en ru de pl fr it es".split())

    hooks = (app / "LauncherHooks.java").read_text(encoding="utf-8")
    visible = method(hooks, "@Override public boolean optionVisible(").replace("@Override ", "")
    activity = (base / "LauncherActivity.java").read_text(encoding="utf-8")
    parts_need = method((base / "Spec.java").read_text(encoding="utf-8"), "boolean partsNeed(")
    part_enabled = method((base / "Launch.java").read_text(encoding="utf-8"), "static boolean partEnabled(")
    rows = method(activity, "private void refreshOptions(")
    defaults = (base / "PortHooks.java").read_text(encoding="utf-8")
    default_hud = re.search(r'default boolean performanceHudLast\(\).*', defaults).group()
    port_hud = re.search(r'@Override public boolean performanceHudLast\(\).*', hooks).group()
    hud = rows[rows.index('if (spec.performanceHud &&'):rows.index('else if ("bool".equals(o.type))')]
    assert "!hooks.optionVisible(this, o.key)" in rows and "hooks.compactChoices(o.sectionId)" in rows
    assert "choiceDialog(title, compact ? hint" in rows and "setSingleChoiceItems" in rows
    assert "setCustomTitle" in method((base / "Ui.java").read_text(encoding="utf-8"), "AlertDialog.Builder choiceDialog(")
    toggles = rows.split('else if ("bool".equals(o.type)) {', 1)[1]
    callback = toggles.split("on -> {", 1)[1].split("}));", 1)[0]
    program = """
import java.util.*;
class Context {}
class OptionCheck extends Context {
    static Map<String,String> prefs = new HashMap<>();
    static class PortOptions {
        static String value(Context c, String key) { return prefs.getOrDefault(key, "0"); }
    }
    static class State {
        static int CHOICES;
        static void update(Context c, int source, java.util.function.Consumer<Properties> fn) {}
        static boolean put(Context c, int source, String key, String value) {
            prefs.put(key, value);
            return true;
        }
    }
    static class Texts {
        static int OPTIONS=1, RENDERER=2, TEXTURES=3, PLAY=4, E_SAVE_OPTION=5;
        static int HUD_SETTINGS=6;
        static String t(Context c, int msg) { return msg==HUD_SETTINGS ? "settings" : ""; }
        static String of(Context c, String title) { return title; }
    }
    static class Spec {
        static class Part { String enabledOption=""; }
        static class Distribution { List<Part> parts = new ArrayList<>(); }
        List<Distribution> distributions = new ArrayList<>();
        /* PARTS_NEED */
        boolean performanceHud = true;
        boolean modesNeed(String key) { return false; }
    }
    Spec spec = new Spec();
    static class Option { String key="online", title="FPS"; }
    interface PortHooks { /* DEFAULT_HUD */ }
    static class LauncherHooks implements PortHooks { /* PORT_HUD */ }
    static class HudField {
        static String KEY="mask";
        static int mask(Properties p, String value) { return 0; }
    }
    static class Launch {
        static String option(Context c, Option o) { return "0"; }
        static String option(Context c, String key) { return PortOptions.value(c, key); }
        /* PART_ENABLED */
    }
    static class LinearLayout extends ArrayList<Object> { void addView(Object v) { add(v); } }
    static class Ui {
        static int SECONDARY;
        LinearLayout card(LinearLayout parent) {
            LinearLayout content = new LinearLayout();
            parent.addView(content);
            return content;
        }
        String toggle(String t, String hint, boolean on, java.util.function.Consumer<Boolean> action){ return t; }
        String button(String t, int style, Runnable action) { return t; }
        String buttons(String button) { return button; }
    }
    void hudSettings(String value) {}
    void layout(PortHooks hooks, String expected) {
        Ui ui = new Ui();
        LinearLayout options = new LinearLayout(), card = ui.card(options);
        Option o = new Option();
        o.key = "fps_counter";
        String key = o.key, value = Launch.option(this, o);
        // The generated option sorts ahead of the game's named sections.
        /* HUD_BRANCH */
        card.addView("first");
        card.addView("last");
        assert expected.equals(options.toString()) : options;
    }
    Option o = new Option();
    static String[] fields = {"online_name", "online_relay", "online_server"};
    void note(int section, String text, boolean error) { throw new AssertionError(); }
    int redraws, scans;
    void rescanFiles() { scans++; }
    void refresh(int... sections) {
        assert sections.length == 1 && sections[0] == Texts.OPTIONS;
        redraws++;
        check("1".equals(prefs.get("online")));
    }
    /* VISIBILITY */
    void toggle(boolean on) {
        String key = o.key;
        /* CALLBACK */
    }
    void check(boolean on) {
        assert optionVisible(this, "online");
        for (String key : fields) assert optionVisible(this, key) == on : key;
    }
    public static void main(String[] args) {
        OptionCheck view = new OptionCheck();
        view.layout(new PortHooks(){}, "[[FPS, settings, first, last]]");
        view.layout(new LauncherHooks(), "[[first, last], [FPS, settings]]");
        view.spec.performanceHud = false;
        view.layout(new LauncherHooks(), "[[first, last]]");
        System.out.println("PASS stock FPS toggle and settings after Split/Second options, default order, HUD disabled");
        view.check(false);
        view.toggle(true);
        assert view.redraws == 1;
        prefs.put("online_name","Racer 1");
        prefs.put("online_server","test.invalid");
        prefs.put("online_relay","always");
        Map<String,String> saved = new HashMap<>(prefs);
        view.toggle(false);
        assert view.redraws == 2;
        OptionCheck reopened = new OptionCheck();
        reopened.check(false);
        reopened.toggle(true);
        assert reopened.redraws == 1 && prefs.equals(saved);
        new OptionCheck().check(true);
        assert !reopened.optionVisible(reopened, "shadow_distance");
        prefs.put("graphics_quality","1");
        assert reopened.optionVisible(reopened, "shadow_distance");
        System.out.println("PASS online visibility, toggle refresh, saved values, reopen and shadow settings");
        assert view.scans==0 && reopened.scans==0 : "unrelated switches do not rescan";
        Spec.Distribution game = new Spec.Distribution();
        Spec.Part base = new Spec.Part(), addon = new Spec.Part();
        addon.enabledOption = "dlc";
        game.parts.add(base);
        game.parts.add(addon);
        view.spec.distributions.add(game);
        assert Launch.partEnabled(view, base) && !Launch.partEnabled(view, addon);
        view.o.key = "dlc";
        view.toggle(true);
        assert view.scans==1 && Launch.partEnabled(view, addon);
        view.toggle(false);
        assert view.scans==2 && !Launch.partEnabled(view, addon) && Launch.partEnabled(view, base);
        view.o.key = "online";
        view.toggle(false);
        assert view.scans==2;
        System.out.println("PASS optional game data switches, rescan on change and unconditional base part");
    }
}
"""
    java = Path(os.environ["JAVA_HOME"]) / "bin"
    with tempfile.TemporaryDirectory(prefix="port-options-", dir=folder) as temp:
        path = Path(temp) / "OptionCheck.java"
        program = program.replace("/* DEFAULT_HUD */", default_hud).replace("/* PORT_HUD */", port_hud)
        program = program.replace("/* HUD_BRANCH */", hud)
        program = program.replace("/* PARTS_NEED */", parts_need).replace("/* PART_ENABLED */", part_enabled)
        path.write_text(program.replace("/* VISIBILITY */", visible).replace("/* CALLBACK */", callback), encoding="utf-8")
        subprocess.run([java / "javac.exe", "--release", "8", "-Xlint:-options", "-encoding", "UTF-8", str(path)], check=True)
        subprocess.run([java / "java.exe", "-ea", "-cp", temp, "OptionCheck"], check=True)


if __name__ == "__main__":
    check(Path(__file__).resolve().parents[1], None)
