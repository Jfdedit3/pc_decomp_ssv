"""Run the production guest-string/dictionary seam with a small guest-memory fixture."""
import ctypes
import os
from pathlib import Path
import runpy
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
if sys.argv[1:2] == ['--dictionary-only']:
    # Compare two prompt implementations with the same native fixture, without
    # invoking the input/labels suites or importing the lift/preparation tools.
    root_arg, source_arg = sys.argv[2:]
    ROOT, prompts = Path(root_arg).resolve(), Path(source_arg).resolve()
    OUT = Path(os.environ['SS_TEST_OUT_DIR']).resolve()
    OUT.mkdir(parents=True, exist_ok=False)
    sdk = Path(os.environ.get('ANDROID_SDK_ROOT', Path.home() / 'AppData/Local/Android/Sdk'))
    bin_dir = sdk / 'ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin'
    libs = Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')) / 'Windows Kits/10/Lib'
    ucrt = sorted(libs.glob('*/ucrt/x64/ucrt.lib'))[-1]
    OUT.joinpath('stdint.h').write_text(
        'typedef unsigned char uint8_t; typedef unsigned short uint16_t; typedef unsigned int uint32_t;\n'
        'typedef short int16_t; typedef int int32_t;\n')
    OUT.joinpath('string.h').write_text(
        'typedef unsigned long long size_t; void *memset(void *,int,size_t); void *memcpy(void *,const void *,size_t);\n'
        'int strcmp(const char *,const char *); int strncmp(const char *,const char *,size_t);\n'
        'char *strcpy(char *,const char *); char *strcat(char *,const char *);\n')
    OUT.joinpath('math.h').write_text(
        'float fmaxf(float,float); float fminf(float,float); float fabsf(float);\n'
        'long lrintf(float); long lrint(double); double atan2(double,double);\n')
else:
    prompts = ROOT/'android/host/ss_pad_prompts.c'
    base = runpy.run_path(str(ROOT/'android/app/test_pad_labels.py'))
    bin_dir, ucrt = base['seam']['bin_dir'], base['seam']['ucrt']
    OUT = base['OUT']/'dictionary'
    OUT.mkdir(exist_ok=True)
    for name in ('stdint.h', 'string.h', 'math.h'):
        OUT.joinpath(name).write_text(base['OUT'].joinpath(name).read_text())
OUT.joinpath('string.h').write_text(OUT.joinpath('string.h').read_text() +
    'size_t strlen(const char *); char *strstr(const char *,const char *);\n')
