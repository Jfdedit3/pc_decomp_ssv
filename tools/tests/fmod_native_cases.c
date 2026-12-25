static unsigned char initial[sizeof memory], expected[sizeof memory];
static uint32_t rng=0x5E1234;
static uint64_t native_hits[1024], exceptional_hits, entry_calls, entry_samples;
uint64_t ss_fmod_dsp_test_clock(void) {return 1;}
void ss_fmod_dsp_test_note(uint32_t fn,uint32_t branch,unsigned kind,uint32_t samples) {
    if(kind==3 && branch<1024)++native_hits[branch];
    if(kind==2)++exceptional_hits;
    if(kind==0){++entry_calls;entry_samples+=samples;}
}
static uint32_t random32(void) { rng^=rng<<13; rng^=rng>>17; rng^=rng<<5; return rng; }
static void putf(uint32_t a,float f) { memcpy(ADDR(a),&f,4); }
static void reset(unsigned n,unsigned channels,unsigned input,unsigned output) {
    memcpy(memory,initial,sizeof memory);
    eax=0xAA;ebx=0xBB;ecx=0x1000;edx=0xDD;esp=0xF0000;ebp=0xEE;esi=0x11;edi=0x22;
    reset_fp();seed_fp();_fp_top=0;
    /* A live x87 caller value must survive the native sample call. */
    fp_push(1.234567890123);
    backedges=0;
    MEM32(esp)=0xDEAD0000;MEM32(esp+4)=input;MEM32(esp+8)=output;
    MEM32(esp+12)=n;MEM32(esp+16)=channels;
}
static void snapshot(uint32_t *r) {
    uint32_t v[]={eax,ebx,ecx,edx,esp,ebp,esi,edi,flags[0],flags[1],flags[2],flags[3],backedges,
        (g_fpu_top_bias-(unsigned)_fp_top)&7,g_fpu_tw,g_fpu_sw};
    memcpy(r,v,sizeof v);
}
static void snapshot_fp(double *values,int64_t *shadows) {
    unsigned top=(g_fpu_top_bias-(unsigned)_fp_top)&7;
    for(unsigned i=0;i<8;i++) {
        unsigned physical=(top+i)&7;
        /* Empty x87 payloads are stale storage, not guest stack values. */
        if(((g_fpu_tw>>(2*physical))&3)==3) { values[physical]=0; shadows[physical]=0; }
        else { values[physical]=_st[i]; shadows[physical]=g_st_i64[i]; }
    }
}
int main(void) {
    const unsigned counts[]={0,1,2,3,7,31,1024,4097};
    const uint32_t edge[]={0,0x80000000u,1,0x80000001u,0x7F800000u,0xFF800000u,0x7FC12345u,0x7F812345u,0x3F800000u,0x40000000u};
    unsigned tests=0;
    _putenv_s("SS_FMOD_NATIVE_DSP","1");
    _putenv_s("SS_FMOD_NATIVE_DSP_DISABLE","");
    _putenv_s("SS_FMOD_DSP_STATS","1");
    if(!ss_fmod_native_dsp_enabled(0x10055C82u))return 2;
    _putenv_s("SS_FMOD_NATIVE_DSP_DISABLE","100573D7,10055C82");
    if(ss_fmod_native_dsp_enabled(0x10055C82u))return 3;
    _putenv_s("SS_FMOD_NATIVE_DSP_DISABLE","");
    for(unsigned k=0;k<3264;k++) {
#ifdef SS_DSP_TEST_WINDOW
        window_start=k%3==0?9:k%3==1?128:248;
#endif
        unsigned n=counts[k%8], channels=(k/8)%17;
        unsigned input=0x20000+(k%4),output=k%4==0?input:k%4==1?input+4:k%4==2?input-4:0x60000+(k%4);
        memset(memory,0xA5,sizeof memory);
        memset(ADDR(0x1000),0,0x300);
        const uint32_t masks[]={0xFFFFFFFFu,0,0x55555555u,0xAAAAAAAAu,1,0x3F};
        MEM32(0x1024)=masks[(k/136)%6];
        for(unsigned j=0;j<64;j++)putf(0x1144+j*4,(float)((int)(random32()%100)-50)/100);
        for(unsigned j=0;j<4;j++)putf(0x1144+j*0x40,(float)((int)(random32()%100)-50)/100);
        putf(0x1244,1);putf(0x1248,-0.3f);putf(0x124C,0.1f);
        putf(0x1250,k%3==0?0:k%3==1?1:2);putf(0x1254,0.25f);putf(0x1258,-0.125f);
        putf(0x100EEC18,1e-20f);
        putf(0x100EEEB4,1e-20f);
        for(unsigned j=0;j<4;j++)putf(0x114C+j*4,(float)((int)(random32()%100)-50)/100);
        for(unsigned j=0;j<9;j++)putf(0x124C+j*4,(float)((int)(random32()%100)-50)/200);
        /* Restore biquad divisor and include gains 0, 1, >1. */
        putf(0x1244,1);putf(0x1250,k%3==0?0:k%3==1?1:2);
        if(k%17==0)MEM32(0x1254)=edge[k%10];
        if(k%19==0)putf(0x1244,0);
        if(k%23==0)MEM32(0x100EEEB4)=edge[k%10];
        if(k%29==0)MEM32(0x100EEC18)=edge[k%10];
        /* Second sweep guarantees bounded finite native work for every count,
         * channel count, mask and overlap arrangement. */
        if(k>=1632) {
            for(unsigned off=0x1244;off<0x12A0;off+=4)putf(off,0.125f);
            putf(0x1244,1);putf(0x100EEC18,1e-20f);putf(0x100EEEB4,1e-20f);
            if((k/136)%3) {
                float a1=(k/136)%3==1?-1.8f:-1.996f,a2=(k/136)%3==1?0.81f:0.996004f;
#if SS_DSP_LOW_PASS
                putf(0x1250,a1);putf(0x1254,a2);putf(0x1260,a1);putf(0x1264,a2);
#else
                putf(0x1248,a1);putf(0x124C,a2);
#endif
            }
        }
        for(unsigned j=0;j<n*channels+2;j++) {
            uint32_t bits=k%4==0?edge[(j+k)%10]:random32();
            if(k%4==3 || k>=1632){float f=(float)((int)(random32()%40001)-20000)/10000;memcpy(&bits,&f,4);}
            memcpy(ADDR(input+4*j),&bits,4);
        }
        memcpy(initial,memory,sizeof memory);
        trace_x87=(k==11);trace_phase="lifted";trace_sequence=0;
        reset(n,channels,input,output);native_original();trace_x87=0;
        uint32_t want[16],got[16];double fp[8];int64_t shadow[8];
        snapshot(want);memcpy(expected,memory,sizeof memory);snapshot_fp(fp,shadow);
        trace_x87=(k==11);trace_phase="adapted";trace_sequence=0;
        reset(n,channels,input,output);sub_10055C82();trace_x87=0;snapshot(got);
        double actual_fp[8];int64_t actual_shadow[8];snapshot_fp(actual_fp,actual_shadow);
        if(memcmp(expected,memory,sizeof memory)||memcmp(want,got,sizeof want)||memcmp(fp,actual_fp,sizeof fp)||memcmp(shadow,actual_shadow,sizeof shadow)) {
            unsigned a=0;while(a<sizeof memory && expected[a]==memory[a])++a;
            for(unsigned r=0;r<16;r++)if(want[r]!=got[r])printf("  state[%u] expected=%08X got=%08X\n",r,want[r],got[r]);
            for(unsigned r=0;r<8;r++)if(fp[r]!=actual_fp[r]||shadow[r]!=actual_shadow[r])printf("  physical-st[%u] tag=%u expected=%.17g/%lld got=%.17g/%lld\n",r,(want[14]>>(2*r))&3,fp[r],(long long)shadow[r],actual_fp[r],(long long)actual_shadow[r]);
            printf("FAIL case=%u n=%u channels=%u first-memory-offset=%X expected=%02X got=%02X regs=%d fp=%d shadow=%d\n",k,n,channels,a,a<sizeof memory?expected[a]:0,a<sizeof memory?memory[a]:0,memcmp(want,got,sizeof want),memcmp(fp,actual_fp,sizeof fp),memcmp(shadow,actual_shadow,sizeof shadow));return 1;
        }
        ++tests;
    }
    printf("PASS %u full-function cases (channels 0..16, six masks): all mapped memory, registers, flags, x87 slots/shadows, backedges\n",tests);
    for(unsigned i=0;i<SS_EXPECT_REGIONS;i++) {
        if(!native_hits[i]){printf("FAIL native region %u not executed\n",i);return 4;}
    }
    if(exceptional_hits){printf("FAIL bounded domain had %llu exceptional region bailouts\n",(unsigned long long)exceptional_hits);return 5;}
    if(entry_calls!=tests){printf("FAIL entry counter calls=%llu expected=%u\n",(unsigned long long)entry_calls,tests);return 6;}
    printf("PASS native coverage: %u/%u scalar regions executed; entry calls=%llu samples=%llu; exceptional region bailouts=0\n",SS_EXPECT_REGIONS,SS_EXPECT_REGIONS,(unsigned long long)entry_calls,(unsigned long long)entry_samples);
    fflush(stdout);
    _putenv_s("SS_FMOD_DSP_STATS","0");
#ifdef SS_DSP_TEST_WINDOW
    window_start=128; /* benchmark normal producer context, not recenter edges */
#endif
    /* Finite, stable benchmark; avoid measuring snapshots or comparisons. */
    const unsigned bench_channels[]={1,2,6,8,3,16};
    for(unsigned b=0;b<6;b++) {
        unsigned channels=bench_channels[b],iterations=channels==1?3000:300;
        memset(memory,0,sizeof memory);MEM32(0x1024)=0xFFFF;putf(0x1244,1);
#if SS_DSP_LOW_PASS
        putf(0x124C,0.5f);putf(0x1250,-0.4f);putf(0x1254,0.1f);putf(0x1258,0.2f);putf(0x125C,0.1f);
        putf(0x1260,-0.3f);putf(0x1264,0.05f);putf(0x1268,0.1f);putf(0x126C,0.05f);
#else
        putf(0x1248,-0.4f);putf(0x124C,0.1f);putf(0x1250,0.5f);putf(0x1254,0.1f);putf(0x1258,0.05f);
#endif
        for(unsigned j=0;j<1024*channels;j++)putf(0x20000+4*j,(float)(j%1024)/1024);
        memcpy(initial,memory,sizeof memory);clock_t times[2];
        for(unsigned mode=0;mode<2;mode++) {
            reset(1024,channels,0x20000,0x60000);clock_t t=clock();
            for(unsigned j=0;j<iterations;j++) {
                esp=0xF0000;ecx=0x1000;MEM32(esp+4)=0x20000;MEM32(esp+8)=0x60000;MEM32(esp+12)=1024;MEM32(esp+16)=channels;
                if(mode)sub_10055C82();else native_original();
            }
            times[mode]=clock()-t;
        }
        printf("x86 host filter channels=%u lifted=%ld native=%ld clock ticks speedup=%.3fx\n",channels,(long)times[0],(long)times[1],(double)times[0]/(double)times[1]);
    }
    return 0;
}
