"""Production 120 Hz wrappers with the game's x86 rewind ring (Unicorn).

The fixture follows 4B5080 -> 4B2760 -> 7BBF50 -> director -> 7BB8D0,
including consume during playback. Leaf physics/UI calls are deterministic.
Independent findings 2..11 seed an existing epoch so finding 1 cannot mask them.
"""
import ctypes as C
from pathlib import Path
import json
import re
import subprocess
import tempfile
from test_fps_regressions import ROOT, CLANG, build as build_old, off_sequence
from test_fps120_ring import Ring


def body(source, name):
    m = re.search(r'(?:void|unsigned|int|float) '+name+r'\([^\n]*\) \{[^\n]*\}', source)
    if not m:
        m = re.search(r'(?:void|unsigned|int|float) '+name+r'\([^\n]*\)\s*\{.*?^}', source, re.M | re.S)
    assert m, name
    return m.group()


def build(folder, revision='current', mutation=''):
    source = ((ROOT/'android/host/fps_unlock.c').read_text() if revision == 'current' else
              subprocess.check_output(['git','show',revision+':android/host/fps_unlock.c'],cwd=ROOT,text=True))
    fixture = (ROOT/'tools/test_fps_regressions.c').read_text().split('/* PRODUCTION */')[0]
    fixture = re.sub(r'uint32_t ss_port_qa_value\(int n\) \{[^\n]*\}', 'uint32_t ss_port_qa_value(int);', fixture)
    for name in ('local_race','fast_present','fast_clock_eligible','fast_eligible','fractional_frame',
                 'port_fps_target','port_fps_scheduler_active'):
        fixture = re.sub(r'(?:static )?'+re.escape(body(fixture,name)), '', fixture)
    for declaration in ('static int fps_target=60,fast_epoch,fast_effective,fast_cadence,fast_grants,fast_step;',
                        'static uint32_t fast_controller;','static uint32_t controller,final_ticks,fast_play_units,replay_batch_stack;',
                        'static uint64_t fast_frame_origin;'):
        fixture = fixture.replace(declaration,'')
    fixture = fixture.replace('int void_net_session_active(void) {return 0;}', 'static int network;\nint void_net_session_active(void) {return network;}')
    fixture = fixture.replace('int ss_online_active(void) {return 0;}', 'static int online;\nint ss_online_active(void) {return online;}')
    parts = [(ROOT/'android/host/fps_time.h').read_text(), '''
#define atomic_fetch_add_explicit(p,v,o) (*(p)+=(v))
static int fps_target,fast_epoch,fast_effective,fast_cadence,fast_grants,fast_step;
static uint32_t controller,final_ticks,clock_ticks,fast_play_units,fast_controller,replay_batch_stack;
static uint64_t fast_frame_origin;
static float counter_phase[2];
static unsigned race_arg_current,race_calls,race_arg_sum,race_final_sum,race_frames,race_overridden,race_d644,race_final_frame;
static unsigned ai_calls,ai_skips;
static int steps_off;
static int host_ticks,ai_gate_low;
#define UINT32_MAX 0xFFFFFFFFu
static int void_vm_readable(uint32_t p,unsigned n) {return p && p<sizeof memory && n<=sizeof memory-p;}
static int local_race(void);
static int fast_eligible(uint32_t ctrl);
static void fast_present(int race_picture,int slowmo);
static void fractional_frame(unsigned ticks);
static void void_machine_enter(void) {}
static void void_machine_leave(void) {}
''', source[source.index('struct timeline_phase {'):source.index('void ss_fps_start(')],
source[source.index('struct ai_phase {'):source.index('int port_fps_scheduler_active(void);')]]
    names = ('port_fps_target','port_fps_scheduler_active','set_mode','port_fps_set_target','local_race','port_fps_effective',
             'fast_clock_eligible','fast_eligible','port_fps_slowmo_mark','fractional_frame','port_fps_race_final',
             'port_fps_present','ss_fps_controller','ss_fps_start','ss_fps_timeline','ss_fps_director','fast_present',
             'ss_fps_race','ss_fps_pause','port_fps_scene','port_fps_rebase','ss_fps_counter_step','ai_gate_active',
             'port_fps_skip_ai','port_fps_ai_result','ss_fps_replay','ss_fps_replay_consume')
    if revision == '45cef25':
        parts.append('static int fast_failed; static uint64_t fast_window_ns; static unsigned fast_window_frames;')
    for name in names:
        parts.append(body(source,name))
    cheats=(ROOT/'android/host/port_cheats.c').read_text()
    parts.extend([body(source,'ss_fps_step_scale'), body(source,'above30'), body(source,'ss_fps_engine_sound'),
                  '#define GUEST_USER_TOP sizeof(memory)\n#define atomic_int int\n'
                  'static void port_power_cheat_set_enabled(int on) {(void)on;}',
                  cheats[cheats.index('static atomic_int speed_percent'):]])
    for name in ('ss_fps_screen','ss_fps_replay_pose'):
        parts.append(body(source,name) if 'void '+name+'(' in source else 'void '+name+'(void (*f)(void)) { f(); }')
    parts.append(body(source,'ss_fps_rewind_scale') if 'float ss_fps_rewind_scale(' in source else 'float ss_fps_rewind_scale(void) {return 1;}')
    code = '#define _Thread_local\n'+fixture+'\n'+'\n'.join(parts)+r'''
static void noop(void) {}
static unsigned total_ai,total_timeline,total_effects,slow,paused,restarting,director_count;
static float realtime,screen_time,pose_inverse;
static unsigned engine_calls;
static float scaled_seconds;
static unsigned shot_count, shot_args[512][3];
API unsigned shots(void) {return shot_count;}
API unsigned shot(unsigned i,unsigned j) {return shot_args[i][j];}
static void engine_leaf(void) { ++engine_calls; g_esp+=16; }
API void speed120(int percent) { ss_port_cheats_set(0,percent,0,0); }
API unsigned engine120(void) { return engine_calls; }
API float scaled120(void) { return scaled_seconds; }
typedef unsigned (*ring_fn)(unsigned);
static ring_fn allocate_ring,consume_ring,start_ring;
API void bind_ring(ring_fn a,ring_fn c,ring_fn s) {allocate_ring=a;consume_ring=c;start_ring=s;}
API unsigned get32(unsigned p) {return MEM32(p);}
API void put32(unsigned p,unsigned v) {MEM32(p)=v;}
static void timeline_leaf(void) {total_timeline+=MEM32(g_esp+4);++total_effects;}
static void replay_tick_leaf(void) {g_eax=allocate_ring(MEM32(g_esp+4));}
static void consume_leaf(void) {consume_ring(0);}
static void screen_leaf(void) {screen_time+=MEMF(g_esp+4);}
static void pose_leaf(void) {pose_inverse=MEMF(g_esp+12);}
static void start_leaf(void) {
    MEMF(controller+0x1A740)=0;MEM32(0x72000)=0;start_ring(0);
}
static void race_leaf(void) {
    g_ecx=0x2000;ss_fps_replay(replay_tick_leaf);
    unsigned n=g_eax;
    if(replay_batch_stack && MEM32(0x2100) && shot_count<512) {
        shot_args[shot_count][0]=n;
        shot_args[shot_count][1]=MEM32(replay_batch_stack+4);
        shot_args[shot_count][2]=MEM32(replay_batch_stack+16);
        ++shot_count;
    }
    director_count=MEM32(0x2128);
    if(!paused) {g_ecx=0x10000;ss_fps_director(noop);}
    for(unsigned i=0;i<n;++i) {
        g_ecx=0x2000;ss_fps_replay_consume(consume_leaf);
    }
    realtime+=MEM32(g_esp+16)*step_scale/60.0f;
    /* The original 004AF9DD/004AF9F0 choose a slow or fast scale for each physics tick. */
    float factor=1.0f;
    if(ss_port_qa_value(1) || ss_port_qa_value(2)) {
        unsigned bits=ss_port_qa_value(ss_port_qa_value(1)?3:4);
        memcpy(&factor,&bits,sizeof factor);
    }
    scaled_seconds+=n*factor/60.0f;
    uint32_t result;
    if(!port_fps_skip_ai(0x80000,&result)) {
        ++total_ai;port_fps_ai_result(0x80000,total_ai);
    }
    g_ecx=0x50000;MEM32(g_esp+4)=n;ss_fps_timeline(timeline_leaf);
    if(MEM32(0x2100)) {MEMF(g_esp+12)=60;ss_fps_replay_pose(pose_leaf);}
}
static void frame_leaf(void) {
    unsigned raw=MEM32(g_esp+4),n=raw;
    if(slow) {port_fps_slowmo_mark();n=1;}
    port_fps_race_final(n);
    MEMF(controller+0x1A740)+=n/60.0f;
    if(restarting) {restarting=0;ss_fps_start(start_leaf);}
    g_esp=0x1100;MEM32(g_esp+4)=n;MEM32(g_esp+16)=raw;
    g_ecx=controller;ss_fps_race(race_leaf);
    MEMF(g_esp+4)=raw/60.0f;ss_fps_screen(screen_leaf);
    g_esp=0x1000;
}
API void reset120(int cap,int scope) {
    memset(memory,0,sizeof memory);memset(timelines,0,sizeof timelines);
    memset(counter_phase,0,sizeof counter_phase);
    fps_target=target=cap;fast_epoch=fast_effective=fast_cadence=fast_grants=0;
    controller=0;half_step=0;step_scale=1;
    network=scope==3;online=scope==4;
    MEM32(0xD584B8)=0x3000;MEM32(0x3008)=scope==3?2:1;
    MEM32(0xD621A4)=scope==2?2:1;MEM32(0xD644F4)=0x2000;
    MEM32(0x10014)=0x60000;MEM32(0x600E4)=0x71000;MEM32(0x601A8)=0x2000;
    MEM32(0x71000)=0xBA9A8C;MEM32(0x71024)=0x72000;MEM32(0x72000)=0xBAA08C;
    if(scope==0) MEM32(0x72000)=0;
    if(scope==5) MEM32(0x2100)=1;
    if(scope==6) MEM8(0x10000+0x1A745)=1;
    if(scope==7) {
        MEM32(0x601DC)=0x100000;MEM8(0x11AAD8)=1;
        MEM32(0x100000)=1;MEM32(0x11A030)=1;
    }
    if(scope==8) MEM32(0x3008)=4;
    if(scope==9) MEM8(0xD644C8)=1;
    if(scope==10) MEM32(0x72000)=0xBAA0C4;
    if(scope==11) {MEM32(0xD5A170)=0x73000;MEM32(0x73008)=2;}
    g_ecx=0x10000;g_esp=0x1000;ss_fps_start(noop);
    fake_now=1000000000;previous_present_ns=fake_now;clock_valid=1;tick_balance=0;
    present_ticks=1;smooth_slowmo=1;active=1;
    simulation_ticks=game_half_ticks=tick_clock=0;
    speed120(100);engine_calls=0;scaled_seconds=0;shot_count=0;
    total_ai=total_timeline=total_effects=slow=restarting=0;paused=scope==0;
    realtime=screen_time=pose_inverse=0;
    memset(cars,0,sizeof cars);ai_calls=ai_skips=0;
    MEM32(0x80018)=0x81000;MEM32(0x81000)=0x82000;
    MEM32(0x82028)=0x83000;MEM32(0x83054)=0x84000;
    slowmo_previous=slowmo_frame=smooth_picture=fractional_picture=replay_hold_frame=0;
    log_lines=0;
}
API void established120(void) {
    fast_epoch=fast_effective=fast_grants=1;fast_controller=0x10000;MEMF(0xC5C0DC)=125;
}
API unsigned picture120(unsigned ns,int slow_motion) {
    slow=slow_motion;
    g_ecx=0x10000;g_esp=0x1000;MEM32(g_esp+4)=present_ticks;
    ss_fps_controller(frame_leaf);fake_now+=ns;port_fps_present();
    g_ecx=0x90000;g_esp=0x1200;ss_fps_engine_sound(engine_leaf);
    return (unsigned)game_half_ticks;
}
API unsigned decisions(void) {return total_ai;}
API unsigned timeline(void) {return total_timeline;}
API unsigned effects120(void) {return total_effects;}
API unsigned effective120(void) {return port_fps_effective();}
API unsigned grant120(void) {return present_ticks;}
API unsigned duration120(void) {return MEM32(0x2130);}
API unsigned epoch120(void) {return fast_epoch;}
API unsigned director120(void) {return director_count;}
API float rewind_rate120(void) {return MEMF(0xC5C0DC);}
API void smooth120(unsigned on) {smooth_slowmo=on;}
API unsigned wall120(void) {return (unsigned)(fake_now/1000000);}
API void end120(void) {port_fps_scene(2);}
API unsigned phase120(void) {return (unsigned)(timelines[0].remainder*4);}
API float clock120(void) {return MEMF(0x10000+0x1A740);}
API float realtime120(void) {return realtime;}
API float screen120(void) {return screen_time;}
API float inverse120(void) {return pose_inverse;}
API float moving120(unsigned ticks) {return ticks/60.0f*ss_fps_rewind_scale();}
API void restart120(void) {restarting=1;MEM32(0xD5A170)=0x73000;MEM8(0x73010)=1;}
API void resume120(void) {fake_now+=10000000000ULL;port_fps_rebase();}
API void mode120(unsigned cap) {port_fps_set_target(cap);}
API void forced_mode120(unsigned cap) {fps_target=target=cap;}
static unsigned steering_seen;
static void steering_leaf(void) {
    steering_seen=MEMF(0x63124)==6 && MEMF(0x65124)==10 && MEMF(0x67CAC)==14;
}
API unsigned steering120(unsigned invalid) {
    g_ecx=controller=0x10000;MEM32(g_ecx+0x14)=0x60000;
    MEM32(0x60050)=0x61000;MEM32(0x61084)=2;
    MEM32(0x61004)=0x63000;MEM32(0x61008)=0x65000;
    MEM32(0x634E0)=MEM32(0x654E0)=0xC35F44;
    MEM32(0x634E8)=MEM32(0x654E8)=0xC35F34;
    MEM32(0x63000)=MEM32(0x65000)=0x66C00;
    MEM32(0x63550)=MEM32(0x65550)=0x67AA0;
    MEMF(0x63124)=3;MEMF(0x65124)=5;MEMF(0x67CAC)=7;
    /* A real HandlingModifierBox vector beside the actual physics slots. */
    MEM32(0x6009C)=0x68000;MEM32(0x68004)=1;MEM32(0x68008)=0x68100;MEM32(0x68100)=0x68200;
    MEMF(0x68324)=9;MEM32(0x68750)=0x69000;MEMF(0x6920C)=11;
    if(invalid==1) MEM32(0x654E0)=0;
    if(invalid==2) MEM32(0x61084)=33;
    if(invalid==3) MEM32(0x61008)=0xDFFFF0;
    if(invalid==4) MEM32(0x65550)=0xDE0000;
    if(invalid==5) MEM32(0x61084)=3;
    fast_step=1;step_scale=.5f;ss_fps_race(steering_leaf);fast_step=0;step_scale=1;
    return steering_seen==!invalid && MEMF(0x63124)==3 && MEMF(0x65124)==5 &&
           MEMF(0x67CAC)==7 && MEMF(0x68324)==9 && MEMF(0x6920C)==11;
}
'''
    if mutation:
        substitutions = {
            'arm': ('if (!fast_epoch) {','if (0) {'),
            'consume': ('&& !MEM32(manager + 0x100)', ''),
            'whole': ('MEM32(g_esp + 16) = (MEM32(g_esp + 16) + 1) / 2;', 'MEM32(g_esp + 16) = MEM32(g_esp + 16);'),
            'screen': ('if (fast_step) MEMF(g_esp + 4) *= step_scale == 1.0f ? 0.5f : step_scale;', ''),
            'pose': ('MEMF(g_esp + 12) /= step_scale;', 'MEMF(g_esp + 12) *= 1;'),
            'background': ('previous_present_ns = void_perf_now_ns();', ''),
            'camera': ('MEM32(replay_batch_stack + 4) = final_ticks;', ''),
        }
        before,after=substitutions[mutation];assert before in code;code=code.replace(before,after)
    path=folder/(revision+'-'+mutation or 'current');path=path.with_suffix('.c');path.write_text(code)
    obj,dll=path.with_suffix('.obj'),path.with_suffix('.dll')
    subprocess.run([str(CLANG),'--target=x86_64-pc-windows-msvc','-O2','-fno-builtin','-c',str(path),'-o',str(obj)],check=True,timeout=40)
    subprocess.run([str(CLANG.with_name('ld.lld.exe')),'-flavor','link','/dll','/noentry','/nodefaultlib',str(obj),'/out:'+str(dll)],check=True,timeout=20)
    return Harness(C.CDLL(str(dll)))