OUT.joinpath('stdio.h').write_text('int snprintf(char *,size_t,const char *,...);\n')
OUT.joinpath('stdlib.h').write_text('char *getenv(const char *); int atoi(const char *);\n')
OUT.joinpath('host.h').write_text(r'''
#include <stdint.h>
#include <string.h>
static unsigned char memory[0x1000000];
#define GPTR(a) (memory+(uint32_t)(a))
#define MEM8(a) (*(uint8_t *)GPTR(a))
#define MEM32(a) (*(uint32_t *)GPTR(a))
static unsigned allocated=0x10000;
static int void_vm_readable(uint32_t p,unsigned n) { return p && p<sizeof memory && n<=sizeof memory-p; }
static uint32_t void_galloc(uint32_t n) { uint32_t p=allocated; allocated+=(n+3)&~3u; return p; }
uint32_t void_call_guest_this(uint32_t,uint32_t,unsigned,const uint32_t *);
''')
production = prompts.read_text(encoding='utf-8')
OUT.joinpath('dictionary.c').write_text(production+r'''
int _fltused;
void *memset(void *p,int c,size_t n) { unsigned char *b=p; for(size_t i=0;i<n;++i)b[i]=(unsigned char)c; return p; }
void *memcpy(void *p,const void *q,size_t n) { unsigned char *b=p; const unsigned char *a=q; for(size_t i=0;i<n;++i)b[i]=a[i]; return p; }
char *strstr(const char *p,const char *q) { size_t n=strlen(q); for(;*p;++p)if(!strncmp(p,q,n))return (char *)p; return 0; }
static char language[]="1";
char *getenv(const char *key) { (void)key; return language; }
int atoi(const char *p) { return *p-'0'; }
static int player;
int ss_pad_guest_player(void) { return player; }
int snprintf(char *out,size_t cap,const char *format,...) {
    __builtin_va_list args; __builtin_va_start(args,format); size_t n=0;
    while(*format) {
        if(format[0]=='%' && format[1]=='s') {
            const char *s=__builtin_va_arg(args,const char *); format+=2;
            while(*s) { if(n+1<cap) out[n]=*s; ++s; ++n; }
        } else { if(n+1<cap) out[n]=*format; ++format; ++n; }
    }
    if(cap) out[n<cap?n:cap-1]=0; __builtin_va_end(args); return (int)n;
}
static unsigned gfx_calls, stale_calls, swapped;
enum { ON_GET=1, ON_SET, ON_READBACK, ON_RETRY };
enum { ROOT_SWAP=1, WRAPPER_SWAP, VTABLE_LOSS, LAYER_CHANGE };
/* Fixture instruction only. Do not write any output, even the tag. */
#define NO_OUTPUT 0xFFFFFFFFu
static struct fault {
    unsigned misses, ignored, miss_after_set, reads, writes;
    uint32_t replace_on_get;
    unsigned stage, target, bad, delay;
    unsigned observe_at, seen, kind, result, terminated;
    const char *prefix;
    char deferred[128];
} faults[2][5];
static uint32_t field(unsigned bar,unsigned i) { return (swapped ? 0x80000 : 0x70000)+256*(bar*5+i); }
static char *cap_text(unsigned bar,unsigned i) { return (char *)GPTR(field(bar,i)); }
uint32_t void_call_guest_this(uint32_t fn,uint32_t root,unsigned argc,const uint32_t *args) {
    ++gfx_calls;
    uint32_t wrapper=MEM32(MEM32(0x41000)+0x68);
    if(root!=MEM32(wrapper+4) || MEM32(root)!=0xC41CA4 || (fn==1 ? argc!=2 : fn!=2 || argc!=3)) {
        ++stale_calls;
        return 0;
    }
    const char *path=(char *)GPTR(args[fn==1?1:0]);
    unsigned bar=strstr(path,"barskew_mc")!=0, i;
    const char *buttons[]={"buttonA_mc","buttonB_mc","buttonX_mc","buttonY_mc","buttonSTART_mc"};
    for(i=0;i<5;++i) if(strstr(path,buttons[i])) break;
    char expected[128];
    if(i==5) { ++stale_calls; return 0; }
    snprintf(expected,sizeof expected,"%s.%s.icon_mc.keyText_txt.text",
             bar ? "main.barskew_mc" : "main.bar_mc",buttons[i]);
    if(strcmp(path,expected) || (fn==2 && (MEM32(args[1])!=4 || args[2]!=1))) {
        ++stale_calls; return 0;
    }
    struct fault *f=&faults[bar][i];
    unsigned stage=fn==2 ? ON_SET : !f->reads ? ON_GET : f->reads==1 ? ON_READBACK : ON_RETRY;
    if(fn==1) {
        ++f->reads;
        if(f->reads==f->observe_at) {
            f->seen=1;
            if(f->kind==NO_OUTPUT) return f->result;
            MEM32(args[0])=f->kind;
            if(f->prefix) {
                /* Right-align at the last readable byte. Include the NUL
                   only for explicitly complete payloads. */
                unsigned n=(unsigned)strlen(f->prefix)+f->terminated;
                uint32_t p=(uint32_t)sizeof memory-n;
                if(n) memcpy(GPTR(p),f->prefix,n);
                MEM32(args[0]+8)=p;
            }
            return f->result;
        }
        if(f->bad) { --f->bad; MEM32(args[0])=4; MEM32(args[0]+8)=sizeof memory; return 1; }
        if(f->misses) { --f->misses; return 0; }
        MEM32(args[0])=4; MEM32(args[0]+8)=field(bar,i);
        if(f->replace_on_get) MEM32(wrapper+4)=f->replace_on_get;
    } else {
        ++f->writes;
        if(f->delay) strcpy(f->deferred,(char *)GPTR(MEM32(args[1]+8)));
        else if(f->ignored) --f->ignored;
        else strcpy(cap_text(bar,i),(char *)GPTR(MEM32(args[1]+8)));
        f->misses=f->miss_after_set;
        f->miss_after_set=0;
    }
    if(f->stage==stage) {
        if(f->target==ROOT_SWAP) { MEM32(root+8)=0xC41CA4; MEM32(wrapper+4)=root+8; }
        if(f->target==WRAPPER_SWAP) { MEM32(0x44000+4)=root; MEM32(0x42000+0x68)=0x44000; }
        if(f->target==VTABLE_LOSS) MEM32(root)=0;
        if(f->target==LAYER_CHANGE) { MEM32(0x45000+0x68)=wrapper; MEM32(0x41000)=0x45000; }
        swapped=gfx_calls;
    }
    /* AL alone reports getter success. A setter still returns zero for
       both an applied write and an ignored one. */
    return fn==1 ? 0x101u : 0;
}
__declspec(dllexport) int check(void) {
    uint32_t key=void_galloc(64), a, left, russian;
    strcpy((char *)GPTR(key),"JOY_BUTTON_1");
    if(ss_pad_dictionary(key,0) || ss_pad_dictionary(key,1)) return 1;
    ss_pad_connected(1,1);
    if(ss_pad_dictionary(key,0)) return 2;
    a=ss_pad_dictionary(key,1);
    if(!a || strcmp((char *)GPTR(a),"A")) return 3;
    ss_pad_source_set(SS_PROMPT_PAD,1);
    if(ss_pad_dictionary(key,0)!=a) return 4;
    strcpy((char *)GPTR(key),"JOY_BUTTON_11"); if(ss_pad_dictionary(key,1)) return 5;
    strcpy((char *)GPTR(key),"JOY_BUTTON_12"); if(ss_pad_dictionary(key,0)) return 6;
    strcpy((char *)GPTR(key),"PRESS *ACTION_PP_1*"); if(ss_pad_dictionary(key,0)) return 7;
    strcpy((char *)GPTR(key),"JOY_AXIS_XNEG"); left=ss_pad_dictionary(key,0);
    language[0]='6'; russian=ss_pad_dictionary(key,0);
    if(!left || !russian || left==russian || strcmp((char *)GPTR(left),"LS left") ||
       strcmp((char *)GPTR(russian),"LS влево")) return 8;
    language[0]='1';
    for(unsigned d=0;d<8;++d) {
        uint32_t code=ss_pad_pov_key(128,d*45), symbolic=ss_pad_binding_key(2,code);
        if(code!=0x100+d || !symbolic || !ss_pad_dictionary(symbolic,0)) return 9;
    }
    if(ss_pad_pov_key(128,360)!=0x100 || ss_pad_pov_key(129,90)!=129 ||
       ss_pad_pov_key(128,44)!=128 || ss_pad_binding_key(0,0x100)) return 10;
    MEM32(0xD57D68)=0x20000; MEM32(0x20000+53100)=3; MEM32(0x20000+53104)=0x30000;
    MEM32(0x30000+1380)=1; MEM32(0x30000+1384)=0;
    MEM32(0x30000+1412+1380)=0; MEM32(0x30000+1412+1384)=0;
    MEM32(0x30000+2824+1380)=0; MEM32(0x30000+2824+1384)=1;
    if(ss_pad_hud_record(0)!=1) return 11;
    ss_pad_connected(2,1); ss_pad_source_set(SS_PROMPT_PAD,2); player=1;
    if(ss_pad_hud_record(0)!=2) return 12;
    ss_pad_source_set(SS_PROMPT_KEYBOARD,0); if(ss_pad_hud_record(2)!=0) return 13;
    ss_pad_source_set(SS_PROMPT_TOUCH,0); if(ss_pad_hud_record(2)!=2 || ss_pad_dictionary(key,0)) return 14;
    ss_pad_connected(1,0); ss_pad_connected(2,0);
    if(ss_pad_dictionary(key,1) || ss_pad_hud_record(2)!=2 || ss_pad_pov_key(128,90)!=128) return 15;
    MEM32(0xD584AC)=0x40000; MEM32(0x40000+8)=0x41000; MEM32(0x41000)=0x42000;
    MEM32(0x42000+0x68)=0x43000; MEM32(0x43000+4)=0x60000; MEM32(0x60000)=0xC41CA4;
    MEM32(0xC41CA4+0x30)=1; MEM32(0xC41CA4+0x2C)=2;
    const char *caps[]={"Enter","Esc","Space","Tab","Enter"}, *pad[]={"A","B","X","Y","Start"};
    for(unsigned b=0;b<2;++b) for(unsigned i=0;i<5;++i) strcpy((char *)GPTR(field(b,i)),caps[i]);
    ss_pad_prompts_frame(); if(gfx_calls) return 16;
    ss_pad_connected(1,1); ss_pad_source_set(SS_PROMPT_PAD,1); ss_pad_prompts_frame();
    for(unsigned b=0;b<2;++b) for(unsigned i=0;i<5;++i)
        if(strcmp((char *)GPTR(field(b,i)),pad[i])) return 17;
    ss_pad_source_set(SS_PROMPT_KEYBOARD,0); ss_pad_prompts_frame();
    for(unsigned b=0;b<2;++b) for(unsigned i=0;i<5;++i)
        if(strcmp((char *)GPTR(field(b,i)),caps[i])) return 18;
    unsigned calls=gfx_calls; ss_pad_prompts_frame(); if(gfx_calls!=calls) return 19;
    ss_pad_source_set(SS_PROMPT_PAD,1); ss_pad_prompts_frame();
    strcpy((char *)GPTR(field(0,0)),"Entrée"); ss_pad_prompts_frame();
    if(strcmp((char *)GPTR(field(0,0)),"A")) return 20;
    ss_pad_source_set(SS_PROMPT_TOUCH,0); ss_pad_prompts_frame();
    if(strcmp((char *)GPTR(field(0,0)),"Entrée")) return 21;
    return 0;
}

/* Each scenario follows check() with a distinct movie. Never reset private
   production state, even after a failed case on the baseline. */
enum { MISSED_GET, IGNORED_RESTORE, PAD_RETURN, TRANSLATED, BOUNDED, NEW_ROOT,
       INVALID_REUSE, NEW_WRAPPER, MISSED_READBACK, IGNORED_INJECTION, DISCONNECT, SWAP_ON_GET };
__declspec(dllexport) int restore_case(unsigned scenario) {
    uint32_t movie=0x61000+0x100*scenario;
    MEM32(0x42000+0x68)=0x43000; MEM32(0x43000+4)=movie; MEM32(movie)=0xC41CA4;
    memset(faults,0,sizeof faults);
    gfx_calls=stale_calls=0;
    struct fault *a=&faults[0][0], *start=&faults[1][4];
    const char *caps[2][5]={{"Enter","Esc","Space","Tab","Pause"},
                            {"Return","Back","Espace","Alt","Пауза"}};
    const char *labels[]={"A","B","X","Y","Start"};
    for(unsigned b=0;b<2;++b) for(unsigned i=0;i<5;++i) strcpy(cap_text(b,i),caps[b][i]);
    ss_pad_connected(1,1); ss_pad_connected(2,1);
    ss_pad_source_set(SS_PROMPT_PAD,1); player=0;
    if(scenario==IGNORED_INJECTION) a->ignored=1;
    ss_pad_prompts_frame();
    for(unsigned b=0;b<2;++b) for(unsigned i=0;i<5;++i)
        if(strcmp(cap_text(b,i),scenario==IGNORED_INJECTION && !b && !i ? "Enter" : labels[i])) return 1;
    if(stale_calls || ss_pad_hud_record(0)!=1) return 2;
    if(scenario==IGNORED_INJECTION) {
        /* An ignored pad write followed by a game-authored literal A. */
        strcpy(cap_text(0,0),"A"); caps[0][0]="A";
    }
    if(scenario==DISCONNECT) {
        strcpy(cap_text(0,0),"Entrée"); caps[0][0]="Entrée";
        strcpy(cap_text(1,4),"Начать"); caps[1][4]="Начать";
        ss_pad_source_set(SS_PROMPT_PAD,2); player=1;
        ss_pad_connected(1,0); ss_pad_prompts_frame();
        if(ss_pad_hud_record(0)!=2 || strcmp(cap_text(0,0),"A") || strcmp(cap_text(1,4),"Start")) return 3;
    }
    memset(faults,0,sizeof faults);
    if(scenario==IGNORED_RESTORE) a->ignored=start->ignored=1;
    else if(scenario==BOUNDED) { a->misses=1000; start->ignored=1000; }
    else if(scenario==MISSED_READBACK) { a->miss_after_set=start->miss_after_set=1; start->ignored=1; }
    else if(scenario==SWAP_ON_GET) { MEM32(movie+4)=0xC41CA4; a->replace_on_get=movie+4; }
    else if(scenario!=IGNORED_INJECTION) a->misses=start->misses=1;
    if(scenario==DISCONNECT) ss_pad_connected(2,0);
    else ss_pad_source_set(scenario==IGNORED_RESTORE ? SS_PROMPT_TOUCH : SS_PROMPT_KEYBOARD,0);
    ss_pad_prompts_frame();
    if(scenario==SWAP_ON_GET) {
        if(stale_calls || a->writes) return 4;
    } else {
        for(unsigned b=0;b<2;++b) for(unsigned i=0;i<5;++i) {
            int pending=(!b && !i && scenario!=MISSED_READBACK) || (b && i==4 && scenario!=IGNORED_INJECTION);
            if(strcmp(cap_text(b,i),pending ? labels[i] : caps[b][i])) return 5;
        }
    }
    unsigned settled=faults[1][2].reads;
    if(scenario==BOUNDED) {
        for(unsigned k=0;k<15;++k) ss_pad_prompts_frame();
        unsigned calls=gfx_calls;
        for(unsigned k=0;k<32;++k) ss_pad_prompts_frame();
        if(gfx_calls!=calls || a->reads!=4 || start->writes!=4 ||
           faults[1][2].reads!=settled) return 6;
        a->misses=1; /* Still unreadable during the single pad frame. */
        start->ignored=0;
    }
    if(scenario==PAD_RETURN || scenario==BOUNDED) {
        ss_pad_source_set(SS_PROMPT_PAD,2); player=1;
        ss_pad_prompts_frame();
        if(ss_pad_hud_record(0)!=2 || strcmp(cap_text(0,0),"A") || strcmp(cap_text(1,4),"Start")) return 7;
        ss_pad_source_set(SS_PROMPT_TOUCH,0);
    }
    if(scenario==TRANSLATED) {
        strcpy(cap_text(0,0),"Ввод"); caps[0][0]="Ввод";
        strcpy(cap_text(1,4),"Entrée"); caps[1][4]="Entrée";
    }
    if(scenario==NEW_ROOT || scenario==INVALID_REUSE || scenario==NEW_WRAPPER || scenario==SWAP_ON_GET) {
        /* Replacement with identical visible labels, including address reuse. */
        if(scenario==NEW_ROOT) { MEM32(movie+4)=0xC41CA4; MEM32(0x43000+4)=movie+4; }
        if(scenario==INVALID_REUSE) { MEM32(movie)=0; ss_pad_prompts_frame(); MEM32(movie)=0xC41CA4; }
        if(scenario==NEW_WRAPPER) { MEM32(0x42000+0x68)=0x44000; MEM32(0x44000+4)=movie; }
        caps[0][0]="A"; caps[1][4]="Start";
        if(scenario==SWAP_ON_GET)
            for(unsigned b=0;b<2;++b) for(unsigned i=0;i<5;++i) caps[b][i]=labels[i];
    }
    ss_pad_prompts_frame();
    if(stale_calls) return 8;
    if((scenario==TRANSLATED || scenario==IGNORED_INJECTION) && (a->writes || (scenario==TRANSLATED && start->writes))) return 9;
    if(scenario!=PAD_RETURN && scenario!=BOUNDED && faults[1][2].reads!=settled) return 10;
    if(scenario==MISSED_READBACK && a->writes!=1) return 11;
    for(unsigned b=0;b<2;++b) for(unsigned i=0;i<5;++i)
        if(strcmp(cap_text(b,i),caps[b][i])) return 12+5*b+i;
    unsigned calls=gfx_calls;
    for(unsigned k=0;k<8;++k) ss_pad_prompts_frame();
    return gfx_calls!=calls ? 22 : 0;
}
static void fresh_movie(unsigned id) {
    uint32_t movie=0x90000+id*0x100;
    MEM32(0x41000)=0x42000;
    MEM32(0x42000+0x68)=0x43000; MEM32(0x43000+4)=movie; MEM32(movie)=0xC41CA4;
    memset(faults,0,sizeof faults);
    swapped=gfx_calls=stale_calls=0;
    language[0]='1';
    for(unsigned b=0;b<2;++b) for(unsigned i=0;i<5;++i)
        strcpy(cap_text(b,i),b ? "Retour" : "Enter");
    ss_pad_connected(1,1); ss_pad_connected(2,1); player=0;
    ss_pad_source_set(SS_PROMPT_PAD,1);
}
static void keyboard(void) {
    ss_pad_source_set(SS_PROMPT_KEYBOARD,0);
    ss_pad_prompts_frame();
}

/* Both write directions. Each target switch exposes a separate field store. */
__declspec(dllexport) int swap_case(unsigned id,unsigned restore,unsigned phase,unsigned target) {
    fresh_movie(id);
    for(unsigned i=0;i<10;++i) strcpy((char *)GPTR(0x80000+256*i),"New movie");
    if(restore) {
        ss_pad_prompts_frame();
        if(strcmp(cap_text(0,4),"Start")) return 1;
        ss_pad_source_set(SS_PROMPT_KEYBOARD,0);
        memset(faults,0,sizeof faults);
        gfx_calls=0;
    }
    faults[0][4].stage=phase;
    faults[0][4].target=target;
    if(phase==ON_RETRY) faults[0][4].miss_after_set=1;
    ss_pad_prompts_frame();
    if(!swapped || stale_calls || gfx_calls!=swapped || swapped!=12+phase) return 2;
    if(target==VTABLE_LOSS) MEM32(MEM32(0x43000+4))=0xC41CA4;
    keyboard();
    if(gfx_calls!=swapped || stale_calls) return 3;
    for(unsigned b=0;b<2;++b) for(unsigned i=0;i<5;++i)
        if(strcmp(cap_text(b,i),"New movie")) return 4;
    return 0;
}

/* Mode 0 missing string, 1 unreadable string pointer, 2 ignored setter. */
__declspec(dllexport) int retry_case(unsigned id,unsigned mode,unsigned count) {
    fresh_movie(id);
    ss_pad_prompts_frame();
    memset(faults,0,sizeof faults);
    for(unsigned b=0;b<2;++b) {
        struct fault *f=&faults[b][b ? 1 : 3];
        if(mode==0) f->misses=count;
        if(mode==1) f->bad=count;
        if(mode==2) f->ignored=count;
    }
    for(unsigned i=0;i<count;++i) keyboard();
    if(strcmp(cap_text(0,3),"Y") || strcmp(cap_text(1,1),"B")) return 1;
    memset(faults,0,sizeof faults);
    keyboard();
    if(strcmp(cap_text(0,3),count<4 ? "Enter" : "Y") ||
       strcmp(cap_text(1,1),count<4 ? "Retour" : "B")) return 2;
    unsigned idle=gfx_calls;
    keyboard();
    if(gfx_calls!=idle || stale_calls) return 3;
    strcpy(cap_text(1,1),"Zurück");
    ss_pad_source_set(SS_PROMPT_PAD,2); player=1; ss_pad_prompts_frame();
    if(strcmp(cap_text(1,1),"B")) return 4;
    ss_pad_connected(2,0); ss_pad_prompts_frame();
    return stale_calls || strcmp(cap_text(0,3),"Enter") || strcmp(cap_text(1,1),"Zurück") ? 5 : 0;
}

enum { GAP, LAYER_SWAP, DELAYED, LITERAL_AFTER_MISS, TWO_MISSES, INJECTION_MISS,
       LONG_REWRITE, LENGTHS, LANGUAGE_CHANGE, LANGUAGES, INCONCLUSIVE_INJECTION };
__declspec(dllexport) int boundary_case(unsigned id,unsigned which) {
    fresh_movie(id);
    struct fault *a=&faults[0][0];
    if(which==LANGUAGES) {
        const char *names[]={"LS left","LS gauche","LS sinistra","LS links","LS izquierda","LS влево","LS lewo"};
        uint32_t key=void_galloc(64), saved[7];
        strcpy((char *)GPTR(key),"JOY_AXIS_XNEG");
        for(unsigned n=0;n<7;++n) {
            language[0]=(char)('1'+n);
            ss_pad_source_set(SS_PROMPT_PAD,1);
            ss_pad_prompts_frame();
            saved[n]=ss_pad_dictionary(key,0);
            if(!saved[n]) return 1;
            strcpy(cap_text(0,0),names[n]);
            strcpy(cap_text(1,4),names[n]);
            ss_pad_source_set(SS_PROMPT_PAD,2);
            ss_pad_prompts_frame();
            if(strcmp(cap_text(0,0),"A") || strcmp(cap_text(1,4),"Start")) return 2;
            keyboard();
            if(strcmp(cap_text(0,0),names[n]) || strcmp(cap_text(1,4),names[n])) return 3;
        }
        for(unsigned n=0;n<7;++n) if(strcmp((char *)GPTR(saved[n]),names[n])) return 4;
        return stale_calls ? 5 : 0;
    }
    if(which==LENGTHS) {
        char original[130];
        memset(original,'z',129); original[129]=0;
        strcpy(cap_text(0,0),"A");
        strcpy(cap_text(0,1),"");
        for(unsigned n=0;n<3;++n) strcpy(cap_text(1,n),original+2-n);
        ss_pad_prompts_frame();
        if(a->writes || strcmp(cap_text(0,1),"B") || strcmp(cap_text(1,0),"A") ||
           faults[1][1].writes || faults[1][2].writes) return 6;
        keyboard();
        if(a->writes || *cap_text(0,1)) return 7;
        for(unsigned n=0;n<3;++n) if(strcmp(cap_text(1,n),original+2-n)) return 8;
        return stale_calls ? 9 : 0;
    }
    if(which==DELAYED) a->delay=1;
    if(which==INJECTION_MISS) a->miss_after_set=1;
    if(which==INCONCLUSIVE_INJECTION) { a->ignored=1; a->miss_after_set=2; }
    ss_pad_prompts_frame();
    if(which==DELAYED || which==INCONCLUSIVE_INJECTION) {
        if(strcmp(cap_text(0,0),"Enter")) return 10;
        /* Between calls, an invisible write appearing and a fresh game
           literal are observationally identical. Preserve the literal. */
        if(which==DELAYED && strcmp(a->deferred,"A")) return 11;
        strcpy(cap_text(0,0),which==DELAYED ? a->deferred : "A");
    } else if(strcmp(cap_text(0,0),"A")) return 12;
    memset(faults,0,sizeof faults);
    if(which==INJECTION_MISS) {
        keyboard();
        return stale_calls || strcmp(cap_text(0,0),"Enter") ? 13 : 0;
    }
    if(which==GAP) {
        MEM32(0x42000+0x68)=0;
        unsigned before=gfx_calls;
        keyboard();
        if(gfx_calls!=before) return 14;
        MEM32(0x42000+0x68)=0x43000;
    }
    if(which==LAYER_SWAP) { MEM32(0x41000)=0x45000; MEM32(0x45000+0x68)=0x43000; }
    if(which==LANGUAGE_CHANGE) language[0]='6';
    if(which==LONG_REWRITE) {
        memset(cap_text(0,0),'k',128); cap_text(0,0)[128]=0;
        keyboard();
        if(a->writes) return 15;
        strcpy(cap_text(0,0),"A");
    }
    if(which==LITERAL_AFTER_MISS || which==TWO_MISSES) {
        a->miss_after_set=which==TWO_MISSES ? 2 : 1;
        keyboard();
        if(strcmp(cap_text(0,0),"Enter") || a->writes!=1) return 16;
        memset(faults,0,sizeof faults);
        strcpy(cap_text(0,0),"A");
    }
    keyboard();
    if(stale_calls || a->writes || strcmp(cap_text(0,0),"A")) return 17;
    if(which==GAP || which==LAYER_SWAP || which==LANGUAGE_CHANGE) {
        const char *labels[]={"A","B","X","Y","Start"};
        for(unsigned b=0;b<2;++b) for(unsigned i=0;i<5;++i)
            if(faults[b][i].writes || strcmp(cap_text(b,i),labels[i])) return 18;
    }
    unsigned idle=gfx_calls;
    keyboard();
    return gfx_calls!=idle ? 19 : 0;
}

/* Compare an incompatible prefix with an incomplete matching prefix, both
   before writes and at readback. Observe a subsequent literal on the same
   movie. The two bars have different originals and label lengths. */
enum { RESTORE_GET, PAD_GET, INJECT_READBACK, RESTORE_READBACK };
__declspec(dllexport) int observation_case(unsigned id,unsigned phase,unsigned sample,unsigned *trace) {
    static const struct {
        unsigned skew, kind, result, compatible;
        const char *prefix;
        unsigned terminated;
    } samples[]={
        {0,4,1,0,"Z"}, {0,4,1,1,""}, {0,4,1,1,"A"}, {0,4,1,0,"AZ"},
        {1,4,1,0,"StaZ"}, {1,4,1,1,"Sta"}, {1,4,1,1,"Start"}, {1,4,1,0,"Start!"},
        {0,3,1,0,0}, {0,3,0x100,1,0}, {0,2,1,0,0}, {0,0,0,1,0},
        {1,1,0x101,0,0}, {1,0,0x101,0,0}, {1,1,0x100,1,0}, {1,0,0x100,1,0},
        {0,2,0x100,1,0}, {1,5,0x101,1,0}, {1,6,0x101,1,0},
        {1,0x14,0x101,1,"Changed",1}, {1,0x44,0x101,1,"Changed",1},
        {1,0x104,0x101,1,"Changed",1}, {1,0x11,0x101,1,0},
        {1,NO_OUTPUT,0x101,1,0}, {1,NO_OUTPUT,0x100,1,0},
        {1,4,0x101,1,0}, {1,4,0x100,1,"Start",1}, {1,4,0x100,1,"Changed",1},
        {1,4,0x100,1,"Z"}, {1,4,0x101,0,"S\xC3"}, {1,4,0x101,1,"Star"},
        {1,5,0x100,1,0}
    };
    if(sample>=sizeof samples/sizeof samples[0]) return 1;
    fresh_movie(id);
    unsigned b=samples[sample].skew, i=b ? 4 : 0;
    const char *label=b ? "Start" : "A", *original=b ? "Retour" : "Enter";
    struct fault *f=&faults[b][i];
    if(phase!=INJECT_READBACK) {
        ss_pad_prompts_frame();
        if(strcmp(cap_text(b,i),label)) return 2;
    }
    memset(faults,0,sizeof faults);
    int post=phase==INJECT_READBACK || phase==RESTORE_READBACK;
    f->observe_at=post ? 2 : 1;
    f->prefix=samples[sample].prefix;
    f->kind=samples[sample].kind;
    f->result=samples[sample].result;
    f->terminated=samples[sample].terminated;
    if(phase==RESTORE_READBACK) f->ignored=1;
    if(phase==RESTORE_GET || phase==RESTORE_READBACK) keyboard();
    else ss_pad_prompts_frame();
    trace[0]=f->seen; trace[1]=f->reads; trace[2]=f->writes;
    if(!f->seen) return 3;
    if(stale_calls || f->writes!=(unsigned)post || strcmp(cap_text(b,i),label)) return 4;
    strcpy(cap_text(b,i),label);
    memset(faults,0,sizeof faults);
    keyboard();
    trace[3]=f->reads; trace[4]=f->writes;
    trace[5]=!strcmp(cap_text(b,i),label) ? 1 : !strcmp(cap_text(b,i),original) ? 2 : 0;
    if(samples[sample].compatible) {
        if(trace[5]!=2 || f->writes!=1) return 5;
    } else if(trace[5]!=1 || f->writes || f->reads) return 6;
    if(post && trace[1]!=2+samples[sample].compatible) return 7;
    unsigned idle=gfx_calls;
    keyboard();
    return stale_calls || gfx_calls!=idle ? 8 : 0;
}

''', encoding='utf-8')
objects = []
for source in (OUT/'dictionary.c', ROOT/'android/host/ss_pad_labels.c'):
    obj = OUT/(source.stem+'.obj')
    subprocess.run([str(bin_dir/'clang.exe'), '--target=x86_64-pc-windows-msvc', '-c', '-O0',
                    '-fno-builtin', '-nostdinc', '-I'+str(OUT), '-I'+str(ROOT/'android/host'),
                    str(source), '-o', str(obj)], check=True, timeout=60)
    objects.append(str(obj))
