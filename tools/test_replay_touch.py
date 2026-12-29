"""Run the production touch recognizer and DrivingControls routing with synthetic Android events."""
from pathlib import Path
import argparse
import os
import subprocess
import tempfile

EVENT = """package android.view;
public class MotionEvent {
    public static final int ACTION_DOWN=0, ACTION_UP=1, ACTION_MOVE=2, ACTION_CANCEL=3,
        ACTION_POINTER_DOWN=5, ACTION_POINTER_UP=6;
    public int action,index;
    public int[] ids;
    public float x,y,historical=Float.NaN;
    public long time;
    public MotionEvent(int action, long time, float x, float y, int... ids) {
        this.action=action; this.time=time; this.x=x; this.y=y; this.ids=ids; index=ids.length-1;
    }
    public int getActionMasked(){return action;}
    public int getActionIndex(){return index;}
    public int getPointerId(int i){return ids[i];}
    public int getPointerCount(){return ids.length;}
    public int findPointerIndex(int id){for(int i=0;i<ids.length;i++) if(ids[i]==id)return i;return -1;}
    public float getX(int i){return x;}
    public float getY(int i){return y;}
    public int getHistorySize(){return Float.isNaN(historical)?0:1;}
    public float getHistoricalX(int at,int h){return historical;}
    public float getHistoricalY(int at,int h){return y;}
    public long getEventTime(){return time;}
}
"""

CHECK = """package org.splitsecond.port;
import android.view.MotionEvent;
public class ReplayCheck {
    static final class GameActivity {
        static int token;
        static int nativeRaceState(float[] state){
            int i=ImmersiveTouch.OFFER;
            state[i]=token;state[i+1]=.503125f;state[i+2]=111f/720;state[i+3]=170f/1280;state[i+4]=42f/720;
            return 1;
        }
    }
    int width=1280,height=720,VISIBLE=1,sends,forwarded;
    boolean editing, hardwareInput, inGame=true, zones;
    float density=1;
    final InstantReplay replay=new InstantReplay();
    final float[] powerIcons=new float[ImmersiveTouch.STATE];
    void refreshCruise(){}
    int getVisibility(){return VISIBLE;}
    boolean editorMotion(MotionEvent e){return false;}
    boolean immersive(){return zones;}
    boolean immersiveMotion(MotionEvent e){forwarded++; return false;}
    void nativeInstantReplay(int token){if(token!=GameActivity.token || token<=0)throw new AssertionError();sends++;}
    ROUTE
    boolean send(int action,long ms,float x,float y,int... ids){
        return handleTransformedMotion(new MotionEvent(action,ms,x,y,ids));
    }
    void check(boolean yes){if(!yes)throw new AssertionError("case "+checks); checks++;}
    int checks;
    void run(boolean immersive){
        zones=immersive;
        for(int x:new int[]{475,644,813}){
            GameActivity.token++;
            int before=forwarded;
            check(send(0,0,x,111,5)); check(send(1,1,x,111,5));
            check(sends==1 && forwarded==before);
            check(!send(1,2,x,111,5) && sends==1); sends=0;
        }
        check(!send(0,0,644,50,5)); check(!send(0,0,830,111,5));
        GameActivity.token=0; check(!send(0,0,644,111,5)); check(!send(1,1,644,111,5));
        GameActivity.token=6; check(send(0,0,644,111,5));
        GameActivity.token=7; check(send(1,1,644,111,5) && sends==0);
        check(send(0,0,644,111,5)); check(send(1,701,644,111,5) && sends==0);
        check(send(0,0,644,111,5)); check(send(2,10,678,111,5)); check(send(1,20,644,111,5) && sends==0);
        check(send(0,0,644,111,5));
        MotionEvent up=new MotionEvent(1,10,644,111,5); up.historical=777;
        check(handleTransformedMotion(up) && sends==0);
        check(send(0,0,644,111,5)); send(3,10,644,111,5);
        check(!send(1,11,644,111,5) && sends==0);
        check(send(0,0,644,111,5)); replay.clear();
        check(!send(1,11,644,111,5) && sends==0);
        editing=true; check(!send(0,0,644,111,5)); editing=false;
        hardwareInput=true; check(!send(0,0,644,111,5)); hardwareInput=false;
        inGame=false; check(!send(0,0,644,111,5)); inGame=true;
        check(!send(0,0,1150,600,7)); check(send(5,16,640,110,7,3));
        check(!send(2,20,641,109,7,3)); check(send(6,23,642,108,7,3) && sends==1);
        check(!send(1,32,1150,600,7)); sends=0;
        check(send(0,0,644,111,5)); check(!send(2,2,644,111,1)); check(!send(1,10,644,111,5));
        check(sends==0);
    }
    public static void main(String[] args){
        ReplayCheck test=new ReplayCheck();
        test.run(false); test.run(true);
        System.out.println("PASS "+test.checks+" checks, classic and immersive");
    }
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--jdk-bin', type=Path)
    args = parser.parse_args()
    src = args.root / 'android/app/src/org/splitsecond/port'
    code = (src / 'DrivingControls.java').read_text(encoding='utf-8')
    begin = code.index('private boolean handleTransformedMotion(MotionEvent event) {')
    end = code.index('if (immersive()) return immersiveMotion(event);', begin)
    route = code[begin:end] + 'if (immersive()) return immersiveMotion(event); forwarded++; return false; }'
    assert 'replay.clear();' in code.split('void release() {', 1)[1].split('}', 1)[0]
    assert 'nativeInstantReplay(0);' in code.split('void release() {', 1)[1].split('}', 1)[0]
    jdk = args.jdk_bin or Path(os.environ['JAVA_HOME']) / 'bin'
    with tempfile.TemporaryDirectory() as work:
        out = Path(work)
        event = out / 'MotionEvent.java'
        test = out / 'ReplayCheck.java'
        event.write_text(EVENT, encoding='utf-8')
        test.write_text(CHECK.replace('ROUTE', route), encoding='utf-8')
        subprocess.run([jdk/'javac', '-proc:none', '-encoding', 'UTF-8', '-d', out, event, test, src/'InstantReplay.java', src/'ImmersiveTouch.java'],
                       check=True, timeout=40)
        subprocess.run([jdk/'java', '-cp', out, 'org.splitsecond.port.ReplayCheck'], check=True, timeout=20)


if __name__ == '__main__':
    main()
