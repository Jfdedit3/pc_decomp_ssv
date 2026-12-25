static unsigned char initial[sizeof memory],expected[sizeof memory];
static uint32_t rng=0x5E81C3F;
static uint64_t native_hits[1024],exceptional_hits,entry_calls,entry_samples,native_calls;
uint64_t ss_fmod_dsp_test_clock(void){return 1;}
void ss_fmod_dsp_test_note(uint32_t f,uint32_t b,unsigned k,uint32_t n){if(k==3){if(b==0x10081C73)++native_hits[0];if(b==0x10081D92)++native_hits[1];if(b==0x10081E3B)++native_hits[2];}if(k==1)++native_calls;if(k==2)++exceptional_hits;if(k==0){++entry_calls;entry_samples+=n;}}
static uint32_t random32(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}
static void putf(uint32_t a,float f){memcpy(ADDR(a),&f,4);}
static void reset(unsigned phase,unsigned stride,unsigned input,unsigned output,unsigned cw){
    memcpy(memory,initial,sizeof memory);reset_fp();seed_fp();_fp_top=0;fp_push(1.234567890123);
    eax=0xAA;ebx=0xBB;ecx=0xCC;edx=0xDD;esp=0xF0000;ebp=0xEE;esi=0x11;edi=0x22;
    backedges=0;_fpu_cw=(uint16_t)cw;_fpu_cmp=1;
    MEM32(esp)=0xDEAD0000;MEM32(esp+4)=input;MEM32(esp+8)=phase;MEM32(esp+12)=stride;MEM32(esp+16)=output;
}
static void snapshot(uint32_t*r){uint32_t v[]={eax,ebx,ecx,edx,esp,ebp,esi,edi,flags[0],flags[1],flags[2],flags[3],backedges,fmod_physical_top(),g_fpu_tw,g_fpu_sw,_fpu_cw};memcpy(r,v,sizeof v);}
int main(void){
    const unsigned strides[]={0,1,2,3,6,16};unsigned tests=0;
    _putenv_s("SS_FMOD_NATIVE_DSP","1");_putenv_s("SS_FMOD_DSP_STATS","1");_putenv_s("SS_FMOD_NATIVE_DSP_DISABLE","");
    for(unsigned k=0;k<3072;k++){
        unsigned phase=k%16,stride=strides[(k/16)%6],cw=0x37F|(((k/96)%4)<<10),pattern=k/384;
        unsigned input=0x20000+(k/16)%4,table=0x4000+(k/96)%4,output=pattern==7&&stride==3?input:0x70000+(k/96)%4;
#ifdef SS_DSP_TEST_WINDOW
        window_start=k%3==0?9:k%3==1?128:248;
#endif
        memset(memory,0xA5,sizeof memory);MEM32(0x101C00F8)=table;
        double scale=pattern==4?1e10:32768.0;memcpy(ADDR(0x100CD0B0),&scale,8);
        for(unsigned j=0;j<544;j++)putf(table+4*j,pattern==0?0:pattern==4?1e10f:pattern==1?(float)((int)(random32()%2001)-1000)/1000:1);
        for(unsigned j=0;j<288;j++){
            uint32_t bits=random32();float v=pattern==0?0:pattern==4?1e10f:pattern==6?1e-40f:(float)((int)(random32()%4001)-2000)/1000;
            if(pattern==2||pattern==3)v=j?0:(phase%2?-1:1)*(pattern==2?0.5f/32768.0f:32767.5f/32768.0f);
            if(pattern==7)memcpy(&v,&bits,4);
            putf(input+4*j,v);
        }
        if(pattern==5){MEM32(input)=0x7FC12345;MEM32(table+4*(16-phase))=0x7F800000;}
        memcpy(initial,memory,sizeof memory);
        reset(phase,stride,input,output,cw);native_original();
        uint32_t want[17],got[17];double fp[8],actual_fp[8];int64_t shadow[8],actual_shadow[8];snapshot(want);
        memcpy(expected,memory,sizeof memory);fmod_snapshot_fp(fp,shadow);
        reset(phase,stride,input,output,cw);sub_10081C3F();snapshot(got);fmod_snapshot_fp(actual_fp,actual_shadow);
        if(memcmp(expected,memory,sizeof memory)||memcmp(want,got,sizeof want)||memcmp(fp,actual_fp,sizeof fp)||memcmp(shadow,actual_shadow,sizeof shadow)){
            unsigned a=0;while(a<sizeof memory&&expected[a]==memory[a])++a;
            printf("FAIL MPEG k=%u phase=%u stride=%u cw=%X pattern=%u mem=%X regs=%d fp=%d shadow=%d\n",k,phase,stride,cw,pattern,a,memcmp(want,got,sizeof want),memcmp(fp,_st,sizeof fp),memcmp(shadow,g_st_i64,sizeof shadow));
            if(a<sizeof memory)printf("words expected=%08X got=%08X\n",*(uint32_t*)(expected+(a&~3u)),*(uint32_t*)(memory+(a&~3u)));
            return 1;
        }
        ++tests;
    }
    unsigned visited=0;for(unsigned i=0;i<SS_EXPECT_REGIONS;i++)visited+=!!native_hits[i];
    printf("PASS MPEG %u cases, native regions %u/%u, calls=%llu samples=%llu exceptional=%llu\n",tests,visited,SS_EXPECT_REGIONS,(unsigned long long)entry_calls,(unsigned long long)entry_samples,(unsigned long long)exceptional_hits);
    if(visited!=SS_EXPECT_REGIONS||exceptional_hits||entry_calls!=tests||entry_samples!=32*tests||native_hits[0]+native_hits[1]+native_hits[2]!=native_calls*32)return 2;
    _putenv_s("SS_FMOD_DSP_STATS","0");
#ifdef SS_DSP_TEST_WINDOW
    window_start=128;
#endif
    memset(memory,0,sizeof memory);MEM32(0x101C00F8)=0x4000;double scale=32768;memcpy(ADDR(0x100CD0B0),&scale,8);
    for(unsigned j=0;j<544;j++)putf(0x4000+4*j,0.125f);for(unsigned j=0;j<288;j++)putf(0x20000+4*j,0.25f);memcpy(initial,memory,sizeof memory);
    clock_t times[2];for(unsigned mode=0;mode<2;mode++){
        reset(7,2,0x20000,0x70000,0x37F);clock_t t=clock();for(unsigned j=0;j<100000;j++){
            esp=0xF0000;MEM32(esp+4)=0x20000;MEM32(esp+8)=7;MEM32(esp+12)=2;MEM32(esp+16)=0x70000;
            if(mode)sub_10081C3F();else native_original();}times[mode]=clock()-t;}
    printf("MPEG lifted=%ld native=%ld speedup=%.3fx\n",(long)times[0],(long)times[1],(double)times[0]/times[1]);
    return 0;
}
