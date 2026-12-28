/* CPU palette observations and nonblocking storage reuse. Render thread only. */
#include <math.h>
extern uint32_t d3d_gl_frames_sent, d3d_gl_frames_done;
int d3d_gl_ring_active(void);
#define PALETTE_NAMES 32u
enum { PAL_NONFINITE=1, PAL_LONG=2, PAL_SCALE=4, PAL_RESET=8, PAL_FAR=16, PAL_FLIP=32, PAL_ABSOLUTE=64 };
typedef struct palette_entry {
    struct palette_entry *next;
    d3d_texture *texture;
    float *image;
    GLuint names[PALETTE_NAMES];
    uint32_t read_frame[PALETTE_NAMES], read_valid[PALETTE_NAMES];
    unsigned count, current, matrix, points, valid, vertex;
    uint32_t frame, updates, peak, tid, caller, last_read, read_known;
    uint32_t upload_texture, upload_width, upload_vb, upload_vb_size;
    uint64_t serial, checked_serial, span_serial;
    int separated;
} palette_entry;
static palette_entry *palettes[256];
static struct {
    uint64_t uploads, matrices, bad, nonfinite, long_rows, scale, reset, far, flip, points, absolute;
    uint64_t check_ns, ring_ns, bytes, partial, busy_updates, inplace_busy, untracked, observation_failed;
    uint64_t renames, allocations, allocation_failed, no_free, subset_draws, index_bad, unchecked, range_vertices, range_deferred;
    uint32_t max_updates, logged[7], range_logged, allocation_logged, earlier_logged;
} palette_stats;
static int palette_growth_stopped;
static int palette_observation_stopped;
static uint32_t palette_retry_frame;
static uint32_t palette_present_serial;
static unsigned palette_end_pending;
static void palette_retry(void)
{
    if ((palette_growth_stopped || palette_observation_stopped) &&
        (int32_t)(palette_present_serial-palette_retry_frame)>=0)
        palette_growth_stopped=palette_observation_stopped=0;
}
static void palette_backoff(void)
{
    palette_growth_stopped=1; palette_retry_frame=palette_present_serial+60u;
}
/* Optional diagnostic capture; production leaves it unset. */
void (*d3d_palette_bad_hook)(uint32_t frame);

