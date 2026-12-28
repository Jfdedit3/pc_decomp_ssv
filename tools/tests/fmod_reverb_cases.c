
#if defined(__x86_64__) || defined(_M_X64)
#include <xmmintrin.h>
#endif
static unsigned char initial[sizeof memory],expected[sizeof memory];
static int benchmark_reset;
static int inplace;
static float sample_rate=48000.0f,wet_gain=0.5f;
static unsigned long long native_hits[256],entry_calls,native_calls,exceptional_hits;
static uint64_t yield_hash;
static unsigned yield_count;
static int trace_yield;
#ifdef SS_DSP_TEST_YIELD
void ss_reverb_test_yield(void){
    ++yield_count;
    const uint32_t gp[]={eax,ebx,ecx,edx,esp,ebp,esi,edi};
    for(unsigned i=0;i<8;++i)yield_hash=(yield_hash^gp[i])*UINT64_C(0x100000001B3);
    double values[8];int64_t shadows[8];fmod_snapshot_fp(values,shadows);
    for(unsigned i=0;i<8;++i){uint64_t bits;memcpy(&bits,&values[i],8);yield_hash=(yield_hash^bits)*UINT64_C(0x100000001B3);yield_hash=(yield_hash^(uint64_t)shadows[i])*UINT64_C(0x100000001B3);}
    yield_hash=(yield_hash^fmod_physical_top())*UINT64_C(0x100000001B3);
    yield_hash=(yield_hash^g_fpu_tw)*UINT64_C(0x100000001B3);
    yield_hash=(yield_hash^g_fpu_sw)*UINT64_C(0x100000001B3);
    if(trace_yield){
        printf("%s yield=%u hash=%llX tags=%04X top=%u sw=%04X",trace_phase,yield_count,(unsigned long long)yield_hash,g_fpu_tw,fmod_physical_top(),g_fpu_sw);
        for(unsigned i=0;i<8;i++)printf(" r%u=%08X",i,gp[i]);
        for(unsigned i=0;i<8;i++)printf(" fp%u=%.17g/%lld",i,values[i],(long long)shadows[i]);
        puts("");
    }
}
#endif
uint64_t ss_fmod_dsp_test_clock(void){return 1;}
void ss_fmod_dsp_test_note(uint32_t f,uint32_t b,unsigned k,uint32_t n){if(f!=0x1006C4AC)return;if(k==0)++entry_calls;if(k==1)++native_calls;if(k==2)++exceptional_hits;if(k==3&&b<256)++native_hits[b];}
static void putf(uint32_t a,float f){memcpy(ADDR(a),&f,4);}
static void reset(unsigned channels,unsigned frames,unsigned mask){
    if(!benchmark_reset)memcpy(memory,initial,sizeof memory);
    else {
        memcpy(ADDR(0x20000),initial+0x20000,0x5B0);
        memcpy(ADDR(0x50000),initial+0x50000,4*frames*channels);
        memcpy(ADDR(0x60000),initial+0x60000,4*frames);
        memcpy(ADDR(0x61000),initial+0x61000,24*4);memcpy(ADDR(0x62000),initial+0x62000,24*4);
        for(unsigned j=0;j<12;++j){
            unsigned mo=j<8?0x39C+4*j:j==8?0x4C0:j==9?0x550:0x594+4*(j-10);
            for(unsigned t=0;t<(j<8?2:1);++t){
                unsigned po=j<8?0x2D4+4*j+32*t:j==8?0x43C:j==9?0x510:0x574+4*(j-10);
                unsigned ptr=MEM32(0x20000+po);
                memcpy(ADDR(ptr),initial+ptr,4*(MEM32(0x20000+mo)+1));
            }
        }
    }
    reset_fp();seed_fp();_fp_top=0;fp_push(1.234567890123);
    eax=0xAA;ebx=0xBB;ecx=0x20000;edx=0xDD;esp=0xF0000;ebp=0xEE;esi=0x11;edi=0x22;
    backedges=0;yield_hash=0;yield_count=0;_fpu_cmp=1;_fpu_cw=0x37F;
    MEM32(esp)=0xDEAD0000;MEM32(esp+4)=0x40000;MEM32(esp+8)=inplace?0x40000:0x50000;
    MEM32(esp+12)=channels;MEM32(esp+16)=frames;putf(esp+20,sample_rate);
    putf(esp+24,wet_gain);MEM32(esp+28)=mask;
}
static void fixture(unsigned k,unsigned channels,unsigned frames){
    memset(memory,0xA5,sizeof memory);memset(ADDR(0x20000),0,0x5B0);
    putf(0x100BE550,4294967296.0f); /* original FMOD read-only unsigned conversion */
    unsigned obj=0x20000;MEM32(obj+4)=0x60000;MEM32(obj+0x1F4)=0x61000;MEM32(obj+0x1F8)=0x62000;
    for(unsigned off=0x10;off<0x2D0;off+=4)
        if(off!=0x1F4&&off!=0x1F8)putf(obj+off,((int)((off+k)%5)-2)*0.02f);
    if(k%2)for(unsigned j=0;j<8;++j){putf(obj+0x1FC+4*j,0.02f);putf(obj+0x23C+4*j,0.02f);}
    if(k%2)for(unsigned j=0;j<8;++j){putf(obj+0x4C+4*j,0.02f);putf(obj+0xD4+4*j,0.02f);}
    const unsigned sm[]={0x10,0x18,0x1C,0x20};
    for(unsigned j=0;j<4;++j)putf(obj+sm[j],0.02f);
    for(unsigned j=0;j<8;++j){putf(obj+0x4C+4*j,0.02f);putf(obj+0x74+4*j,0.02f);putf(obj+0xB4+4*j,0.02f);putf(obj+0xD4+4*j,0.02f);}
    MEM32(obj+0x2D0)=k%9;
    for(unsigned j=0;j<8;++j){
        unsigned ringmask=(1u<<(2+(j+k)%3))-1;
        MEM32(obj+0x39C+4*j)=ringmask;
        for(unsigned t=0;t<2;++t) {
            unsigned ptr=0x70000+0x1000*(2*j+t);MEM32(obj+0x2D4+4*j+32*t)=ptr;
            for(unsigned n=0;n<=ringmask;++n)putf(ptr+4*n,((int)((n+j+k)%17)-8)*0.03125f);
        }
        for(unsigned t=0;t<4;++t)MEM32(obj+0x314+4*j+32*t)=(j+(k%2?0:t)+k)&ringmask;
        for(unsigned t=0;t<4;++t)MEM32(obj+0x3BC+4*j+32*t)=k%2?0:ringmask;
    }
    for(unsigned j=0;j<2;++j){MEM32(obj+0x574+4*j)=0x83000+0x1000*j;MEM32(obj+0x594+4*j)=15;
      MEM32(obj+0x59C+4*j)=k%2?0:15;MEM32(obj+0x5A4+4*j)=k%2?0:15;
      for(unsigned n=0;n<16;++n)putf(0x83000+0x1000*j+4*n,0.02f*(int)(n%5));}
    MEM32(obj+0x43C)=0x81000;MEM32(obj+0x4C0)=15;
    MEM32(obj+0x510)=0x82000;MEM32(obj+0x550)=15;
    for(unsigned j=0;j<9;++j){MEM32(obj+0x468+4*j)=(j+k)&15;MEM32(obj+0x48C+4*j)=(j+k+(k%2))&15;}
    for(unsigned off=0x4C4;off<0x510;off+=4)MEM32(obj+off)=k%2?0:15;
    for(unsigned off=0x554;off<=0x570;off+=4)MEM32(obj+off)=k%2?0:15;
    for(unsigned j=0;j<16;++j){putf(0x81000+4*j,(int)(j%5)*0.02f);putf(0x82000+4*j,(int)(j%7)*0.01f);}
    for(unsigned j=0;j<24;++j){putf(0x61000+4*j,((int)((j+k)%11)-5)*0.03125f);putf(0x62000+4*j,0);}
    for(unsigned j=0;j<frames*channels;++j){putf(0x40000+4*j,((int)((j+k)%23)-11)*0.03125f);putf(0x50000+4*j,0);}
    for(unsigned j=0;j<frames;++j)putf(0x60000+4*j,0);
    putf(0x100BE550,4294967296.0f);double bias=1e-20;memcpy(ADDR(0x100CEC18),&bias,8);
    // Whole-call fallback with every state class exceptional, plus a finite
    // coefficient outside the conservative entry bound.
    switch((k/54)%9){
      case 1:MEM32(0x40000)=0x7FC12345;break;
      case 2:MEM32(obj+0x2C)=0x7F800000;break;
      case 3:MEM32(0x70000)=0x7FA12345;break;
      case 4:MEM32(0x61000)=0xFF800000;break;
      case 5:MEM32(0x82000)=0x7FC12345;break;
      case 6:putf(obj+0x10,0.5f);break;
      case 7:MEM32(0x81000)=0x7FC12345;break;
      case 8:
        for(unsigned j=0;j<frames*channels;++j)MEM32(0x40000+4*j)=j%2?0x80000000u:1u;
        putf(obj+0x2CC,k%2?-0.0001f:0.0001f);break;
    }
    memcpy(initial,memory,sizeof memory);
}
static void snapshot(uint32_t *r){uint32_t v[]={eax,ebx,ecx,edx,esp,ebp,esi,edi,flags[0],flags[1],flags[2],flags[3],backedges,fmod_physical_top(),g_fpu_tw,g_fpu_sw,_fpu_cmp};memcpy(r,v,sizeof v);}
static int compare_call(unsigned k,unsigned channels,unsigned frames,unsigned mask,int eligible){
    const char *trace=getenv("SS_FMOD_TEST_TRACE_YIELD");trace_yield=trace && k==(unsigned)strtoul(trace,NULL,10);
    trace_phase="lifted";
    reset(channels,frames,mask);native_original();
    uint32_t want[17],got[17];double fp[8],actual_fp[8];int64_t shadow[8],actual_shadow[8];snapshot(want);
    memcpy(expected,memory,sizeof memory);fmod_snapshot_fp(fp,shadow);
    uint64_t want_yield=yield_hash;
    unsigned want_count=yield_count;
    unsigned long long before=native_calls;
    trace_phase="adapted";
    reset(channels,frames,mask);sub_1006C4AC();snapshot(got);fmod_snapshot_fp(actual_fp,actual_shadow);
    if(memcmp(expected,memory,sizeof memory)||memcmp(want,got,sizeof want)||memcmp(fp,actual_fp,sizeof fp)||memcmp(shadow,actual_shadow,sizeof shadow)||want_yield!=yield_hash||want_count!=yield_count){
        unsigned a=0;while(a<sizeof memory&&expected[a]==memory[a])++a;
        printf("FAIL Reverb k=%u ch=%u frames=%u mask=%X mem=%X regs=%d fp=%d shadow=%d\n",k,channels,frames,mask,a,memcmp(want,got,sizeof want),memcmp(fp,actual_fp,sizeof fp),memcmp(shadow,actual_shadow,sizeof shadow));
        if(a<sizeof memory)printf("words expected=%08X got=%08X\n",*(uint32_t*)(expected+(a&~3u)),*(uint32_t*)(memory+(a&~3u)));
        if(want_yield!=yield_hash)printf("yield trace expected=%llX got=%llX count=%u/%u\n",(unsigned long long)want_yield,(unsigned long long)yield_hash,want_count,yield_count);
        return 0;
    }
    if(eligible>=0 && native_calls-before!=(unsigned)eligible){
        extern int ss_fmod_reverb_parameters(const void *,uint32_t);
        printf("FAIL eligibility k=%u want=%d got=%llu params=%d\n",k,eligible,native_calls-before,ss_fmod_reverb_parameters(initial+0x20000,frames));return 0;
    }
    return 1;
}
static void production_fixture(unsigned k,unsigned channels,unsigned frames,unsigned ringmask){
    fixture(k%54,channels,frames);unsigned obj=0x20000;
    double bias=1.0000000036274937e-15;memcpy(ADDR(0x100CEC18),&bias,8);
    const unsigned sm[]={0x10,0x18,0x1C,0x20};
    for(unsigned j=0;j<4;++j)putf(obj+sm[j],k%2?0.25f+0.125f*j:0.99f);
    putf(obj+0x2C,0.5f);putf(obj+0x30,0.2f);putf(obj+0x34,0.1f);
    putf(obj+0x38,0.3f);putf(obj+0x3C,-0.2f);
    if(k%5==1){putf(obj+0x38,0.995f);putf(obj+0x3C,0);}
    if(k%5==2){putf(obj+0x38,1.8f);putf(obj+0x3C,-0.81f);}
    if(k%5==3){putf(obj+0x38,1.98f);putf(obj+0x3C,-0.9801f);}
    for(unsigned j=0;j<8;++j){
        putf(obj+0x4C+4*j,k%2?0.2f+0.05f*j:0.95f);
        putf(obj+0x74+4*j,0.4f);putf(obj+0xB4+4*j,0.6f);putf(obj+0xD4+4*j,k%2?0.1f:0.95f);
        putf(obj+0x1FC+4*j,0.5f+0.05f*j);putf(obj+0x21C+4*j,0.5f);
        putf(obj+0x23C+4*j,k%2?0.5f:0.5f+0.05f*j);putf(obj+0x25C+4*j,0.75f);
    }
    const unsigned rot[]={0x27C,0x284,0x288,0x28C};
    const unsigned early[]={0x290,0x2AC,0x2B0,0x2B4};
    const unsigned inj[]={0x294,0x29C,0x2A0,0x2A4};
    const unsigned late[]={0x2B8,0x2C0,0x2C4,0x2C8};
    for(unsigned j=0;j<4;++j){putf(obj+rot[j],k%2?0.5f:1.0f);putf(obj+early[j],0.5f);putf(obj+inj[j],0.25f);putf(obj+late[j],0.1f);}
    putf(obj+0x2CC,k%3==0?0.99f:k%3==1?0.7f:-0.7f);
    if(k%7==3){
        // Ordinary constructor coefficients (1006D335..1006D3F4), with
        // nonzero early and late injection to exercise the complete network.
        for(unsigned j=0;j<4;++j){putf(obj+sm[j],0.98f);putf(obj+rot[j],1.0f);putf(obj+late[j],0.25f);}
        for(unsigned j=0;j<8;++j){
            putf(obj+0x4C+4*j,0.32f);putf(obj+0x74+4*j,0.32f);putf(obj+0xB4+4*j,0.32f);putf(obj+0xD4+4*j,0.32f);
            putf(obj+0x1FC+4*j,0.4f);putf(obj+0x21C+4*j,0.4f);putf(obj+0x23C+4*j,0.4f);putf(obj+0x25C+4*j,0.4f);
        }
        putf(obj+0x2CC,0.63f);
    }
    for(unsigned j=0;j<12;++j){
        unsigned mo=j<8?0x39C+4*j:j==8?0x4C0:j==9?0x550:0x594+4*(j-10);
        MEM32(obj+mo)=ringmask;
        for(unsigned t=0;t<(j<8?2:1);++t){
            unsigned po=j<8?0x2D4+4*j+32*t:j==8?0x43C:j==9?0x510:0x574+4*(j-10);
            unsigned ptr=MEM32(obj+po);
            for(unsigned n=0;n<=ringmask;++n)putf(ptr+4*n,((int)((n+j+k)%17)-8)*0.03125f);
        }
    }
    for(unsigned j=0;j<8;++j){
        for(unsigned t=0;t<4;++t)MEM32(obj+0x314+4*j+32*t)=(j+(k%2?0:t)+k)&ringmask;
        for(unsigned t=0;t<4;++t)MEM32(obj+0x3BC+4*j+32*t)=k%2?0:ringmask;
    }
    for(unsigned j=0;j<9;++j){MEM32(obj+0x468+4*j)=(j+k)&ringmask;MEM32(obj+0x48C+4*j)=(j+k+(k%2))&ringmask;}
    for(unsigned off=0x4C4;off<0x510;off+=4)MEM32(obj+off)=k%2?0:ringmask;
    for(unsigned off=0x554;off<=0x570;off+=4)MEM32(obj+off)=k%2?0:ringmask;
    for(unsigned j=0;j<2;++j){MEM32(obj+0x59C+4*j)=k%2?0:ringmask;MEM32(obj+0x5A4+4*j)=k%2?0:ringmask;}
    // The real constructor embeds the aligned banks inside the object.
    if(k%3!=0){
        memcpy(ADDR(obj+0x1A0),ADDR(0x61000),8*4);memcpy(ADDR(obj+0x100),ADDR(0x62000),24*4);
        MEM32(obj+0x1F4)=obj+0x1A0;MEM32(obj+0x1F8)=obj+0x100;
    }
    memcpy(initial,memory,sizeof memory);
}
static void large_rings(unsigned k,unsigned layout){
    unsigned obj=0x20000,arena=0x200000;
    for(unsigned j=0;j<12;++j){
        unsigned samples=layout?(j<8?512u<<((j+k)%4):j==8?16384:j==9?65536:1024):16384;
        unsigned mo=j<8?0x39C+4*j:j==8?0x4C0:j==9?0x550:0x594+4*(j-10);
        MEM32(obj+mo)=samples-1;
        for(unsigned t=0;t<(j<8?2:1);++t){
            unsigned po=j<8?0x2D4+4*j+32*t:j==8?0x43C:j==9?0x510:0x574+4*(j-10);
            MEM32(obj+po)=arena;
            for(unsigned n=0;n<samples;++n)putf(arena+4*n,((int)((n+j+k)%17)-8)*0.03125f);
            arena+=4*samples;
        }
    }
    if(arena>sizeof memory)abort();
    memcpy(initial,memory,sizeof memory);
}
int main(void){
    setvbuf(stdout,NULL,_IONBF,0);
    const unsigned counts[]={1,2,7,64,480,1024},channels_list[]={1,2,6};unsigned tests=0;
    _putenv_s("SS_FMOD_NATIVE_DSP","1");_putenv_s("SS_FMOD_DSP_STATS","1");_putenv_s("SS_FMOD_NATIVE_DSP_DISABLE","");
    if(getenv("SS_FMOD_REVERB_CARRY")) {
        FILE *f=fopen(getenv("SS_FMOD_REVERB_CARRY"),"rb");
        unsigned meta[4];
        if(!f || fread(meta,sizeof meta,1,f)!=1 || fread(&sample_rate,4,1,f)!=1 ||
           fread(&wet_gain,4,1,f)!=1 || fread(initial,sizeof initial,1,f)!=1)return 4;
        fclose(f);
        inplace=meta[3];
        unsigned frames=getenv("SS_FMOD_REVERB_CARRY_FRAMES")?atoi(getenv("SS_FMOD_REVERB_CARRY_FRAMES")):meta[0];
        if((frames!=480 && frames!=1024) || meta[1]!=2)return 4;
        unsigned long long before=native_calls;
        for(unsigned k=0;k<100000;++k){
            if(!compare_call(100000+k,meta[1],frames,meta[2],1))return 1;
            memcpy(initial,expected,sizeof memory);
            if(k%10000==9999)printf("CARRY frames=%u calls=%u native=%llu\n",frames,k+1,native_calls-before);
        }
        printf("PASS captured steady-state Reverb: 100000 consecutive %u-frame calls; full memory/GP/flags/x87/backedges/yields equal; native=%llu\n",frames,native_calls-before);
        return 0;
    }
    if(getenv("SS_FMOD_REVERB_BENCH_ONLY") && !strcmp(getenv("SS_FMOD_REVERB_BENCH_ONLY"),"1"))goto BENCHMARK;
    for(unsigned k=0;k<1944;++k){
        unsigned channels=channels_list[k%3],frames=counts[(k/3)%6],mask=(k/18)%3==0?0:(k/18)%3==1?0xFFFF:0x15;
#ifdef SS_DSP_TEST_WINDOW
        window_start=(k/18)%3==0?9:(k/18)%3==1?128:248;
#endif
        _putenv_s("SS_FMOD_NATIVE_DSP",k>=1458?"0":"1");
        _putenv_s("SS_FMOD_NATIVE_DSP_DISABLE",k>=972&&k<1458?"1006C4AC":"");
        fixture(k%972,channels,frames);if(!compare_call(k,channels,frames,mask,-1))return 1;
        ++tests;
    }
    _putenv_s("SS_FMOD_NATIVE_DSP","1");_putenv_s("SS_FMOD_NATIVE_DSP_DISABLE","");
#ifdef SS_DSP_TEST_WINDOW
    window_start=128;
#endif
    const unsigned rings[]={0,1,3,7,15,63,255,1023};
    for(unsigned k=0;k<288;++k){
        unsigned channels=channels_list[k%3],frames=(k/3)%2?1024:480;
        production_fixture(k,channels,frames,rings[(k/6)%8]);
        inplace=k%5==0;
        unsigned mask=(k/48)%3==0?0:(k/48)%3==1?0xFFFF:0x15;
        if(!compare_call(2000+k,channels,frames,mask,1))return 1;
        ++tests;
    }
    inplace=0;
    for(unsigned k=0;k<36;++k){
        unsigned channels=channels_list[k%3],frames=(k/3)%2?1024:480;
        production_fixture(17,channels,frames,15);large_rings(k,(k/6)%2);
        if(!compare_call(2600+k,channels,frames,0xFFFF,1))return 1;++tests;
    }
    for(unsigned k=0;k<6;++k){
        unsigned channels=channels_list[k%3],frames=k/3?1024:480;
        production_fixture(17,channels,frames,15);
        putf(0x20000+0x2C0,1);putf(0x20000+0x2C4,1);putf(0x20000+0x2C8,1);
        memcpy(initial,memory,sizeof memory);
        if(!compare_call(2700+k,channels,frames,0xFFFF,1))return 1;++tests;
        memcpy(initial,expected,sizeof memory);
        if(!compare_call(2710+k,channels,frames,0xFFFF,1))return 1;++tests;
    }
    const float gains[]={0,1,-1,8},rates[]={44100,48000,2147483648.0f,-2147483648.0f};
    for(unsigned k=0;k<24;++k){
        unsigned channels=channels_list[k%3],frames=(k/3)%2?1024:480;
        sample_rate=rates[(k/6)%4];wet_gain=gains[(k/6)%4];
        production_fixture(17,channels,frames,15);
        if(!compare_call(2800+k,channels,frames,0xFFFF,1))return 1;++tests;
    }
    sample_rate=48000;wet_gain=0.5f;
    for(unsigned k=0;k<9;++k){
        production_fixture(17,2,1024,15);
        const uint32_t bad[]={0x7FC12345u,0x7F800000u,1u};
        if(k<3)memcpy(&sample_rate,&bad[k],4);
        else if(k<6)memcpy(&wet_gain,&bad[k-3],4);
        else {const uint64_t dbad[]={UINT64_C(0x7FF8000000001234),UINT64_C(0x7FF0000000000000),1};memcpy(ADDR(0x100CEC18),&dbad[k-6],8);}
        memcpy(initial,memory,sizeof memory);
        if(!compare_call(2850+k,2,1024,0xFFFF,0))return 1;++tests;
        sample_rate=48000;wet_gain=0.5f;
    }
    // Constructor layout: 0x2F4..0x313 contains float delay parameters.
    // These are not a second bank of pointers and must never be scanned as one.
    for(unsigned k=0;k<6;++k){
        unsigned channels=channels_list[k%3],frames=k/3?1024:480;
        production_fixture(17,channels,frames,15);
        for(unsigned j=0;j<8;++j)putf(0x20000+0x2F4+4*j,0.02f+0.007f*j);
        memcpy(initial,memory,sizeof memory);
        if(!compare_call(2900+k,channels,frames,0xFFFF,1))return 1;++tests;
    }
    // Both paths start every call from identical carried state. No object,
    // bank, ring, input/output or downmix reset occurs between calls.
    for(unsigned c=0;c<3;++c)for(unsigned n=0;n<2;++n){
        unsigned channels=channels_list[c],frames=n?1024:480;
        production_fixture(17,channels,frames,15);MEM32(0x20000+0x2D0)=8;
        memcpy(initial,memory,sizeof memory);
        for(unsigned k=0;k<64;++k){
            if(!compare_call(3000+128*c+64*n+k,channels,frames,0xFFFF,1))return 1;
            memcpy(initial,expected,sizeof memory);++tests;
        }
    }
    // Finite exponent extremes are admitted even if intermediates overflow.
    // A literal transcription must retain those operations and float spills.
    for(unsigned k=0;k<64;++k){
        production_fixture(17,2,480,15);
        const uint32_t values[]={0x7F7FFFFF,0xFF7FFFFF,0x00800000,0x80800000,
                                 0x7E800001,0xFE800001,0x3F800000,0xBF800000};
        for(unsigned j=0;j<960;++j)MEM32(0x40000+4*j)=values[(j+k)%8];
        const unsigned off[]={0x2C,0x30,0x34,0x38,0x3C,0x2CC,0x27C,0x2B8};
        MEM32(0x20000+off[k/8])=values[k%8];
        memcpy(initial,memory,sizeof memory);
        if(!compare_call(3900+k,2,480,0xFFFF,1))return 1;++tests;
    }
    // Every exceptional state class must fall back before the first write.
    for(unsigned k=0;k<18;++k){
        production_fixture(17,2,1024,15);
        const unsigned bad[]={0x40000,0x50000,0x60000,MEM32(0x20000+0x1F4)+7*4,MEM32(0x20000+0x1F8)+23*4,0x70000,0x81000,0x82000,0x83000};
        MEM32(bad[k%9])=k<9?0x7FC12345u:1u;memcpy(initial,memory,sizeof memory);
        if(!compare_call(4000+k,2,1024,0xFFFF,0))return 1;++tests;
    }
    for(unsigned k=0;k<24;++k){
        production_fixture(17,2,1024,15);
        switch(k%8){
          case 0:putf(0x20000+0x10,-0.01f);break;
          case 1:putf(0x20000+0x4C,1.001f);break;
          case 2:putf(0x20000+0x38,2.1f);break;
          case 3:putf(0x20000+0x2CC,1.0f);break;
          case 4:putf(0x20000+0x27C,1.01f);break;
          case 5:putf(0x20000+0x2B8,1.0f);break;
          case 6:for(unsigned j=0;j<2048;++j)MEM32(0x40000+4*j)=j%2?0x80000001u:1u;break;
          case 7:MEM32(0x20000+0x1F4)=MEM32(0x20000+0x1F8)+23*4;break;
        }
        memcpy(initial,memory,sizeof memory);
        if(!compare_call(4100+k,2,1024,0xFFFF,k%8<6?1:0))return 1;++tests;
    }
#if defined(__x86_64__) || defined(_M_X64)
    unsigned csr=_mm_getcsr();
    for(unsigned k=0;k<192;++k){
        unsigned channels=channels_list[k%3],frames=(k/3)%2?1024:480;
        unsigned mode=(k%96)/6,ftz=(mode&1)?0x8000:0,daz=(mode&2)?0x40:0,round=(mode/4)*0x2000;
        _mm_setcsr((csr&~0xE040u)|ftz|daz|round);
        production_fixture(17,channels,frames,15);
        if(k>=96){
            // Normal entry values that create subnormal intermediates. Exercise
            // float store/reload and promotion under every FTZ/DAZ/round mode.
            for(unsigned j=0;j<frames*channels;++j)putf(0x40000+4*j,j%2?-1e-30f:1e-30f);
            for(unsigned j=0;j<8;++j)putf(MEM32(0x20000+0x1F4)+4*j,0);
            for(unsigned j=0;j<24;++j)putf(MEM32(0x20000+0x1F8)+4*j,0);
            const unsigned states[]={0x24,0x28,0x44,0x48};
            for(unsigned j=0;j<4;++j)putf(0x20000+states[j],1e-30f);
            for(unsigned j=0;j<8;++j){putf(0x20000+0x1FC+4*j,1e-10f);putf(0x20000+0x21C+4*j,1e-10f);putf(0x20000+0x23C+4*j,1e-10f);putf(0x20000+0x25C+4*j,1e-10f);}
            const unsigned inj[]={0x294,0x29C,0x2A0,0x2A4};
            for(unsigned j=0;j<4;++j)putf(0x20000+inj[j],1e-10f);
            for(unsigned j=0;j<21;++j)if(j!=16)for(unsigned n=0;n<16;++n)putf(0x70000+0x1000*j+4*n,1e-30f);
            double zero=0;memcpy(ADDR(0x100CEC18),&zero,8);
            memcpy(initial,memory,sizeof memory);
        }
        if(!compare_call(5000+k,channels,frames,0xFFFF,1)){_mm_setcsr(csr);return 1;}
        ++tests;
    }
    _mm_setcsr(csr);
#endif
    unsigned visited=0;for(unsigned i=0;i<SS_EXPECT_REGIONS;++i){visited+=!!native_hits[i];if(!native_hits[i])printf("unvisited region %u\n",i);}
    printf("COUNTERS visited=%u native=%llu exceptional=%llu entry=%llu\n",visited,native_calls,exceptional_hits,entry_calls);
    if(SS_EXPECT_REGIONS!=1||visited!=1||native_hits[0]!=native_calls||!native_calls||exceptional_hits||entry_calls!=tests)return 2;
    printf("PASS Reverb %u cases, native regions %u/%u calls=%llu native=%llu exceptional=%llu\n",tests,visited,SS_EXPECT_REGIONS,entry_calls,native_calls,exceptional_hits);
BENCHMARK:
#if defined(__x86_64__) || defined(_M_X64)
    ;unsigned benchmark_csr=_mm_getcsr();
    if(getenv("SS_FMOD_REVERB_STRICT_BENCH") && !strcmp(getenv("SS_FMOD_REVERB_STRICT_BENCH"),"1"))_mm_setcsr((benchmark_csr&~0xE040u)|0x8040u);
#endif
    _putenv_s("SS_FMOD_DSP_STATS","0");_putenv_s("SS_FMOD_NATIVE_DSP_DISABLE","");_putenv_s("SS_FMOD_NATIVE_DSP","1");
#ifdef SS_DSP_TEST_WINDOW
    window_start=128;
#endif
    benchmark_reset=1;
#ifdef SS_DSP_TEST_YIELD
    recomp_yield_hook=NULL;
#endif
    for(unsigned layout=0;layout<2;++layout)for(unsigned c=0;c<3;++c){unsigned channels=channels_list[c];production_fixture(17,channels,1024,255);clock_t times[2];
      if(layout)large_rings(17,1);
      _putenv_s("SS_FMOD_DSP_STATS","1");unsigned long long before=native_calls;
      reset(channels,1024,0xFFFF);sub_1006C4AC();if(native_calls!=before+1)return 3;
      _putenv_s("SS_FMOD_DSP_STATS","0");
      unsigned iterations=1000;
#ifndef __OPTIMIZE__
      iterations=100;
#endif
      for(unsigned mode=0;mode<2;++mode){clock_t t=clock();for(unsigned j=0;j<iterations;++j){reset(channels,1024,0xFFFF);if(mode)sub_1006C4AC();else native_original();}times[mode]=clock()-t;}
      printf("Reverb %uch rings=%s %u x 1024 frames: lifted_us=%.3f native_us=%.3f speedup=%.3fx (includes identical state reset)\n",channels,layout?"production-sized":"256",iterations,1e6*times[0]/CLOCKS_PER_SEC/iterations,1e6*times[1]/CLOCKS_PER_SEC/iterations,(double)times[0]/times[1]);
    }
#if defined(__x86_64__) || defined(_M_X64)
    _mm_setcsr(benchmark_csr);
#endif
    return 0;
}
