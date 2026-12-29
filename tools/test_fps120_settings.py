"""Run the actual display eligibility and stored-value adapter with Android doubles."""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT=Path(__file__).resolve().parents[1]
JAVA=Path(os.environ.get('JAVA_HOME','C:/Portable/jdk-24.0.1'))/'bin'
SOURCE=ROOT/'android/app/src/org/splitsecond/port/Fps120.java'


def check(folder, mutation=''):
    folder.mkdir()
    files={
        'android/content/Context.java': '''package android.content;
public class Context {
 public static final String WINDOW_SERVICE="window";
 public Object getSystemService(String key) {return new android.view.WindowManager();}
}''',
        'android/view/WindowManager.java': '''package android.view;
public class WindowManager { public Display getDefaultDisplay() {return new Display();} }''',
        'android/view/Display.java': '''package android.view;
public class Display {
 public static float[] rates={120}; public static boolean same=true;
 public Mode getMode() {return new Mode(60,true);}
 public Mode[] getSupportedModes() {
  Mode[] modes = new Mode[rates.length];
  for(int i=0;i<rates.length;i++) modes[i]=new Mode(rates[i],same);
  return modes;
 }
 public static class Mode {
  private float hz; private boolean same;
  public Mode(float h,boolean s) {hz=h;same=s;}
  public int getPhysicalWidth() {return same?1920:1280;}
  public int getPhysicalHeight() {return 1080;}
  public float getRefreshRate() {return hz;}
 }
}''',
        'org/splitsecond/port/Check.java': '''package org.splitsecond.port;
import android.view.Display;
public class Check {
 public static void main(String[] args) {
  android.content.Context c=new android.content.Context();
  int[] caps={30,40,45,50,60,75,90,120};
  for(int i=1;i<=200;++i) {
   boolean valid=false;
   for(int cap:caps) if(i==cap) valid=true;
   if(Fps120.allowed(i)!=valid) throw new AssertionError("invalid cap "+i);
  }
  for(float hz:new float[]{60,73.99f,74,75,88.9f,89,89.94f,90,118.9f,119,119.88f,120,144}) {
   for(boolean same:new boolean[]{false,true}) {
    Display.rates=new float[]{hz}; Display.same=same;
    int n=5;
    for(int cap:caps) {
     boolean expected=cap<=60 || (same && hz>=cap-1);
     if(cap>60 && expected) ++n;
     if(Fps120.effective(c,cap)!=(expected?cap:60)) throw new AssertionError("stored "+cap+" at "+hz);
     if(cap>60 && (Fps120.mode(new Display(),cap)!=null)!=expected) throw new AssertionError("mode "+cap);
    }
    if(Fps120.count(c)!=n) throw new AssertionError("display "+hz+" "+same);
    for(int i=0;i<n;++i) {
     if(Fps120.next(c,caps[i],1)!=caps[(i+1)%n]) throw new AssertionError("forward");
     if(Fps120.next(c,caps[i],-1)!=caps[(i+n-1)%n]) throw new AssertionError("reverse");
    }
   }
  }
  Display.same=true;
  Display.rates=new float[]{120,60};
  for(int cap:new int[]{75,90,120}) {
   float selected = Fps120.mode(new Display(),cap).getRefreshRate();
   if(selected!=120 || Fps120.effective(c,cap)!=cap ||
      Fps120.surfaceRate(cap,selected,false)!=120) throw new AssertionError("cap/refresh "+cap);
  }
  Display.rates=new float[]{120,60,180,89.94f};
  if(Fps120.mode(new Display(),90).getRefreshRate()!=89.94f) throw new AssertionError("native 90");
  if(Fps120.mode(new Display(),75).getRefreshRate()!=180) throw new AssertionError("fastest");
  if(Fps120.surfaceRate(60,120,false)!=0 || Fps120.surfaceRate(60,120,true)!=60) throw new AssertionError("old policy");
 }
}'''}
    text=SOURCE.read_text(encoding='utf-8')
    if mutation=='size': text=text.replace('mode.getPhysicalWidth() == current.getPhysicalWidth()', 'true')
    if mutation=='rate': text=text.replace('max + 1f','max + 31f')
    if mutation=='stored': text=text.replace('value > LIMITS[count(context)-1]', 'false')
    if mutation=='panel': text=text.replace('displayRate > 0 ? displayRate : fps','fps')
    files['org/splitsecond/port/Fps120.java']=text
    paths=[]
    for name,value in files.items():
        path=folder/name;path.parent.mkdir(parents=True,exist_ok=True);path.write_text(value,encoding='utf-8');paths.append(str(path))
    subprocess.run([str(JAVA/'javac.exe'),'-encoding','UTF-8','-d',str(folder),*paths],check=True,timeout=40)
    return subprocess.run([str(JAVA/'java.exe'),'-cp',str(folder),'org.splitsecond.port.Check'],capture_output=True,timeout=20).returncode