static int palette_candidate(const d3d_texture *t)
{
    return t && t->gl && t->format == 116 && t->height == 1 && t->levels == 1 &&
        t->target == GL_TEXTURE_2D && !(t->usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)) &&
        !__atomic_load_n(&t->lockshadow_gpu, __ATOMIC_ACQUIRE);
}
static palette_entry *palette_find(d3d_texture *t, int create)
{
    unsigned h = ((uintptr_t)t >> 4) & 255u;
    for (palette_entry *p = palettes[h]; p; p = p->next) if (p->texture == t) return p;
    palette_retry();
    if (!create || palette_observation_stopped) return NULL;
    palette_entry *p = calloc(1, sizeof *p);
    if (p) p->image = calloc(t->width, 16u);
    if (!p || !p->image) {
        free(p); palette_backoff(); palette_observation_stopped=1;
        ++palette_stats.allocation_failed; ++palette_stats.observation_failed;
        if (palette_stats.allocation_logged<8) {
            ++palette_stats.allocation_logged;
            void_log("[palette-ring] observation allocation failed; growth paused 60 frames, original upload retained");
        }
        return NULL;
    }
    p->texture = t; p->frame = UINT32_MAX;
    p->next = palettes[h]; palettes[h] = p;
    return p;
}
static float palette_det(const float *m)
{
    return m[0]*(m[5]*m[10]-m[6]*m[9]) - m[1]*(m[4]*m[10]-m[6]*m[8]) + m[2]*(m[4]*m[9]-m[5]*m[8]);
}
/* Observations only: zero bases may hide a piece, scale/reflection may be intentional. */
static unsigned palette_check(const float *m, const float *prev, int recent, float *norm, float *jump)
{
    unsigned reason = 0, zero = 1;
    *norm = 0; *jump = 0;
    for (unsigned i=0; i<12; ++i) if (!isfinite(m[i])) reason |= PAL_NONFINITE;
    for (unsigned r=0; r<3; ++r) {
        const float *v=m+4*r;
        float n=v[0]*v[0]+v[1]*v[1]+v[2]*v[2];
        if (v[0]!=0 || v[1]!=0 || v[2]!=0) zero=0;
        if (n>*norm) *norm=n;
        if (n>4) reason |= PAL_LONG;
        if (n<0.25f) reason |= PAL_SCALE;
    }
    if (fabsf(m[3])>1e4f || fabsf(m[7])>1e4f || fabsf(m[11])>1e4f) reason |= PAL_ABSOLUTE;
    if (zero && !(reason & PAL_NONFINITE)) return PAL_RESET | (reason & PAL_ABSOLUTE);
    float det=palette_det(m);
    if (isfinite(det) && fabsf(det)<1e-8f) reason |= PAL_SCALE;
    if (recent && fabsf(palette_det(prev))>=1e-8f) {
        float x=m[3]-prev[3], y=m[7]-prev[7], z=m[11]-prev[11];
        *jump=x*x+y*y+z*z;
        if (*jump>10000) reason |= PAL_FAR;
        if (isfinite(det) && det*palette_det(prev)<0) reason |= PAL_FLIP;
    }
    return reason;
}
/* One line per upload, with separate budgets. Reset data cannot spend fault budgets. */
static void palette_validate(palette_entry *p, const float *src, unsigned x, unsigned w,
    uint32_t frame, uint32_t tid, uint32_t caller, int recent)
{
    if (p->checked_serial==p->serial) return;
    p->checked_serial=p->serial;
    unsigned mask=0, bad=0, worst=0, rank=0;
    float largest=0, worst_norm=-1, worst_jump=0, worst_m[12]={0}, worst_prev[12]={0};
    unsigned step=p->matrix ? 3u : 1u;
    for (unsigned slot=x/step; slot<(x+w+step-1)/step && slot<p->texture->width/step; ++slot) {
        float m[12]={0}, previous[12]={0}, norm=0, jump=0;
        unsigned start=slot*step, reason=0;
        memcpy(previous,p->image+start*4,step*16);
        memcpy(m,previous,step*16);
        for (unsigned texel=start; texel<start+step; ++texel)
            if (texel>=x && texel<x+w) memcpy(m+(texel-start)*4,src+(texel-x)*4,16);
        if (p->matrix) {
            reason=palette_check(m,previous,recent,&norm,&jump); ++palette_stats.matrices;
        } else {
            for (unsigned i=0;i<4;++i) {
                if (!isfinite(m[i])) reason |= PAL_NONFINITE;
                else if (fabsf(m[i])>1e4f) reason |= PAL_ABSOLUTE;
            }
            ++palette_stats.points;
        }
        palette_stats.nonfinite += !!(reason&PAL_NONFINITE); palette_stats.long_rows += !!(reason&PAL_LONG);
        palette_stats.scale += !!(reason&PAL_SCALE); palette_stats.reset += !!(reason&PAL_RESET);
        palette_stats.far += !!(reason&PAL_FAR); palette_stats.flip += !!(reason&PAL_FLIP);
        palette_stats.absolute += !!(reason&PAL_ABSOLUTE);
        if (norm>largest) largest=norm;
        if (!reason) continue;
        ++bad; mask |= reason;
        unsigned severity=(reason&PAL_NONFINITE)?6:(reason&PAL_LONG)?5:(reason&(PAL_FAR|PAL_ABSOLUTE))?4:
            (reason&PAL_SCALE)?3:(reason&PAL_FLIP)?2:1;
        if (severity>rank || (severity==rank && norm>worst_norm)) {
            rank=severity; worst=slot; worst_norm=norm; worst_jump=jump;
            memcpy(worst_m,m,sizeof m); memcpy(worst_prev,previous,sizeof previous);
        }
    }
    if (!bad) return;
    ++palette_stats.bad;
    if (d3d_palette_bad_hook) d3d_palette_bad_hook(frame);
    static const unsigned reasons[7]={PAL_NONFINITE,PAL_LONG,PAL_ABSOLUTE,PAL_FAR,PAL_SCALE,PAL_FLIP,PAL_RESET};
    static const unsigned budgets[7]={8,8,4,4,4,4,4};
    for (unsigned i=0;i<7;++i) if ((mask&reasons[i]) && palette_stats.logged[i]<budgets[i]) {
        ++palette_stats.logged[i];
        void_log("[palette-bad] frame=%u texture=%08X width=%u slot_kind=%s reason=%u budget_reason=%u bad_slots=%u worst_slot=%u max_norm2=%.9g jump2=%.9g recent=%u tid=%x caller=%08X m=%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g prev=%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g",
            frame,p->texture->com.guest,p->texture->width,p->matrix?"matrix16":"points18",mask,reasons[i],bad,worst,
            (double)largest,(double)worst_jump,recent,tid,caller,
            (double)worst_m[0],(double)worst_m[1],(double)worst_m[2],(double)worst_m[3],
            (double)worst_m[4],(double)worst_m[5],(double)worst_m[6],(double)worst_m[7],
            (double)worst_m[8],(double)worst_m[9],(double)worst_m[10],(double)worst_m[11],
            (double)worst_prev[0],(double)worst_prev[1],(double)worst_prev[2],(double)worst_prev[3],
            (double)worst_prev[4],(double)worst_prev[5],(double)worst_prev[6],(double)worst_prev[7],
            (double)worst_prev[8],(double)worst_prev[9],(double)worst_prev[10],(double)worst_prev[11]);
        break;
    }
}
static int palette_in_use(const palette_entry *p)
{
    return p->read_known && (!d3d_gl_ring_active() || (int32_t)(d3d_gl_frames_done-p->last_read)<0);
}
/* Slot17 is motion IDs. Slot18 gets finite/huge-value checks, not affine assumptions. */
void d3d_palette_draw(d3d_texture *t, int slot, const float *packed)
{
    if (!palette_candidate(t)) return;
    palette_entry *p=palette_find(t,1);
    if (!p) return;
    p->vertex=1;
    int classified=0;
    if (slot==16 && !p->matrix && t->width%3u==0 &&
        fabsf(packed[0]*t->width-3)<0.001f && fabsf(packed[1]*t->width-0.5f)<0.001f &&
        fabsf(packed[2]*t->width-1)<0.001f) { p->matrix=1; classified=1; }
    if (slot==18 && !p->matrix && !p->points) { p->points=1; classified=1; }
    if (classified) {
        p->span_serial=p->serial-1; /* A newly identified layout must be checked again. */
        uint64_t begin=void_perf_now_ns();
        if (p->valid) palette_validate(p,p->image,0,t->width,p->frame,p->tid,p->caller,0);
        palette_stats.check_ns += void_perf_now_ns()-begin;
        static unsigned sources;
        if (sources<16) {
            ++sources;
            void_log("[palette-source] texture=%08X width=%u slot=%d check=%s frame=%u tid=%x caller=%08X",
                t->com.guest,t->width,slot,p->matrix?"affine":"finite-abs1e4",p->frame,p->tid,p->caller);
        }
    }
    p->last_read=d3d_gl_frames_sent+1u; p->read_known=1;
    if (p->count) { p->read_frame[p->current]=p->last_read; p->read_valid[p->current]=1; }
}
static void palette_observe(palette_entry *p, const float *src, unsigned x, unsigned w,
    uint32_t frame, uint32_t tid, uint32_t caller)
{
    uint64_t begin=void_perf_now_ns();
    ++p->serial;
    if ((p->matrix || p->points) && (p->valid || (!x && w==p->texture->width)))
        palette_validate(p,src,x,w,frame,tid,caller,p->valid && frame-p->frame<=3u);
    else if (!p->valid && (x || w!=p->texture->width)) ++palette_stats.partial;
    memcpy(p->image+x*4,src,(size_t)w*16);
    if (!x && w==p->texture->width) p->valid=1;
    ++palette_stats.uploads;
    if (palette_in_use(p)) {
        ++palette_stats.busy_updates;
        if (!d3d_gl_ring_active()) ++palette_stats.untracked;
    }
    if (p->frame!=frame) { p->frame=frame; p->updates=0; }
    if (++p->updates>p->peak) p->peak=p->updates;
    if (p->peak>palette_stats.max_updates) palette_stats.max_updates=p->peak;
    p->tid=tid; p->caller=caller;
    palette_stats.check_ns += void_perf_now_ns()-begin;
}
static int palette_ring_enabled(void)
{
    static int value=-1;
    if (value<0) {
        const char *s=getenv("SS_PALETTE_RING");
        /* No measured GPU benefit yet. Single-view guest palettes already rotate three textures. */
        value=s && atoi(s)!=0;
        void_log("[palette-ring] enabled=%d default=0 cap=%u completion=streaming-ring waits=0",value,PALETTE_NAMES);
    }
    return value;
}
/* Only take another name while the current one's last draw is unfinished. Never wait here. */
static int palette_rename(palette_entry *p)
{
    if (!palette_in_use(p)) return 0;
    uint64_t begin=void_perf_now_ns();
    d3d_texture *t=p->texture;
    if (!p->valid || !p->vertex || !palette_ring_enabled() || !d3d_gl_ring_active()) goto inplace;
    if (!p->count) {
        p->names[0]=t->gl; p->count=1;
        p->read_frame[0]=p->last_read; p->read_valid[0]=p->read_known;
    }
    unsigned next;
    for (next=0;next<p->count;++next)
        if (next!=p->current && (!p->read_valid[next] || (int32_t)(d3d_gl_frames_done-p->read_frame[next])>=0)) break;
    if (next==p->count) {
        palette_retry();
        if (palette_growth_stopped || p->count==PALETTE_NAMES) { ++palette_stats.no_free; goto inplace; }
        GLenum error=GL_NO_ERROR;
        d3d_gl_settle_errors();
        for (unsigned i=0;i<8;++i) {
            GLenum earlier=glGetError();
            if (earlier==GL_NO_ERROR) break;
            if (palette_stats.earlier_logged<8) {
                ++palette_stats.earlier_logged;
                void_log("[palette-ring] earlier GL error=%04X",earlier);
            }
        }
        GLuint name=0;
        {
            glGenTextures(1,&name); error=glGetError();
            if (name && error==GL_NO_ERROR) {
                d3d_gl_upload_unit(); glBindTexture(GL_TEXTURE_2D,name);
                glTexStorage2D(GL_TEXTURE_2D,1,GL_RGBA32F,(GLsizei)t->width,1);
                error=glGetError();
                if (error==GL_NO_ERROR) { glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAX_LEVEL,0); error=glGetError(); }
            }
        }
        if (!name || error!=GL_NO_ERROR) {
            if (name) { d3d_gl_forget_texture(name); glDeleteTextures(1,&name); }
            d3d_gl_upload_unit(); glBindTexture(GL_TEXTURE_2D,t->gl);
            palette_backoff(); ++palette_stats.allocation_failed;
            if (palette_stats.allocation_logged<8) {
                ++palette_stats.allocation_logged;
                void_log("[palette-ring] allocation failed error=%04X; growth paused 60 frames, original upload retained",error);
            }
            goto inplace;
        }
        p->names[next]=name; ++p->count; ++palette_stats.allocations;
        palette_stats.bytes += (uint64_t)t->width*16;
        gm_set(&p->names[next],(uint64_t)t->width*16,0,GL_RGBA32F,116,t->width,1,1);
    }
    t->gl=p->names[next]; p->current=next;
    p->last_read=p->read_frame[next]; p->read_known=p->read_valid[next];
    ++palette_stats.renames;
    palette_stats.ring_ns += void_perf_now_ns()-begin;
    return 1;