class Harness:
    def __init__(self, dll):
        self.dll=dll
        dll.get32.restype=C.c_uint
        dll.put32.argtypes=[C.c_uint,C.c_uint]
        for name in ('clock120','rewind_rate120','realtime120','screen120','inverse120','moving120','scaled120'):
            getattr(dll,name).restype=C.c_float
        dll.picture120.argtypes=[C.c_uint,C.c_int]
        self.callback_errors=[]
        self.ring=Ring(ROOT/'generated/input/SplitSecond.clean.exe')
        callback=C.CFUNCTYPE(C.c_uint,C.c_uint)
        self.callbacks=[callback(lambda n:self.safe_invoke(0x7BBF50,n)),
                        callback(lambda n:self.safe_invoke(0x7BB8D0)),callback(lambda n:self.safe_invoke(0x7BB8B0))]
        dll.bind_ring(*self.callbacks)

    def __getattr__(self,name):
        return getattr(self.dll,name)

    def safe_invoke(self, address, *args):
        try: return self.invoke(address,*args)
        except Exception as error:
            self.callback_errors.append(error)
            return 0

    def picture120(self, ns, slow):
        value=self.dll.picture120(ns,slow)
        if self.callback_errors: raise AssertionError(self.callback_errors)
        return value

    def sync(self, to_game):
        for offset in range(0,0x134,4):
            at=self.ring.manager+offset
            if to_game: self.ring.w32(at,self.dll.get32(at))
            else: self.dll.put32(at,self.ring.r32(at))

    def invoke(self, address, *args):
        self.sync(True)
        result=self.ring.call(address,*args)
        self.sync(False)
        return result

    def reset120(self,cap,scope=1,established=False):
        self.callback_errors.clear()
        self.dll.reset120(cap,scope);self.ring.reset();self.sync(False)
        if scope==5:
            for i in range(60): self.invoke(0x7BBF50,1);self.invoke(0x7BB8D0)
            self.replay120(1)
        if established: self.dll.established120()

    def replay120(self,slow):
        self.invoke(0x7BBEC0,40);self.invoke(0x7BB890,1);self.invoke(0x7BB8A0,slow)


