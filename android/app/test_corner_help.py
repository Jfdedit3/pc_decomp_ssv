"""Exercise saved choices and the real activity's profile migration on the PC."""
from pathlib import Path
import json, subprocess, tempfile
root = Path(__file__).resolve().parents[2]
java = Path('C:/Portable/jdk-24.0.1/bin')
with tempfile.TemporaryDirectory() as out:
    source = root/'android/app/src/org/splitsecond/port'
    activity = (source/'GameActivity.java').read_text(encoding='utf-8')
    controls = (source/'DrivingControls.java').read_text(encoding='utf-8')
    assert 'brakeHelp = loadBrakeHelp(preferencesSuffix);' in activity
    assert 'offerCornerHelp' not in controls and 'helpOffer' not in controls
    def method(code, signature):
        begin = code.index(signature)
        return code[begin:code.index('\n    }', begin)+6]
    profile = Path(out)/'ProfileCheck.java'
    profile.write_text('''package org.splitsecond.port;
import java.util.*;
class ProfileCheck {
    static class Prefs {
        Map<String,Object> values = new HashMap<>();
        int getInt(String key,int fallback) {return (int)values.getOrDefault(key,fallback);}
        boolean getBoolean(String key,boolean fallback) {return (boolean)values.getOrDefault(key,fallback);}
        Prefs edit() {return this;}
        Prefs putInt(String k,int v) {values.put(k,v);return this;}
        Prefs putBoolean(String k,boolean v) {values.put(k,v);return this;}
        void apply() {}
    }
    static class Controls {
        boolean inGame=true,sent;
        int brakeHelp,updates;
        void sendState() {++updates;}
''' + method(controls, 'void setBrakeHelp(int value)') + '''
    }
    static final int MODE_PRIVATE=0;
    Map<String,Prefs> files=new HashMap<>();
    Prefs getSharedPreferences(String file,int mode) {return files.computeIfAbsent(file,key->new Prefs());}
    Prefs preferences;
    Controls drivingControls=new Controls();
    int brakeHelp;
''' + method(activity, 'private int loadBrakeHelp(String preferencesSuffix)') + '\n' + method(activity, 'void changeBrakeHelp(int direction)') + '''
    void start(String suffix,int expected) {
        preferences=getSharedPreferences("port"+suffix,0);
        brakeHelp=loadBrakeHelp(suffix);
        drivingControls.setBrakeHelp(brakeHelp);
        if(brakeHelp!=expected || drivingControls.brakeHelp!=expected || preferences.getInt("brakeHelp",0)!=expected) throw new AssertionError(suffix);
    }
    void test() {
        String qa="-userdata-QA";
        getSharedPreferences("port",0).putInt("brakeHelp",4);
        getSharedPreferences("port"+qa,0).putInt("brakeHelp",4);
        getSharedPreferences("corner_help_offer"+qa,0).putInt("cornerHelpOffer",1);
        start(qa,4);
        start("",0);
        changeBrakeHelp(1);
        if(drivingControls.brakeHelp!=4 || drivingControls.updates!=3) throw new AssertionError("manual selection");
        start("",4);
        changeBrakeHelp(-1);
        start("",0);
        start(qa,4);
        start("-userdata-clean",0);
    }
    public static void main(String[] args) {new ProfileCheck().test();}
}
''', encoding='utf-8')
    subprocess.run([str(java/'javac.exe'), '-encoding', 'UTF-8', '-d', out, str(source/'CornerHelp.java'), str(profile), str(root/'android/app/CornerHelpCheck.java')], check=True)
    subprocess.run([str(java/'java.exe'), '-cp', out, 'org.splitsecond.port.CornerHelpCheck'], check=True)
    subprocess.run([str(java/'java.exe'), '-cp', out, 'org.splitsecond.port.ProfileCheck'], check=True)
spec = json.loads((root/'android/port.json').read_text(encoding='utf-8'))
option = next(o for o in spec['options'] if o['key'] == 'brake_help')
assert option['default'] == '0'
assert [c['value'] for c in option['choices']] == ['0','4','1','2','3']
assert set(option['choices'][1]['title']) == {'en','ru','de','pl','fr','it','es'}
print('corner help: shipped option default, choice order and seven translations passed')
