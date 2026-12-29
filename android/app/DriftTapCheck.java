package org.splitsecond.port;

public final class DriftTapCheck {
    private static void check(boolean value, String name) {
        if (!value) throw new AssertionError(name);
    }
    private static void lock(GasCruise gas, long now) {
        gas.down(1,now);gas.up(1,now+30,true);gas.down(1,now+100);gas.up(1,now+130,true);
    }
    public static void main(String[] args) {
        for (int pulse : new int[]{80,150,200,220,250,300,400}) {
            DriftTap tap = new DriftTap(pulse);
            check(tap.brake(true,1,1000,true)==1,"immediate brake");
            check(tap.brake(false,1,1020,true)==1,"short tap reaches pulse length");
            check(tap.next(1020)==pulse-20,"pulse deadline");
            check(tap.brake(false,1,1000+pulse,true)==0,"gas may return at pulse end");
            check(tap.blocksHelp(2999) && !tap.blocksHelp(3000),"help waits through drift entry");
            check(tap.next(3000)==0,"no idle timer");
            tap.cancel();
            check(tap.brake(true,0,4000,true)==1,"straight tap brakes");
            check(!tap.blocksHelp(4001),"straight tap does not invent drift");
            int hold=pulse;
            check(tap.brake(true,0,4000+pulse,true)==1,"holding stays continuously on the brake");
            check(tap.brake(true,0,4000+hold,true)==1,"held finger keeps full brake");
            check(tap.brake(true,0,6000,true)==1,"two-second hold still brakes");
            check(tap.brake(false,0,6001,true)==0,"hold release is immediate");
            tap.cancel();tap.brake(true,1,6100,true);tap.brake(true,1,6100+pulse,true);tap.brake(true,1,6700,true);
            check(tap.brake(false,1,6701,true)==0 && !tap.blocksHelp(6702),"a held brake in a corner leaves the help on");
            tap.cancel();tap.brake(true,1,7000,true);
            check(tap.brake(false,1,7020,false)==0 && !tap.blocksHelp(7020),"live disabling cancels pulse");
            check(tap.brake(true,1,7030,false)==1,"disabled preserves held brake");
            tap.brake(true,1,8000,true);tap.cancel();
            check(tap.brake(false,0,8001,true)==0 && tap.next(8001)==0,"pause/cancel clears pulse and timer");
            tap.cancel();tap.apply(true,1,1,9000,true);
            check(tap.lt==1 && tap.rt==0,"touch brake cuts the shared-axis gas");
            tap.apply(false,1,1,9020,true);
            check(tap.lt==1 && tap.rt==0,"pulse survives quick finger release");
            tap.apply(false,1,1,9000+pulse,true);
            check(tap.lt==0 && tap.rt==1,"kept gas returns immediately after pulse");
            tap.apply(false,0,1,9001+pulse,true);
            check(tap.rt==0,"manual layout never invents gas");
            tap.apply(true,1,1,10000,false);
            check(tap.lt==1 && tap.rt==0,"manual brake wins with drift pulses disabled");
            tap.apply(false,1,1,10020,false);
            check(tap.lt==0 && tap.rt==1,"disabled pulse has immediate gas return");
        }
        for (boolean drift : new boolean[]{true,false}) for (int duration : new int[]{20,149,150,151,2000})
            for (float initial : new float[]{0,1}) {
                GasCruise gas=new GasCruise(); DriftTap tap=new DriftTap(150);
                lock(gas,0); check(gas.locked(),"fixture gas latched");
                gas.brakeDown();
                tap.apply(true,1,initial,1000,drift);
                check(tap.lt==1 && tap.rt==0,"braking cuts locked throttle");
                tap.apply(true,1,1,1000+duration,drift);
                check(tap.lt==1 && tap.rt==0 && gas.locked(),"braking preserves lock");
                gas.brakeUp();
                tap.apply(false,gas.locked()?1:0,1,1000+duration,drift);
                boolean pulse=drift && duration<150;
                check(tap.lt==(pulse?1:0) && tap.rt==(pulse?0:1),"return follows pulse or release");
                tap.apply(false,gas.locked()?1:0,1,1000+Math.max(150,duration),drift);
                check(tap.lt==0 && tap.rt==1,"gas restored even when brake precedes steering");
                check(tap.blocksHelp(2000)==pulse,"only drift entry suppresses corner assistance");
                gas.down(2,4100);gas.up(2,4150,true);
                tap.apply(false,gas.locked()?1:0,1,4200,drift);
                check(tap.rt==0,"explicit unlock survives completion");
            }
        String[] languages={"english","russian","german","polish","french","italian","spanish"};
        for(String key:new String[]{"Tap while steering: drift","Tap the touch brake while steering for a short drift pulse."})
            for(String language:languages) {
                String value=PortText.get(language,key,"Русский");
                check(!value.isEmpty(),"translated tap text");
                if(!language.equals("english"))check(!value.equals(key),"tap text follows selected language");
            }
        System.out.println("Drift on tap: pulses, gas return, hold, cooldown, live settings, cruise and translations passed");
    }
}