def arm(lib):
    lib.reset120(120)
    for i in range(4): lib.picture120(8333333,0)
    assert lib.director120()>0 and lib.epoch120()==1 and lib.effective120()==120


def steering(lib):
    for invalid in range(6):
        lib.reset120(120,established=True)
        assert lib.steering120(invalid)==1,invalid


def record(lib):
    for i in range(60): lib.picture120(8333333,0)


def consume(lib):
    for slow in (0,1):
        lib.reset120(120,established=True);record(lib);lib.replay120(slow)
        for i in range(100):
            lib.picture120(16666667,slow)
            if not lib.get32(0x2100): break
        else: raise AssertionError('playback stuck on first record')


def playback_speed(lib):
    for slow in (0,1):
        lib.reset120(120,established=True);record(lib)
        lib.picture120(16666667,0);lib.replay120(slow)
        start=lib.wall120()
        for i in range(40 if slow else 20): lib.picture120(16666667,slow)
        seconds=(lib.wall120()-start)/1000
        assert abs(seconds-(2/3 if slow else 1/3))<.025,(slow,seconds)
        # The real ring has consumed the requested 40 units at the 60 Hz display cap.
        assert lib.get32(0x212C)>=lib.get32(0x2128)-2,(slow,lib.get32(0x212C),lib.get32(0x2128))
    for slow in (0,1):
        lib.reset120(120,established=True)
        for i in range(60):
            lib.invoke(0x7BBF50,4)
            for k in range(4): lib.invoke(0x7BB8D0)
        lib.picture120(16666667,0);lib.replay120(slow)
        start=lib.wall120()
        for i in range(40 if slow else 10): lib.picture120(16666667,slow)
        seconds=(lib.wall120()-start)/1000
        assert abs(seconds-(2/3 if slow else 1/3))<.035,(slow,seconds)


