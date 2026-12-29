"""Exercise production editor geometry and preference methods with desktop-only UI/storage fakes."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root/'android/app/src/org/splitsecond/port/DrivingControls.java').read_text(encoding='utf-8')


def block(signature):
    start = source.index(signature)
    opening = source.index('{', start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


methods = '\n'.join(block(name) for name in (
    'private abstract class Control', 'private void load(Control',
    'private void saveDraft(', 'private void copyDraft(', 'private String key(',
    'private void changeDimension(', 'private void changeOpacity(', 'private void resetLayout(',
    'private boolean automaticArrows(', 'private static float clamp('))
fixture = r'''
import java.util.*;
public class EditorCheck {
    static class Canvas {}
    static class RectF {
        float left, top, right, bottom;
        void set(float l, float t, float r, float b) { left=l;top=t;right=r;bottom=b; }
        float width() { return right-left; } float height() { return bottom-top; }
    }
    static class SharedPreferences {
        final Map<String,Object> values = new HashMap<>();
        float getFloat(String k,float d) { return values.containsKey(k)?(Float)values.get(k):d; }
        int getInt(String k,int d) { return values.containsKey(k)?(Integer)values.get(k):d; }
        boolean getBoolean(String k,boolean d) { return values.containsKey(k)?(Boolean)values.get(k):d; }
        boolean contains(String k) { return values.containsKey(k); }
        class Editor {
            Editor putFloat(String k,float v) { values.put(k,v);return this; }
            Editor putInt(String k,int v) { values.put(k,v);return this; }
            Editor putBoolean(String k,boolean v) { values.put(k,v);return this; }
            Editor remove(String k) { values.remove(k);return this; }
        }
    }
    int width=1000,height=600,safeLeft,safeTop,safeRight,safeBottom,steeringMode,editedLayout=2;
    static final int STEERING_TILT=2,NORMAL=0,DRIVING=2,EN_ALL=7,AUTO_ARROWS=2;
    int controlLayout=1;
    static final String[] PREFIXES={"","a_","c_"}, ACTION_NAMES=new String[8];
    static final int[] ACTION_MASKS=new int[8];
    float opacity=.6f; boolean editing=true,floatingSteering=true;
    SharedPreferences preferences=new SharedPreferences();
    RectF traceBounds=new RectF(); List<Control> controls=new ArrayList<>(); Control selected;
    int currentLayout() { return editedLayout; }
    float dp(float v) { return v; } float viewRight() { return width; } float viewBottom() { return height; }
    void invalidate() {}
    class Round extends Control {
        Round(String id) { super(id,500,300); }
        void place() {} void draw(Canvas c) {}
        void baseBounds(RectF r) { r.set(cx-50*scale,cy-50*scale,cx+50*scale,cy+50*scale); }
        boolean baseContains(float x,float y) { return Math.hypot(x-cx,y-cy)<=50*scale; }
    }
    Round add(String id) { Round c=new Round(id); controls.add(c); load(c);c.use(editedLayout);return c; }
    void save() { for(Control c:controls)c.saveIn(editedLayout); saveDraft(preferences.new Editor(),controls); }
    static void near(float a,float b) { if(Math.abs(a-b)>.001f)throw new AssertionError(a+" != "+b); }
    static void yes(boolean v) { if(!v)throw new AssertionError(); }
    void run() {
        preferences.values.put("opacity",.4f); opacity=.4f;
        Round a=add("a"), b=add("b"); near(a.alpha,.4f); near(b.alpha,.4f);
        selected=a; changeDimension(true,.5f); near(a.stretchX,1.5f);near(a.stretchY,1);near(b.stretchX,1);
        changeDimension(false,-.5f); near(a.stretchY,.5f);
        a.bounds(traceBounds);near(traceBounds.width(),150);near(traceBounds.height(),50);
        yes(a.contains(570,300));yes(!a.contains(500,326));
        changeOpacity(-.2f);near(a.alpha,.2f);near(b.alpha,.4f);near(opacity,.4f);
        save(); List<Control> draft=new ArrayList<>(controls);
        controls.clear(); Round restarted=add("a");near(restarted.stretchX,1.5f);near(restarted.stretchY,.5f);near(restarted.alpha,.2f);
        editedLayout=NORMAL; restarted.use(NORMAL);near(restarted.stretchX,1);near(restarted.alpha,.4f);
        selected=restarted;changeDimension(false,.3f);changeOpacity(.3f);save();
        editedLayout=DRIVING;restarted.use(DRIVING);near(restarted.stretchX,1.5f);near(restarted.alpha,.2f);
        // Unsaved changes and reset cannot reach preferences (Cancel reload).
        changeOpacity(.5f);resetLayout();near(restarted.alpha,.6f);near(restarted.stretchX,1);near(restarted.stretchY,1);
        controls.clear();restarted=add("a");near(restarted.alpha,.2f);near(restarted.stretchX,1.5f);
        resetLayout();save();controls.clear();restarted=add("a");near(restarted.alpha,.6f);near(restarted.stretchX,1);
        restarted.use(NORMAL);near(restarted.alpha,.7f);near(restarted.stretchY,1.3f);
        // A steering-profile round trip copies opacity and both axes as well as positions.
        editedLayout=DRIVING;steeringMode=STEERING_TILT;controls.clear();Round tilt=add("a");
        selected=tilt;changeDimension(true,.2f);changeOpacity(.1f);save();
        controls.clear();steeringMode=0;Round normal=add("a");copyDraft(draft,-1);normal.use(DRIVING);
        near(normal.alpha,.2f);near(normal.stretchX,1.5f);near(normal.stretchY,.5f);
        controls.clear();steeringMode=STEERING_TILT;tilt=add("a");near(tilt.stretchX,1.2f);near(tilt.alpha,.7f);
        selected=null;changeOpacity(-.1f);near(tilt.alpha,.6f);
        // A customized classic profile cannot remove, move or rebind the auto layout's only brake.
        steeringMode=0;editing=false;controlLayout=AUTO_ARROWS;
        preferences.values.put("v2_c_lt_hidden",true);
        preferences.values.put("v2_c_lt_binding",6);
        preferences.values.put("v2_c_lt_x",.7f);
        Round fixed=add("lt"); yes(!fixed.hidden() && fixed.binding==0 && !fixed.personalized);
        controlLayout=1;
        Round classic=add("lt"); yes(classic.hidden() && classic.binding==6 && classic.personalized);
        System.out.println("EditorCheck: passed (production methods, fake UI/preferences)");
    }
    public static void main(String[] args) { new EditorCheck().run(); }
'''
java = Path('C:/Portable/jdk-24.0.1/bin')
with tempfile.TemporaryDirectory() as temp:
    src = Path(temp)/'EditorCheck.java'
    src.write_text(fixture + methods + '\n}\n', encoding='utf-8')
    subprocess.run([str(java/'javac.exe'), '-encoding', 'UTF-8', '-d', temp, str(src)], check=True)
    subprocess.run([str(java/'java.exe'), '-cp', temp, 'EditorCheck'], check=True)