inplace:
    ++palette_stats.inplace_busy;
    palette_stats.ring_ns += void_perf_now_ns()-begin;
    return 0;
}
static void palette_drop(d3d_texture *t)
{
    unsigned h=((uintptr_t)t>>4)&255u;
    for (palette_entry **link=&palettes[h];*link;link=&(*link)->next) if ((*link)->texture==t) {
        palette_entry *p=*link; *link=p->next;
        for (unsigned i=0;i<p->count;++i) {
            if (i) { gm_remove(&p->names[i]); palette_stats.bytes-=(uint64_t)t->width*16; }
            if (p->names[i]!=t->gl) { d3d_gl_forget_texture(p->names[i]); glDeleteTextures(1,&p->names[i]); }
        }
        free(p->image); free(p); return;
    }
}
typedef struct { uint32_t frame, end_race; } palette_summary_args;
static void debris_summary(uint32_t frame);
static void palette_summary(void *arg)
{
    const palette_summary_args *a=arg;
    debris_summary(a->frame);
    (void)palette_ring_enabled();
    void_log("[palette-count] frame=%u end_race=%u cumulative=1 uploads=%llu matrices=%llu points18=%llu bad=%llu nonfinite=%llu long_rows=%llu scale=%llu reset_hidden=%llu far=%llu flip=%llu abs1e4=%llu check_ns_per_upload=%llu ring_ns_per_upload=%llu max_updates=%u busy_updates=%llu inplace_busy=%llu untracked_rewrites=%llu renames=%llu allocations=%llu allocation_failed=%llu no_free=%llu waits=0 extra_gpu_bytes=%llu partial_skipped=%llu subset_draws=%llu index_bad=%llu range_unchecked=%llu range_vertices=%llu range_deferred=%llu observation_failed=%llu slot16=affine-c40-only slot17=ids-unchecked slot18=finite-abs1e4 slot19=unchecked",
        a->frame,a->end_race,(unsigned long long)palette_stats.uploads,(unsigned long long)palette_stats.matrices,
        (unsigned long long)palette_stats.points,(unsigned long long)palette_stats.bad,(unsigned long long)palette_stats.nonfinite,
        (unsigned long long)palette_stats.long_rows,(unsigned long long)palette_stats.scale,(unsigned long long)palette_stats.reset,
        (unsigned long long)palette_stats.far,(unsigned long long)palette_stats.flip,(unsigned long long)palette_stats.absolute,
        (unsigned long long)(palette_stats.check_ns/(palette_stats.uploads?palette_stats.uploads:1)),
        (unsigned long long)(palette_stats.ring_ns/(palette_stats.uploads?palette_stats.uploads:1)),palette_stats.max_updates,
        (unsigned long long)palette_stats.busy_updates,(unsigned long long)palette_stats.inplace_busy,
        (unsigned long long)palette_stats.untracked,(unsigned long long)palette_stats.renames,
        (unsigned long long)palette_stats.allocations,(unsigned long long)palette_stats.allocation_failed,
        (unsigned long long)palette_stats.no_free,(unsigned long long)palette_stats.bytes,(unsigned long long)palette_stats.partial,
        (unsigned long long)palette_stats.subset_draws,(unsigned long long)palette_stats.index_bad,(unsigned long long)palette_stats.unchecked,
        (unsigned long long)palette_stats.range_vertices,(unsigned long long)palette_stats.range_deferred,
        (unsigned long long)palette_stats.observation_failed);
}
void d3d_palette_race_end(void)
{
    __atomic_store_n(&palette_end_pending,1u,__ATOMIC_RELEASE);
}
void d3d_palette_present(uint32_t frame)
{
    ++palette_present_serial;
    unsigned end=__atomic_exchange_n(&palette_end_pending,0u,__ATOMIC_ACQ_REL);
    if (end || !(frame%600)) { palette_summary_args a={frame,end}; palette_summary(&a); }
}