subprocess.run([str(bin_dir/'ld.lld.exe'), '-flavor', 'link', '/dll', '/noentry', '/nodefaultlib',
                '/out:'+str(OUT/'dictionary.dll'), *objects, str(ucrt)], check=True, timeout=60)
dll = ctypes.CDLL(str(OUT/'dictionary.dll'))
result = dll.check()
assert result == 0, f'production dictionary assertion {result} failed'
dll.restore_case.argtypes = [ctypes.c_uint]
dll.restore_case.restype = ctypes.c_int
failures = {}
for index, case in enumerate(('missed get', 'ignored restore', 'P2 re-entry', 'translated replacement',
                              'bounded retries and re-entry', 'new root', 'invalid root then reuse',
                              'new wrapper', 'missed readback', 'ignored injection', 'P2 disconnect',
                              'root replaced during get')):
    result = dll.restore_case(index)
    if result:
        failures[case] = result


# Use fresh movie addresses without resetting the implementation under test.
def run_cases(fn, cases):
    fn.restype = ctypes.c_int
    for name, args in cases:
        fn.argtypes = [ctypes.c_uint] * (1 + len(args))
        result = fn(next(movie_ids), *args)
        if result:
            failures[name] = result


movie_ids = iter(range(1, 512))
run_cases(dll.boundary_case, ((name, (index,)) for index, name in enumerate((
    'missing wrapper and reuse', 'new layer', 'delayed injection or literal',
    'literal after missed restore readback', 'literal after two missed restore readbacks',
    'missing injection readback', 'overlong replacement', 'literal and lengths',
    'language invalidation', 'seven languages', 'inconclusive injection then literal'))))
