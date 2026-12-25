#ifndef SS_LIVERY_H
#define SS_LIVERY_H
#include <stdint.h>
int ss_livery_trace(void);
int ss_livery_cache(void);
int ss_livery_baking(void);
void ss_livery_enter(uint32_t pc, uint32_t object, uint32_t caller);
void ss_livery_site(uint32_t target, uint32_t site);
void ss_livery_leave(uint32_t pc);
void ss_livery_present(void);
void ss_livery_read(uint32_t src, uint32_t dst, uint32_t w, uint32_t h, int skipped);
#endif
