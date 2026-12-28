/* Failure paths only: successful draws never read the clock or the scene epoch. */
#ifndef D3D9_RETRY_H
#define D3D9_RETRY_H
typedef struct {
    uint64_t at, memory;
    unsigned failures, epoch;
} d3d_retry;
unsigned d3d_shader_retry_generation(void);
void d3d_shader_retry_scene(void);
uint64_t d3d_shader_memory_epoch(void);
static inline int d3d_retry_ready(const d3d_retry *r)
{
    if (!r->failures || r->epoch != d3d_shader_retry_generation()) return 1;
    uint64_t delay = r->failures == 1 ? 500000000ull : r->failures == 2 ? 5000000000ull : 30000000000ull;
    if (r->memory != d3d_shader_memory_epoch()) delay = 500000000ull;
    return void_perf_now_ns() - r->at >= delay;
}
static inline void d3d_retry_failed(d3d_retry *r)
{
    unsigned epoch = d3d_shader_retry_generation();
    if (r->epoch != epoch) r->failures = 0;
    if (r->failures < 3) ++r->failures;
    r->epoch = epoch;
    r->memory = d3d_shader_memory_epoch();
    r->at = void_perf_now_ns();
}
static inline void d3d_retry_success(d3d_retry *r) { r->failures = 0; }
#endif