def restart(lib):
    lib.reset120(120,established=True);record(lib)
    assert lib.clock120()>.4
    lib.restart120();lib.picture120(8333333,0)
    assert lib.clock120()==0,lib.clock120()
    assert lib.epoch120()==0 and lib.rewind_rate120()==62.5


def slow_realtime(lib):
    lib.reset120(120,established=True);lib.smooth120(0)
    start=lib.wall120()
    for i in range(120): lib.picture120(8333333,1)
    seconds=(lib.wall120()-start)/1000
    assert abs(lib.realtime120()/seconds-1)<.02,(lib.realtime120(),seconds)
    assert abs(lib.clock120()/seconds-.5)<.02
    assert abs(lib.screen120()/seconds-1)<.02
    base=lib.ring.r32(0x211C);first=lib.ring.r32(0x2124);count=lib.ring.r32(0x2128)
    end=base+((first+count-1)%360)*12
    assert abs((lib.ring.r32(end+4)+lib.ring.r32(end+8))/120-seconds)<.04


def screen(lib):
    lib.reset120(120,established=True)
    for i in range(120): lib.picture120(8333333,0)
    assert abs(lib.screen120()-1)<.02,lib.screen120()


def moving(lib):
    lib.reset120(120,established=True)
    assert abs(lib.moving120(120)-1)<1e-5


