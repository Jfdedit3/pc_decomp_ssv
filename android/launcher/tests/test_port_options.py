"""Launcher option dependencies, with the real visibility hook and toggle callback."""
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
    options = {o["key"]: o for o in json.loads((android / "port.json").read_text(encoding="utf-8"))["options"]}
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
    rows = method(activity, "private void refreshOptions(")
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
        static boolean put(Context c, int source, String key, String value) {
            prefs.put(key, value);
            return true;
        }
    }
    static class Texts {
        static int OPTIONS=1, RENDERER=2, TEXTURES=3, PLAY=4, E_SAVE_OPTION=5;
        static String t(Context c, int msg) { return ""; }
    }
    static class Spec {
        boolean modesNeed(String key) { return false; }
    }
    Spec spec = new Spec();
    static class Option { String key="online"; }
    Option o = new Option();
    static String[] fields = {"online_name", "online_relay", "online_server"};
    void note(int section, String text, boolean error) { throw new AssertionError(); }
    int redraws;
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
    }
}
"""
    java = Path(os.environ["JAVA_HOME"]) / "bin"
    with tempfile.TemporaryDirectory(prefix="port-options-", dir=folder) as temp:
        path = Path(temp) / "OptionCheck.java"
        path.write_text(program.replace("/* VISIBILITY */", visible).replace("/* CALLBACK */", callback), encoding="utf-8")
        subprocess.run([java / "javac.exe", "--release", "8", "-Xlint:-options", "-encoding", "UTF-8", str(path)], check=True)
        subprocess.run([java / "java.exe", "-ea", "-cp", temp, "OptionCheck"], check=True)


if __name__ == "__main__":
    check(Path(__file__).resolve().parents[1], None)
