"""Run the real arrow-layout, input and menu methods without an Android device."""
import json
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
src = root/'android/app/src/org/splitsecond/port'
drive = (src/'DrivingControls.java').read_text(encoding='utf-8')
activity = (src/'GameActivity.java').read_text(encoding='utf-8')
options = (src/'OptionActions.java').read_text(encoding='utf-8')


def method(source, name):
    start = source.index(name)
    end = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


methods = '\n'.join(method(drive, key) for key in (
    'private boolean automaticArrows(', 'private int steering(', 'static int validLayout(',
    'private boolean immersive(', 'private boolean shown(', 'int currentLayout(',
    'private void buildControls(', 'private void sendState(', 'private void applyTouchBrake(',
    'private boolean cruiseTouch(', 'private void cruiseDown('))
constants = '\n'.join(line for line in drive.splitlines() if 'static final int ' in line and any(
    key in line for key in ('STEERING_STICK =', 'LAYOUT_AUTO =', 'DPAD_UP =', 'START =', 'A = 0x1000',
                           'EN_NORMAL =', 'EN_ALL =', 'IMMERSIVE =', 'IMMERSIVE_TILT =', 'GAS =')))
trigger = method(drive[drive.index('private final class Trigger '):], 'int buttons()')
fixture = r'''
package org.splitsecond.port;
import java.util.*;
class DrivingControls {
    static long now, next;
    static class android {static class os {static class SystemClock {static long uptimeMillis(){return now;}}}}
    static class GamepadInput {static float steering(float v, int sensitivity){return v;}}
    static class Settings {
        Settings edit(){return this;} Settings putInt(String k,int v){return this;} void apply(){}
    }
    static class GameActivity {
        static float steer, brake, gas; static int mask; static boolean digital;
        int turnSensitivity, controlLayout, immersiveSteering, graphicsQuality;
        boolean levelHorizon;
        DrivingControls drivingControls;
        Settings preferences=new Settings();
        static int nativeRaceState(Object ignored){return 1;}
        static void nativeSteeringDigital(boolean value){digital=value;}
        static void nativeController(int b,float x,float y,float a,float c,float l,float r){
            mask=b;steer=x;brake=l;gas=r;
        }
        void onDrivingPause(){}
        CHANGE
    }
    static class PortOptions {static class Row {String key; Row(String k){key=k;}}}
    final GameActivity activity=new GameActivity();
    boolean hasTiltSensor(){return true;}
    WANTED
    class Control {
        int visibleOn=EN_ALL,binding; boolean inUse;
        Control(Object... ignored){}
        void defaultFor(int d,float x,float y,float scale){}
        boolean hidden(){return (visibleOn & (1<<currentLayout()))==0;}
        int buttons(){return 0;}
        int outputButtons(){return buttons();}
    }
    class Arrow extends Control {Arrow(Object... ignored){visibleOn=EN_DRAG;}}
    class Trigger extends Control {
        boolean brake; int slideButtons;
        Trigger(Object... args){brake=(boolean)args[args.length-1];}
        TRIGGER
    }
    class Stick extends Control {float xValue,yValue;Stick(Object... ignored){}}
    class Wheel extends Control {float value;Wheel(Object... ignored){}}
    class Zone extends Control {Zone(Object... ignored){}}
    class Dpad extends Control {Dpad(Object... ignored){}}
    class RectButton extends Control {String drivingText;RectButton(Object... ignored){}}
    class ButtonControl extends Control {ButtonControl(Object... ignored){}}
    class PowerButton extends ButtonControl {PowerButton(Object... ignored){}}
    List<Control> controls=new ArrayList<>();
    Trigger leftTrigger,rightTrigger;Arrow leftArrow,rightArrow;
    Stick leftStick,rightStick; Wheel steeringWheel;
    int controlLayout,steeringMode,split,pulses,editedLayout,lastButtons,brakeHelp;
    boolean editing,hardwareInput,inGame=true,enabled=true,controlsVisible=true,sent,padInUse,gameDrives,tiltCountdown;
    boolean driftEnabled=true,cruiseEnabled=true;
    float tilt=1,steeringDeadZone,lastLeftX,lastLeftY,lastRightX,lastRightY,lastLeftTrigger,lastRightTrigger,viewWidth,viewHeight;
    long sentAt;
    static final int VISIBLE=0;
    GasCruise cruise=new GasCruise(); DriftTap driftTap=new DriftTap(150);
    final Runnable driftTick=this::sendState;
    void removeCallbacks(Runnable f){next=0;}
    void postDelayed(Runnable f,long delay){next=now+delay;}
    void setImmersive(int layout,int steering,boolean horizon,boolean changed){controlLayout=layout;}
    void load(Control c){} void useLayout(int d){} void intoHalf(){} void placeButtons(float a,float b,float c){}
    float dp(float p){return p;} int splitBits(int n){return 0;}
    int getVisibility(){return VISIBLE;} boolean scriptedDrive(){return false;}
    void fallbackButtons(int a,int b){} void sendImmersive(){throw new AssertionError();}
    void release(){throw new AssertionError();} GameActivity getContext(){return activity;}
    float deadZone(float a,float b){return a;}
    CONSTANTS
    METHODS
    static void check(boolean ok){if(!ok)throw new AssertionError();}
    void step(long t,int steer,int lt,int rt,int help){
        now=t;sendState();
        check(GameActivity.steer==steer && GameActivity.brake==lt && GameActivity.gas==rt);
        check(GameActivity.digital && GameActivity.mask==(help<<20));
    }
    void run(){
        activity.drivingControls=this;
        check(validLayout(-1)==IMMERSIVE && validLayout(3)==IMMERSIVE);
        activity.changeControlLayout(-1);check(controlLayout==AUTO_ARROWS);
        activity.changeControlLayout(1);check(controlLayout==IMMERSIVE);
        activity.changeControlLayout(1);check(controlLayout==CLASSIC);
        activity.changeControlLayout(1);check(controlLayout==AUTO_ARROWS);
        for(String key:new String[]{"brake_help","power_icon_tap","driving_enabled"})check(wanted(new PortOptions.Row(key)));
        for(String key:new String[]{"gas_cruise","steering_mode","edit_driving_buttons","tilt_sensitivity","immersive_steering"})
            check(!wanted(new PortOptions.Row(key)));
        for(int mode=0;mode<STEERING_COUNT;mode++){
            steeringMode=mode; buildControls(2424,1080);
            check(!leftArrow.hidden()&&!rightArrow.hidden()&&!leftTrigger.hidden()&&rightTrigger.hidden());
            check(leftStick.hidden()&&steeringWheel.hidden()&&!cruiseTouch());
            check(steeringMode==mode && steering()==STEERING_ARROWS);
        }
        for(int help:new int[]{0,4,1,2,3}){
            brakeHelp=help; step(1000,0,0,1,help);
            leftArrow.inUse=true; step(1010,-1,0,1,help);
            leftTrigger.inUse=true; step(1020,-1,1,0,0);
            leftTrigger.inUse=false; step(1050,-1,1,0,0);check(next==1170);
            step(next,-1,0,1,0);check(next==3020);
            step(next,-1,0,1,help);
            leftArrow.inUse=false;rightArrow.inUse=true;leftTrigger.inUse=true;
            step(3100,1,1,0,0);step(4000,1,1,0,0);
            leftTrigger.inUse=false;step(4001,1,0,1,help);rightArrow.inUse=false;
            driftTap.cancel();
        }
        gameDrives=true;step(5000,0,0,0,0);gameDrives=false;step(5010,0,0,1,3);
        padInUse=true;step(5020,0,0,0,0);padInUse=false;
        enabled=false;step(5030,0,0,0,0);enabled=true;
        driftEnabled=false;leftTrigger.inUse=true;step(5050,0,1,0,0);
        leftTrigger.inUse=false;step(5060,0,0,1,3);
        controlLayout=CLASSIC;steeringMode=STEERING_ARROWS;buildControls(2340,1080);
        check(!rightTrigger.hidden()&&cruiseTouch());step(6000,0,0,0,0);
        cruiseDown(rightTrigger,1,6010);cruise.up(1,6040,true);
        cruiseDown(rightTrigger,1,6100);cruise.up(1,6140,true);step(6150,0,0,1,0);
        cruiseDown(leftTrigger,2,6160);leftTrigger.inUse=true;step(6160,0,1,0,0);
        cruise.brakeUp();leftTrigger.inUse=false;step(6400,0,0,1,0);
        cruiseDown(rightTrigger,1,6410);cruise.up(1,6440,true);step(6440,0,0,0,0);
    }
    public static void main(String[] args){new DrivingControls().run();}
}
'''
fixture = fixture.replace('CHANGE', method(activity,'void changeControlLayout(')).replace(
    'WANTED',method(options,'boolean wanted(')).replace('CONSTANTS',constants).replace(
    'METHODS',methods).replace('TRIGGER',trigger)
spec = json.loads((root/'android/port.json').read_text(encoding='utf-8'))
row = next(r for r in spec['options'] if r['key']=='control_layout')
assert row['default']=='0' and [r['value'] for r in row['choices']]==['0','1','2']
for key in ('title','hint'):
    assert set(row['choices'][2][key])=={'en','ru','de','fr','it','pl','es'}
java = Path('C:/Portable/jdk-24.0.1/bin')
with tempfile.TemporaryDirectory() as work:
    path = Path(work)/'DrivingControls.java'
    path.write_text(fixture, encoding='utf-8')
    subprocess.run([java/'javac.exe','-encoding','UTF-8','-d',work,path,src/'DriftTap.java',src/'GasCruise.java'],check=True)
    subprocess.run([java/'java.exe','-cp',work,'org.splitsecond.port.DrivingControls'],check=True)
print('PASS: layout selection, forced arrows, no gas pedal, manual brake and drift return, assistance, gamepad and classic latch')