def run():
    with tempfile.TemporaryDirectory(prefix='fps120-settings-',dir=ROOT/'build') as temp:
        folder=Path(temp)
        assert check(folder/'supported')==0
        for mutation in ('size','rate','stored','panel'):
            assert check(folder/mutation,mutation)!=0,mutation
        activity=(ROOT/'android/app/src/org/splitsecond/port/GameActivity.java').read_text(encoding='utf-8')
    assert 'fpsLimit = Fps120.effective(this, fpsLimit);' in activity
    assert 'fpsLimit = Fps120.effective(this, fpsValue());' in activity
    hooks=(SOURCE.parent/'LauncherHooks.java').read_text(encoding='utf-8')
    assert 'Fps120.effective(context, fps) == fps' in hooks
    assert 'Fps120.next(this, nextFpsLimit, direction)' in activity
    assert 'Fps120.mode(display, fpsValue())' in activity
    assert 'Fps120.surfaceRate(fpsValue(), displayRate, requestDisplay60)' in activity
    assert 'nativeConfigure(fpsValue())' in activity
    assert 'Fps120.count(activity)' in (SOURCE.parent/'OptionActions.java').read_text(encoding='utf-8')
    assert 'if (!fpsConfiguredByLauncher) fpsLimit = profileFpsLimit(fpsLimit);' in activity
    import json
    current=json.loads((ROOT/'android/port.json').read_text(encoding='utf-8'))
    row=next(x for x in current['options'] if x['key']=='fps_limit')
    assert row['default']=='60' and not row['live']
    assert [choice['value'] for choice in row['choices']]==['30','40','45','50','60','75','90','120']
    for choice in row['choices'][5:]:
        assert set(row['choices'][4]['title'])==set(choice['hint'])==set(row['hint'])
        assert all(hint.strip() and '60' not in hint for hint in choice['hint'].values())
    # Test the actual packaged spec. performanceHud injects the stock launcher
    # option during asset generation, after the port's own options are read.
    import importlib.util
    module = importlib.util.spec_from_file_location('launcher', ROOT/'android/launcher/tools/launcher.py')
    launcher = importlib.util.module_from_spec(module)
    module.loader.exec_module(launcher)
    with tempfile.TemporaryDirectory(prefix='fps-hud-', dir=ROOT/'build') as temp:
        built = launcher.prepare(ROOT/'android/port.json', ROOT/'android/app/AndroidManifest.xml', Path(temp))
        spec = json.loads((Path(built['assets'])/'launcher/port.json').read_text(encoding='utf-8'))
        hud = [o for o in spec['options'] if o['key'] == 'fps_counter']
        assert spec['app']['performanceHud'] and hud == [launcher.FPS_COUNTER]
        assert hud[0]['default'] == '0' and set(spec['app']['languages']) <= set(hud[0]['title'])
    print('PASS: default 60, 75/90/120, both menus, native 90 preferred, unsupported displays, stock launcher FPS overlay off by default')


if __name__=='__main__': run()