def pose(lib):
    lib.reset120(120,established=True);record(lib);lib.replay120(0)
    lib.picture120(16666667,0)
    assert lib.inverse120()==120,lib.inverse120()


def background(lib):
    lib.reset120(120,established=True)
    for i in range(7*60):
        lib.picture120(16666667,0)
        assert lib.effective120()==120
    for i in range(2):
        before=lib.clock120()
        lib.resume120()
        lib.picture120(8333333,0)
        assert lib.effective120()==120 and lib.grant120()<=2
        assert 0<lib.clock120()-before<.025


def mode(lib):
    lib.reset120(120,established=True);lib.mode120(60)
    assert lib.effective120()==120
    lib.forced_mode120(60);lib.end120()
    assert lib.epoch120()==0 and lib.rewind_rate120()==62.5
    lib.reset120(120,established=True);lib.forced_mode120(60)
    for i in range(5): lib.picture120(16666667,0)
    assert lib.grant120()==1


def sustained_load(lib):
    # A Present grants ticks for the NEXT picture. Include that pending
    # grant when comparing elapsed wall time across changes of render rate.
    for cap in (75,90,120):
        for slow,scale in ((0,2),(1,1)):
            lib.reset120(cap,established=True)
            for i in range(5): units=lib.picture120(10**9//cap,slow)
            for hz,seconds in ((47,12),(22,7),(cap,2)):
                origin=units+scale*lib.grant120()
                wall,ai,engine=lib.wall120(),lib.decisions(),lib.engine120()
                for i in range(seconds*hz):
                    units=lib.picture120((i+1)*10**9//hz-i*10**9//hz,slow)
                    assert lib.effective120()==cap and lib.epoch120()==1,(cap,hz,i)
                    assert 1<=lib.grant120()<=8
                assert lib.wall120()-wall==seconds*1000
                ticks=units+scale*lib.grant120()-origin
                assert abs(ticks-seconds*120*scale)<=scale,(cap,hz,slow,ticks)
                assert abs(lib.clock120()-units/240)<.003
                assert abs(lib.scaled120()-units/240)<.003
                assert lib.timeline()==units//4
                # The guest calls the AI and engine at most once per picture.
                expected=seconds*min(15*scale,hz)
                assert abs(lib.decisions()-ai-expected)<=2,(cap,hz,slow,ai,lib.decisions())
                assert abs(lib.engine120()-engine-expected)<=2
            # At 10 FPS the eight-tick safety cap is reached. The bounded
            # 75 ms credit must drain on recovery without a permanent cap.
            for i in range(100):
                units=lib.picture120(100_000_000,slow)
                assert lib.grant120()==8 and lib.effective120()==cap
            origin=units+scale*lib.grant120()
            for i in range(cap):
                units=lib.picture120((i+1)*10**9//cap-i*10**9//cap,slow)
                assert lib.effective120()==cap and lib.grant120()<=8
            assert abs(units+scale*lib.grant120()-origin-129*scale)<=scale
            assert lib.grant120()<=2 and lib.timeline()==units//4
    print('PASS: 75/90/120 remain selected through 47, 22 and 10 FPS, normal/slow clocks, AI, engine, bounded recovery')


def timing(lib):
    lib.reset120(120)
    for i in range(4): lib.picture120(8333333,0)
    origin=lib.picture120(8333333,0);elapsed=0
    first_clock=lib.clock120();first_ai=lib.decisions();first_timeline=lib.timeline()
    for i in range(10000):
        ns=(i+1)*10**9//120-i*10**9//120+(1000000 if i%2 else -1000000)
        elapsed+=ns;units=lib.picture120(ns,0)
    assert abs((units-origin)/4-elapsed*60/1e9)<1,(units,elapsed)
    assert abs(lib.decisions()-(units+7)//8)<=1,(lib.decisions(),units)
    assert lib.timeline()==units//4,(lib.timeline(),units)
    assert abs(lib.clock120()-units/240)<.02,(lib.clock120(),units/240)
    fast_ai=lib.decisions()-first_ai;fast_time=lib.timeline()-first_timeline
    lib.reset120(60)
    for i in range(5): lib.picture120(16666667,0)
    first_ai=lib.decisions();first_timeline=lib.timeline()
    for i in range(5000): lib.picture120((i+1)*10**9//60-i*10**9//60,0)
    assert lib.decisions()-first_ai==fast_ai,(lib.decisions()-first_ai,fast_ai)
    assert abs(lib.timeline()-first_timeline-fast_time)<=1


def speed_and_sound(lib):
    # Equal wall time. Compare the production speed-selector and audio-thread
    # engine history gate after the scheduler has settled.
    for slow in (0,1):
        for speed in (25,50,100,160):
            for hz in (60,75,90,120):
                lib.reset120(hz)
                lib.speed120(speed)
                for i in range(8):lib.picture120(round(1e9/hz),slow)
                start=lib.scaled120()
                engine=lib.engine120()
                for i in range(hz):lib.picture120((i+1)*10**9//hz-i*10**9//hz,slow)
                actual=lib.scaled120()-start
                expected=speed/100*(.5 if slow else 1)
                assert abs(actual-expected)<.0001,(hz,slow,speed,actual,expected)
                assert lib.engine120()-engine==(15 if slow else 30),(hz,slow,speed,lib.engine120()-engine)
    print('PASS: 60/75/90/120 equal speed at 25/50/100/160 percent, engine updates 30/s normal and 15/s slow')


def intermediate(lib):
    for cap in (75,90):
        lib.reset120(60)
        lib.mode120(cap)
        assert lib.effective120()==60
        # A 120 Hz panel repeats each picture for 1 or 2 refreshes.
        # Use the actual 120 Hz refresh boundaries to include that jitter.
        for i in range(7*cap):
            units=lib.picture120(((i+1)*120//cap)*10**9//120-(i*120//cap)*10**9//120,0)
        assert lib.effective120()==cap,cap
        assert abs(lib.clock120()-7)<.025 and abs(units/240-7)<.025,(cap,units,lib.clock120())
        assert abs(lib.timeline()-420)<=1 and abs(lib.decisions()-210)<=1,(cap,lib.timeline(),lib.decisions())
        assert abs(lib.engine120()-210)<=1,(cap,lib.engine120())
        for slow in (0,1):
            lib.reset120(cap)
            for i in range(cap):
                lib.picture120((i+1)*10**9//cap-i*10**9//cap,0)
            lib.replay120(slow)
            start=lib.wall120()
            for i in range(100):
                lib.picture120(16666667,slow)
                if not lib.get32(0x2100): break
            else: raise AssertionError(('stuck',cap,slow))
            seconds=(lib.wall120()-start)/1000
            assert abs(seconds-(2/3 if slow else 1/3))<.055,(cap,slow,seconds)
        for scope in (0,2,3,4,5,6,7,8,9,10,11):
            lib.reset120(cap,scope)
            for i in range(4): lib.picture120(16666667,0)
            assert lib.effective120()==60,(cap,scope)
    print('PASS: 75/90 on 120 Hz, 7 s clocks, AI, replay and slow replay, 60 Hz scope guards')


def camera_step(ring, ticks, first, fourth):
    """Run the game's integer dt ratio and camera pre-roll loop with a bounded instruction count."""
    import struct
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import (UC_X86_REG_EIP,UC_X86_REG_ESP,UC_X86_REG_EBP,
                                   UC_X86_REG_EBX,UC_X86_REG_ESI,UC_X86_REG_XMM1)
    m=ring.mu
    sp,frame,obj,input_ptr=0x310000,0x320000,0x330000,0x340000
    m.reg_write(UC_X86_REG_ESP,sp);m.reg_write(UC_X86_REG_EBP,frame)
    m.reg_write(UC_X86_REG_EBX,obj)
    ring.w32(frame+8,first);ring.w32(frame+0x14,fourth)
    ring.w32(obj+0x14,obj)
    m.mem_write(sp+0x10,struct.pack('<f',ticks/120))
    m.emu_start(0x4B4DF3,0x4B4E17,count=30)
    assert m.reg_read(UC_X86_REG_EIP)==0x4B4E17
    dt=struct.unpack('<f',m.mem_read(sp+0x34,4))[0]
    m.reg_write(UC_X86_REG_ESI,obj);m.reg_write(UC_X86_REG_XMM1,0);ring.w32(sp+0xB4,input_ptr)
    ring.w32(obj+0x60,obj);ring.w32(obj+0x64,0);ring.w32(sp+0x10,0)
    m.mem_write(obj+0x2C4,struct.pack('<f',.125));m.mem_write(input_ptr+8,struct.pack('<f',dt))
    def skip_pose(mu,address,size,data):
        stack=mu.reg_read(UC_X86_REG_ESP)
        mu.reg_write(UC_X86_REG_EIP,ring.r32(stack))
        mu.reg_write(UC_X86_REG_ESP,stack+8)
    hook=m.hook_add(UC_HOOK_CODE,skip_pose,begin=0xA52950,end=0xA52950)
    try:
        m.emu_start(0xAB28C0,0xAB2902,count=1000)
        return dt,m.reg_read(UC_X86_REG_EIP)==0xAB2902
    finally:
        m.hook_del(hook)


def camera(lib):
    # Quarry crash: 315 records when the shot starts. Recreate uneven grants
    # across five one-second windows, then request a non-aligned duration.
    for cap in (120,90,75):
        lib.reset120(cap)
        for rate in (65,40,58,67,63):
            for i in range(rate): lib.picture120((i+1)*10**9//rate-i*10**9//rate,0)
        for i in range(22):lib.picture120(15_000_000,0)
        assert lib.get32(0x2128)==315
        duration=lib.invoke(0x7BBEC0,359)
        lib.invoke(0x7BB890,1);lib.invoke(0x7BB8A0,0)
        start=lib.wall120()
        for i in range(250):
            lib.picture120(16666667,0)
            if not lib.get32(0x2100):break
        else: raise AssertionError(('stuck ring',cap))
        assert abs((lib.wall120()-start)/1000-duration/120)<.04
        samples={tuple(lib.shot(i,j) for j in range(3)) for i in range(lib.shots())}
        assert {1,2,3} <= {s[0] for s in samples},samples
        for args in sorted(samples):
            dt,finished=camera_step(lib.ring,*args)
            assert finished and abs(dt-args[0]/120)<1e-6,(cap,args,dt,finished)
        assert camera_step(lib.ring,1,2,1)==(0.0,False)


def recording_reader(lib):
    # 007BB4B0 leaves a valid, enabled reader even without a loaded stream.
    # Use the real replay ring at +1A8 alongside that separate +1DC reader.
    reader=0x100000
    for fields,expected in [
        ({},120),
        ({0:8,0x143D8:2},120),
        ({0:1,0x1A030:1},60),
        ({0:8,0x1A030+7*0x150:1},60),
        ({0:9},60),
        ({0x143D8:2,0x1AAE0:1},60),
        ({0x143D8:3,0x1AAE0:1},60),
        ({0:1,0x1A030:1,0x1AAD8:0},120),
        ({0:1,0x1A030:1,0x143C4:1},120),
    ]:
        lib.reset120(120)
        lib.put32(0x601DC,reader)
        lib.put32(reader+0x1AAD8,1)
        for offset,value in fields.items():lib.put32(reader+offset,value)
        for _ in range(5):lib.picture120(8333333,0)
        assert lib.effective120()==expected,(fields,lib.effective120())
    for address in (reader,0xDFE000):
        lib.reset120(120)
        lib.put32(0x601DC,address)
        if address==reader:
            lib.put32(reader+0x1AAD8,1)
            lib.put32(0xD7585C,1)
        for _ in range(5):lib.picture120(8333333,0)
        assert lib.effective120()==60,(address,lib.effective120())
    print('PASS: empty input reader permits 120, active streams, queued data, seeks and invalid readers stay at 60')


def scopes(lib):
    for scope in (0,2,3,4,5,6,7,8,9,10,11):
        lib.reset120(120,scope)
        for i in range(4): lib.picture120(16666667,0)
        assert lib.effective120()==60,(scope,lib.effective120())


def transitions(lib):
    lib.reset120(120,established=True)
    for slow in (0,1,0,1,0):
        for i in range(40): units=lib.picture120(8333333,slow)
        phase=lib.phase120();lib.resume120()
        assert phase==lib.phase120()
    assert lib.timeline()==units//4
    # Credits already granted when eligibility disappears must become whole ticks.
    lib.reset120(120,established=True);lib.picture120(16666667,0);lib.put32(0x72000,0)
    before=lib.clock120();lib.picture120(16666667,0)
    assert abs(lib.clock120()-before-1/60)<.0001


CASES=(arm,steering,consume,playback_speed,restart,slow_realtime,screen,moving,pose,background,mode)


def run():
    from _ctypes import FreeLibrary
    with tempfile.TemporaryDirectory(prefix='fps120-',dir=ROOT/'build',ignore_cleanup_errors=True) as temp:
        folder=Path(temp);lib=build(folder)
        try:
            for i,check in enumerate(CASES,1):
                check(lib);print('PASS: finding',i,check.__name__,flush=True)
            camera(lib);print('PASS: 315 records, original 004B4DF7 dt and 00AB28C0 camera loop, 75/90/120',flush=True)
            recording_reader(lib);intermediate(lib);sustained_load(lib);speed_and_sound(lib);timing(lib);scopes(lib);transitions(lib)
            old=build(folder,'45cef25')
            try:
                for i,check in enumerate(CASES,1):
                    try: check(old)
                    except AssertionError: print('PASS: finding',i,'fails on 45cef25',flush=True)
                    else: raise AssertionError('45cef25 survived finding '+str(i))
            finally: FreeLibrary(old.dll._handle)
            legacy=folder/'legacy';legacy.mkdir()
            current=build_old(legacy,'current');baseline=build_old(legacy,'6412c25')
            try:
                assert off_sequence(current)==off_sequence(baseline)
            finally:
                FreeLibrary(current._handle);FreeLibrary(baseline._handle)
            for mutation,check in (('arm',arm),('consume',consume),('whole',slow_realtime),('screen',screen),('pose',pose),('background',background),('camera',camera)):
                damaged=build(folder,mutation=mutation)
                try:
                    try: check(damaged)
                    except AssertionError: print('PASS: removal detected',mutation,flush=True)
                    else: raise AssertionError('mutation survived '+mutation)
                finally: FreeLibrary(damaged.dll._handle)
        finally: FreeLibrary(lib.dll._handle)
    settings=json.loads((ROOT/'android/port.json').read_text(encoding='utf-8'))
    row=next(r for r in settings['options'] if r['key']=='fps_limit')
    assert row['default']=='60' and [r['value'] for r in row['choices']]==['30','40','45','50','60','75','90','120']
    print('PASS: option off equals 6412c25; 10000 uneven pictures; AI/timeline; scopes; transitions; real x86 ring and validated physics slots')


if __name__=='__main__': run()
