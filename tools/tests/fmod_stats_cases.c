#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
int ss_fmod_dsp_stats_enabled(void);
void ss_fmod_dsp_note(uint32_t,uint32_t,unsigned,uint32_t);
static uint64_t now=1;
uint64_t ss_fmod_dsp_test_clock(void){return now;}
void ss_fmod_dsp_test_note(uint32_t f,uint32_t b,unsigned k,uint32_t n){}
int main(void){
    _putenv_s("SS_FMOD_DSP_STATS","");if(ss_fmod_dsp_stats_enabled())return 1;
    _putenv_s("SS_FMOD_DSP_STATS","0");if(ss_fmod_dsp_stats_enabled())return 2;
    _putenv_s("SS_FMOD_DSP_STATS","1");if(!ss_fmod_dsp_stats_enabled())return 3;
    ss_fmod_dsp_note(0x10055C82,0x80000002,0,480);
    ss_fmod_dsp_note(0x10055C82,0x80000002,1,480);
    ss_fmod_dsp_note(0x10055C82,0x10055D87,3,1);
    ss_fmod_dsp_note(0x1006C4AC,0x80000006,0,1024);
    now=5000000000ULL;ss_fmod_dsp_note(0x10055C82,0x80000002,0,480);
    fprintf(stderr,"BEFORE_THRESHOLD\n");
    now=5000000001ULL;ss_fmod_dsp_note(0x10055C82,0x80000002,0,480);
    fprintf(stderr,"AFTER_FIRST\n");
    now=5000000002ULL;ss_fmod_dsp_note(0x10055C82,0x80000002,0,480);
    fprintf(stderr,"BEFORE_SECOND\n");
    now=10000000001ULL;ss_fmod_dsp_note(0x10055C82,0x80000002,0,480);
    fprintf(stderr,"AFTER_SECOND\n");
    return 0;
}