run_cases(dll.retry_case, ((f'{mode} x{n}', (m, n))
                           for m, mode in enumerate(('missing', 'bad pointer', 'ignored'))
                           for n in range(1, 6)))
run_cases(dll.swap_case, ((f'{direction} {phase} {target}', (d, p, t))
                          for d, direction in enumerate(('inject', 'restore'))
                          for p, phase in enumerate(('get', 'set', 'readback', 'second readback'), 1)
                          for t, target in enumerate(('root', 'wrapper', 'vtable', 'layer'), 1)))
dll.observation_case.restype = ctypes.c_int
dll.observation_case.argtypes = [ctypes.c_uint] * 3 + [ctypes.POINTER(ctypes.c_uint)]
samples = ('literal_after_prefix', 'zero_readable', 'matching_A', 'longer_A',
           'mismatch_inside_Start', 'partial_Start', 'matching_Start', 'longer_Start',
           'literal_after_number', 'failed_number', 'literal_after_boolean', 'missing',
           'literal_after_one', 'literal_after_zero', 'failed_one', 'failed_zero',
           'failed_boolean', 'wide', 'unknown',
           'conversion_request', 'other_flag', 'high_tag_bits', 'flagged_one',
           'success_without_output', 'failure_without_output', 'null_string',
           'failed_complete_label', 'failed_complete_other', 'failed_partial_other',
           'partial_utf8', 'matching_Star', 'failed_wide')
for phase, operation in enumerate(('restore_get', 'pad_get', 'inject_readback', 'restore_readback')):
    for index, sample in enumerate(samples):
        trace = (ctypes.c_uint * 6)()
        result = dll.observation_case(next(movie_ids), phase, index, trace)
        name = f'{operation}/{sample}'
        if result or phase == 0:
            print(f'{name} seen={trace[0]} reads={trace[1]} writes={trace[2]} '
                  f'next_reads={trace[3]} next_writes={trace[4]} '
                  f'final={("other", "label", "original")[trace[5]]} code={result}')
        if result:
            failures[name] = result
if failures:
    raise AssertionError(f'production menu restoration failures: {failures}')
print('pad dictionary: guest strings, language stability, typed POV directions, no-pad/touch fallbacks '
      'and keyboard/P1/P2 HUD records; both prompt bars, restoration retries and language refresh passed')
