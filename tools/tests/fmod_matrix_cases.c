static unsigned char initial[sizeof memory], expected[sizeof memory];
static uint32_t rng=0x5E4F180;
static uint64_t native_hits[1024],ramp_hits[1024], exceptional_hits, entry_calls;
uint64_t ss_fmod_dsp_test_clock(void){return 1;}
void ss_fmod_dsp_test_note(uint32_t f,uint32_t b,unsigned k,uint32_t n){if(k==3&&b<1024){if(f==0x1004F180)++native_hits[b];if(f==0x1004E503)++ramp_hits[b];}if(k==2)++exceptional_hits;if(k==0&&f==0x1004F180)++entry_calls;}
static uint32_t random32(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}
static void putf(uint32_t a,float f){memcpy(ADDR(a),&f,4);}
static void reset(unsigned n,unsigned ni,unsigned no,unsigned src,unsigned dst){
    memcpy(memory,initial,sizeof memory);reset_fp();seed_fp();_fp_top=0;fp_push(1.234567890123);
    eax=0xAA;ebx=0xBB;ecx=0x1000;edx=0xDD;esp=0xF0000;ebp=0xEE;esi=0x11;edi=0x22;
    memset(_xmm,0,sizeof _xmm);_fpu_cmp=1;backedges=0;
    MEM32(esp)=0xDEAD0000;MEM32(esp+4)=src;MEM32(esp+8)=dst;
    MEM32(esp+12)=ni;MEM32(esp+16)=no;MEM32(esp+20)=n;
}
static void snapshot(uint32_t *r){uint32_t v[]={eax,ebx,ecx,edx,esp,ebp,esi,edi,flags[0],flags[1],flags[2],flags[3],backedges,fmod_physical_top(),g_fpu_tw,g_fpu_sw,_fpu_cmp};memcpy(r,v,sizeof v);}
static void setup(unsigned n,unsigned ni,unsigned no,unsigned src,unsigned dst,unsigned ramp,unsigned pattern){
    memset(memory,0xA5,sizeof memory);memset(ADDR(0x1000),0,0x200);
    MEM16(0x1024)=ni;MEM16(0x1026)=no;MEM16(0x10F0)=ramp;
    putf(0x10F4,pattern%3==0?0:pattern%3==1?1:2);
    putf(0x100CD218,1e-8f);
    for(unsigned row=0;row<ni;row++){
        MEM32(0x1028+4*row)=0x3000+row*0x80;
        MEM32(0x1068+4*row)=0x5000+row*0x80;
        MEM32(0x10A8+4*row)=0x7000+row*0x80;
        for(unsigned col=0;col<no;col++){
            float value=(float)((int)(random32()%2001)-1000)/1000;
            putf(0x3000+row*0x80+col*4,value);
            putf(0x5000+row*0x80+col*4,pattern%4==0?0:value);
            putf(0x7000+row*0x80+col*4,(float)((int)((row+col+pattern)%3)-1)*0.001f*(float)(col+1));
        }
    }
    if(pattern>=3456 && pattern<6912){
        unsigned shape=(pattern/288)%3;
        MEM16(0x1024)=shape==0?0:shape==1?ni/2:ni;
        MEM16(0x1026)=shape==0?no:shape==1?no/2:0;
        if(!ramp)for(unsigned row=0;row<ni;row+=2)MEM32(0x1068+4*row)=0;
    }
    if(pattern>=6912){
        unsigned identity=pattern<8640;
        MEM16(0x1024)=ni;MEM16(0x1026)=no;putf(0x10F4,1);
        for(unsigned row=0;row<ni;row++){
            MEM32(0x1068+4*row)=0x5000+row*0x80;
            for(unsigned col=0;col<no;col++){
                float v=identity?(row==col?1.0f:0.0f):(col==0?(float)(row+1)/ni:0.0f);
                putf(0x3000+row*0x80+col*4,v);putf(0x5000+row*0x80+col*4,v);putf(0x7000+row*0x80+col*4,0);
            }
        }
    }
    for(unsigned j=0;j<n*no+8;j++)putf(dst+4*j,(float)((int)(random32()%2001)-1000)/1000);
    for(unsigned j=0;j<n*ni+8;j++)putf(src+4*j,(float)((int)(random32()%4001)-2000)/1000);
    if(pattern%11==10 && n){MEM32(src)=0x7FC12345;}
    if(pattern%13==12 && n){MEM32(dst)=0x7F812345;}
    if(pattern%17==16 && ni && no)MEM32(0x5000+(ni-1)*0x80+4*(no-1))=0x7FC12345;
    memcpy(initial,memory,sizeof memory);
}
int main(void){
    const unsigned counts[]={0,1,2,3,7,31,1024,4097},channels[]={1,2,3,6,8,16};
    unsigned tests=0;
    _putenv_s("SS_FMOD_NATIVE_DSP","1");_putenv_s("SS_FMOD_DSP_STATS","1");_putenv_s("SS_FMOD_NATIVE_DSP_DISABLE","");
    for(unsigned k=0;k<10368;k++){
        unsigned n=counts[k%8],ni=channels[(k/8)%6],no=channels[(k/48)%6],mode=(k/288)%6;
        unsigned src=0x20000+k%4,dst=mode%3==0&&ni==no?src:mode%3==1?src+4:0x70000+k%4;
        if(k>=1728)dst=0x70000+k%4;
        unsigned ramp=mode%3==0?0:mode%3==1?(n?n/2+1:1):n+3;
        if(k>=8640 && mode%3==2)ramp=n;
        feature_sse=mode/3;
#ifdef SS_DSP_TEST_WINDOW
        window_start=k%3==0?9:k%3==1?128:248;
#endif
        setup(n,ni,no,src,dst,ramp,k);
        reset(n,ni,no,src,dst);native_original();
        uint32_t want[17],got[17];double fp[8],actual_fp[8];int64_t shadow[8],actual_shadow[8];xmm_t xmm[8],actual_xmm[8];
        snapshot(want);memcpy(expected,memory,sizeof memory);fmod_snapshot_fp(fp,shadow);memcpy(xmm,_xmm,sizeof xmm);
        reset(n,ni,no,src,dst);sub_1004F180();snapshot(got);fmod_snapshot_fp(actual_fp,actual_shadow);memcpy(actual_xmm,_xmm,sizeof actual_xmm);
        if(memcmp(expected,memory,sizeof memory)||memcmp(want,got,sizeof want)||memcmp(fp,actual_fp,sizeof fp)||memcmp(shadow,actual_shadow,sizeof shadow)||memcmp(xmm,actual_xmm,sizeof xmm)){
            unsigned a=0;while(a<sizeof memory&&expected[a]==memory[a])++a;
            for(unsigned r=0;r<17;r++)if(want[r]!=got[r])printf("  state[%u] expected=%08X got=%08X\n",r,want[r],got[r]);
            for(unsigned r=0;r<8;r++)if(fp[r]!=actual_fp[r]||shadow[r]!=actual_shadow[r])printf("  physical-st[%u] expected=%.17g/%lld got=%.17g/%lld\n",r,fp[r],(long long)shadow[r],actual_fp[r],(long long)actual_shadow[r]);
            printf("FAIL matrix k=%u n=%u %u->%u ramp=%u SSE=%u mem=%X regs=%d fp=%d shadow=%d xmm=%d\n",k,n,ni,no,ramp,feature_sse,a,memcmp(want,got,sizeof want),memcmp(fp,actual_fp,sizeof fp),memcmp(shadow,actual_shadow,sizeof shadow),memcmp(xmm,actual_xmm,sizeof xmm));return 1;
        }
        ++tests;
    }
    unsigned visited=0;for(unsigned i=0;i<SS_EXPECT_REGIONS;i++)visited+=!!native_hits[i];
    printf("PASS matrix %u cases; native regions executed %u/%u; calls=%llu exceptional=%llu\n",tests,visited,SS_EXPECT_REGIONS,(unsigned long long)entry_calls,(unsigned long long)exceptional_hits);
    if(visited!=SS_EXPECT_REGIONS){printf("matrix unvisited region IDs:");for(unsigned i=0;i<SS_EXPECT_REGIONS;i++)if(!native_hits[i])printf(" %u",i);puts("");}
    unsigned ramps=0;for(unsigned i=0;i<SS_EXPECT_RAMP_REGIONS;i++)ramps+=!!ramp_hits[i];
    printf("matrix native ramp regions executed %u/%u\n",ramps,SS_EXPECT_RAMP_REGIONS);
    if(entry_calls!=tests || exceptional_hits || visited!=SS_EXPECT_REGIONS || ramps!=SS_EXPECT_RAMP_REGIONS)return 2;
    /* Original permits null output without reading either input or object.
     * Protect the low page so a speculative guard read cannot pass silently. */
    unsigned null_cases=0;strict_null=1;
    for(unsigned enabled=0;enabled<2;enabled++)for(unsigned null_this=0;null_this<2;null_this++)for(unsigned null_input=0;null_input<2;null_input++){
        unsigned src=null_input?0:0x20000;_putenv_s("SS_FMOD_NATIVE_DSP",enabled?"1":"0");
        reset(7,2,2,src,0);if(null_this)ecx=0;native_original();
        uint32_t want[17],got[17];double fp[8],actual_fp[8];int64_t shadow[8],actual_shadow[8];snapshot(want);
        memcpy(expected,memory,sizeof memory);fmod_snapshot_fp(fp,shadow);
        reset(7,2,2,src,0);if(null_this)ecx=0;sub_1004F180();snapshot(got);fmod_snapshot_fp(actual_fp,actual_shadow);
        if(memcmp(expected,memory,sizeof memory)||memcmp(want,got,sizeof want)||memcmp(fp,actual_fp,sizeof fp)||memcmp(shadow,actual_shadow,sizeof shadow))return 7;
        ++null_cases;
    }
    strict_null=0;_putenv_s("SS_FMOD_NATIVE_DSP","1");
    printf("PASS matrix %u null-output/object/input cases with protected low page\n",null_cases);
    _putenv_s("SS_FMOD_DSP_STATS","0");
#ifdef SS_DSP_TEST_WINDOW
    window_start=128;
#endif
    for(unsigned ni=2;ni<=6;ni+=4)for(unsigned full_ramp=0;full_ramp<2;full_ramp++){
        unsigned no=2,ramp=full_ramp?1024:0;setup(1024,ni,no,0x20000,0x70000,ramp,1);
        for(unsigned row=0;row<ni;row++)for(unsigned col=0;col<no;col++)putf(0x7000+row*0x80+4*col,0);
        memcpy(initial,memory,sizeof memory);feature_sse=0;clock_t times[2];
        for(unsigned mode=0;mode<2;mode++){reset(1024,ni,no,0x20000,0x70000);clock_t t=clock();for(unsigned j=0;j<3000;j++){
            esp=0xF0000;ecx=0x1000;MEM32(esp+4)=0x20000;MEM32(esp+8)=0x70000;MEM32(esp+12)=ni;MEM32(esp+16)=no;MEM32(esp+20)=1024;
            MEM16(0x10F0)=ramp;
            if(mode)sub_1004F180();else native_original();}times[mode]=clock()-t;}
        printf("matrix %u->%u ramp=%u lifted=%ld native=%ld speedup=%.3fx\n",ni,no,ramp,(long)times[0],(long)times[1],(double)times[0]/times[1]);
    }
    return 0;
}
