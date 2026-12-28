#ifndef SS_BOA_H
#define SS_BOA_H
int ss_boa_get(unsigned option);
void ss_boa_set(unsigned option, int value);
void ss_boa_present(void);
enum { BOA_BLUR, BOA_VIGNETTE, BOA_GRADIENT, BOA_FLARE, BOA_SHAKE, BOA_DEBAND, BOA_ANISO, BOA_AA, BOA_SHARPEN, BOA_SOFTNESS, BOA_SHADOW_DISTANCE, BOA_RIVALS, BOA_COUNT };
#endif
