"""JDK fixture for the production Android menu event producer. Pass a new output directory."""
import argparse
from pathlib import Path
import subprocess

MOTION = """package android.view;
public class MotionEvent {
    public static final int ACTION_DOWN=0, ACTION_MOVE=2, ACTION_UP=1, ACTION_CANCEL=3,
        ACTION_POINTER_DOWN=5, ACTION_POINTER_UP=6;
    public int action,id=4,count=1;
    public float x=1000,y=500;
    public float[] history={};
    public MotionEvent(int a){ action=a; }
    public int getActionMasked(){return action;}
    public int getActionIndex(){return 0;}
    public int getPointerId(int i){return id;}
    public int getPointerCount(){return count;}
    public int findPointerIndex(int p){return p==id?0:-1;}
    public float getX(int i){return x;}
    public float getY(int i){return y;}
    public int getHistorySize(){return history.length;}
    public float getHistoricalX(int i,int h){return history[h];}
    public float getHistoricalY(int i,int h){return y;}
    public long getHistoricalEventTime(int h){return 6+h;}
    public long getEventTime(){return action==ACTION_DOWN?2:10;}
}
"""
LOG = """package android.util;
public class Log { public static int i(String t,String s){return 0;} }
"""
TEST = """package org.splitsecond.port;
import android.view.MotionEvent;
import static android.view.MotionEvent.*;
class TestActivity {
    public void onWindowFocusChanged(boolean focused) {}
}
class GameActivity extends TestActivity {
    static class Stub {
        void requestApplyInsets() {}
        void release() {}
        void stop() {}
    }
    Stub root,drivingControls,vibration,gamepad=new Stub(),secondPad=new Stub();
    int mouseButtons;
    boolean profileClick;
    TouchMenuController touchMenu;
    void immersive() {}
    void nativeRumble(boolean off) {}
    void nativeCancelInput() {}
    // ACTIVITY_METHODS
    static String actions="";
    static java.util.List<String> packets=new java.util.ArrayList<>();
    static int last;
    float density=2.5f;
    GameActivity getResources(){return this;}
    GameActivity getDisplayMetrics(){return this;}
    float pointerX(float a){return a/2000;}
    float pointerY(float a){return a/1000;}
    boolean live;
    boolean menusStarted(){return live;}
    static int nativeUiState(){return 0;}
    static int nativeTouchScene(){return 0;}
    static void nativeGamepad(int m,boolean down){if(down) actions+="P";}
    static void nativeKey(int k,boolean down){throw new AssertionError();}
    static void nativeUiTouch(int a,float x,float y,int ms){
        packets.add("["+a+","+x+","+y+","+ms+"]");
        last=a; a&=15;
        if(a==5 && (x!=.02f || y!=.04f)) throw new AssertionError("slop");
        if(a==1 && ms==6 && x!=.47f) throw new AssertionError("history");
        actions+=a;
        if(a==1) actions+="("+ms+")";
    }
    static void expect(String value){
        if(!actions.equals(value)) throw new AssertionError(actions+" vs "+value);
        actions="";
    }
    static void export(TouchMenuController c,java.io.PrintWriter out,String name,MotionEvent... events) {
        packets.clear();
        for(MotionEvent e:events) c.handleMotion(e);
        out.print((name.equals("diagonal")?"":",")+'"' + name + '"' + ":" + packets);
        actions="";
    }
    public static void main(String[] args) throws Exception {
        GameActivity activity=new GameActivity();
        TouchMenuController c=activity.touchMenu=new TouchMenuController(activity);
        MotionEvent down=new MotionEvent(ACTION_DOWN), up=new MotionEvent(ACTION_UP);
        MotionEvent motion=new MotionEvent(ACTION_MOVE);
        motion.history=new float[]{940,998};
        MotionEvent diagonal=new MotionEvent(ACTION_UP); diagonal.x=964; diagonal.y=524;
        MotionEvent exact=new MotionEvent(ACTION_UP); exact.x=960;
        MotionEvent d1=new MotionEvent(ACTION_DOWN),u1=new MotionEvent(ACTION_UP);
        d1.x=u1.x=1400;
        MotionEvent d2=new MotionEvent(ACTION_DOWN),u2=new MotionEvent(ACTION_UP);
        d2.x=u2.x=1800;
        MotionEvent far=new MotionEvent(ACTION_UP); far.x=600;
        MotionEvent extra=new MotionEvent(ACTION_POINTER_DOWN); extra.count=2;
        try(java.io.PrintWriter out=new java.io.PrintWriter(args[0])) {
            out.print("{");
            export(c,out,"diagonal",down,diagonal);
            export(c,out,"exact",down,exact);
            export(c,out,"history",down,motion,up);
            export(c,out,"two",d1,far);
            export(c,out,"cancel",down,extra,up);
            export(c,out,"fast",d1,u1,d2,u2);
            export(c,out,"pair",d1,u1,d1,u1);
            packets.clear();
            activity.onWindowFocusChanged(false);
            activity.onWindowFocusChanged(true);
            out.print(","+'"'+"loss"+'"'+":"+packets);
            activity.live=true;
            String lost=actions;
            export(c,out,"resume0",down,up);
            export(c,out,"resume1",d1,u1);
            activity.live=false;
            actions=lost;
            out.println("}");
            if(out.checkError()) throw new AssertionError("packet export");
        }
        String loss=actions; actions="";
        c.handleMotion(down); c.handleMotion(motion); c.handleMotion(up); expect("501(6)1(7)1(10)2");
        c.handleMotion(down); c.handleMotion(diagonal); expect("502");
        if(last!=50) throw new AssertionError("diagonal outside marker "+last);
        c.handleMotion(down); c.handleMotion(exact); expect("502P");
        if(last!=18) throw new AssertionError("exact inside marker "+last);
        MotionEvent split=new MotionEvent(ACTION_MOVE); split.x=940;
        c.handleMotion(down); c.handleMotion(split); c.handleMotion(up); expect("501(10)2");
        c.handleMotion(d1); c.handleMotion(u1); c.handleMotion(d1); c.handleMotion(u1); expect("502P502P");
        c.handleMotion(down); c.handleMotion(up); expect("502P");
        for(int action:new int[]{ACTION_CANCEL,ACTION_POINTER_DOWN,ACTION_POINTER_UP,ACTION_MOVE}){
            MotionEvent e=new MotionEvent(action);
            if(action==ACTION_MOVE) e.id=8;
            else if(action!=ACTION_CANCEL) e.count=2;
            c.handleMotion(down); c.handleMotion(e); c.handleMotion(up); expect("503");
        }
        c.handleMotion(down); c.applyNativeScene(7); c.handleMotion(up); expect("503");
        if(!"6".equals(loss)) throw new AssertionError("focus loss after UP sent ["+loss+"]");
        c.handleMotion(down); activity.onWindowFocusChanged(false);
        activity.onWindowFocusChanged(true); c.handleMotion(up); expect("5063");
        System.out.println("Java menu producer packets passed");
    }
}
"""


def activity_fixture(root, integration):
    rel = 'android/app/src/org/splitsecond/port/GameActivity.java'
    activity = root / rel
    if not activity.is_file():
        if not integration:
            raise ValueError('sparse baseline needs --integration')
        activity = integration / rel
    source = activity.read_text(encoding='utf-8')
    methods = []
    heads = ['private void cancelInput() {', '@Override public void onWindowFocusChanged(boolean focused) {']
    if 'private void cancelWindowInput() {' in source:
        heads.append('private void cancelWindowInput() {')
    for head in heads:
        assert source.count(head) == 1
        start = source.index(head)
        methods.append(source[start:source.index('\n    }',start)+6])
    return TEST.replace('// ACTIVITY_METHODS', '\n'.join(methods))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out', type=Path)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--jdk-bin', type=Path)
    parser.add_argument('--integration', type=Path)
    args = parser.parse_args()
    controller = args.root / 'android/app/src/org/splitsecond/port/TouchMenuController.java'
    if not controller.is_file():
        raise ValueError(controller)
    args.out.mkdir(exist_ok=False)
    files = []
    for name, body in [('MotionEvent', MOTION), ('Log', LOG), ('GameActivity', activity_fixture(args.root, args.integration))]:
        path = args.out / (name + '.java')
        path.write_text(body, encoding='utf-8')
        files.append(str(path))
    def tool(name):
        return str(args.jdk_bin / name) if args.jdk_bin else name
    subprocess.run([tool('javac'), '-encoding', 'UTF-8', '-d', str(args.out), str(controller), *files],
                   check=True, timeout=30)
    subprocess.run([tool('java'), '-cp', str(args.out), 'org.splitsecond.port.GameActivity',
                    str(args.out / 'packets.json')],
                   check=True, timeout=30)


if __name__ == '__main__':
    main()
