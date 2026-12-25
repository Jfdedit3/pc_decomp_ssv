/* Opt-in allocation census. Render-thread owned; byte estimates exclude driver
 * tiling/alignment and retired driver stores, which GLES cannot query. */
#include <malloc.h>
extern void void_heap_stats(uint64_t *,uint64_t *,int *,uint64_t *);
extern void void_heap_live_stats(uint64_t *,uint64_t *);
typedef struct { void *key; uint64_t bytes; uint32_t kind, internal, source, w,h,levels; } gm_entry;
static gm_entry *gm_entries;
static unsigned gm_count, gm_cap;
static int gm_enabled = -1;
static uint64_t gm_orphan_bytes, gm_orphans, gm_shadow, gm_decode_peak, gm_stream_bytes, gm_retired;
static int gm_on(void) {
    if(gm_enabled<0) { char p[1100]; int v=0; snprintf(p,sizeof p,"%s/gpumem-log",void_data_dir());
        FILE *f=fopen(p,"r");if(f){if(fscanf(f,"%d",&v)!=1)v=0;fclose(f);}gm_enabled=v==1; }
    return gm_enabled;
}
static void arena_report(void);         /* d3d9_glarena.inc */
void d3d_gpumem_report(void) {
    static uint64_t last, previous;
    if(!gm_on())return;
    uint64_t now=void_perf_now_ns(), total=0, cat[5]={0},counts[5]={0};
    for(unsigned i=0;i<gm_count;i++){total+=gm_entries[i].bytes;cat[gm_entries[i].kind]+=gm_entries[i].bytes;counts[gm_entries[i].kind]++;}
    if(now-last<5000000000ull && (total>previous?total-previous:previous-total)<67108864)return;
    last=now;previous=total;
    struct mallinfo mi=mallinfo(); uint64_t live,blocks,foot,peak,released;int heaps;
    void_heap_live_stats(&live,&blocks);void_heap_stats(&foot,&peak,&heaps,&released);
    void_log("[gpumem] bytes total=%llu texture=%llu rt=%llu depth=%llu static-buffer=%llu dynamic-buffer=%llu counts=%llu,%llu,%llu,%llu,%llu texture-shadow=%llu buffer-shadow=%llu retired-shadow=%llu decode-live=0 decode-peak=%llu orphan-cumulative=%llu orphan-count=%llu native-used=%zu native-arena=%zu guest-live=%llu guest-footprint=%llu",
        (unsigned long long)total,(unsigned long long)cat[0],(unsigned long long)cat[1],(unsigned long long)cat[2],(unsigned long long)cat[3],(unsigned long long)cat[4],
        (unsigned long long)counts[0],(unsigned long long)counts[1],(unsigned long long)counts[2],(unsigned long long)counts[3],(unsigned long long)counts[4],
        (unsigned long long)__atomic_load_n(&gm_shadow,__ATOMIC_RELAXED),(unsigned long long)(cat[3]+cat[4]-gm_stream_bytes),(unsigned long long)__atomic_load_n(&gm_retired,__ATOMIC_RELAXED),(unsigned long long)gm_decode_peak,(unsigned long long)gm_orphan_bytes,(unsigned long long)gm_orphans,
        mi.uordblks,mi.arena,(unsigned long long)live,(unsigned long long)foot);
    arena_report();
    unsigned top[10];for(int j=0;j<10;j++)top[j]=~0u;
    for(unsigned i=0;i<gm_count;i++) {
        gm_entry *e=&gm_entries[i];
        for(int j=0;j<10;j++)if(top[j]==~0u || e->bytes>gm_entries[top[j]].bytes){for(int k=9;k>j;k--)top[k]=top[k-1];top[j]=i;break;}
        if(e->kind>2)continue;
        int first=1;for(unsigned j=0;j<i;j++)if(gm_entries[j].internal==e->internal && gm_entries[j].source==e->source && gm_entries[j].kind==e->kind){first=0;break;}
        if(first){uint64_t b=0;unsigned n=0;for(unsigned j=i;j<gm_count;j++)if(gm_entries[j].internal==e->internal && gm_entries[j].source==e->source && gm_entries[j].kind==e->kind){b+=gm_entries[j].bytes;n++;}
            void_log("[gpumem] format kind=%u internal=%04X source=%08X count=%u bytes=%llu",e->kind,e->internal,e->source,n,(unsigned long long)b);}
    }
    for(int j=0;j<10;j++)if(top[j]!=~0u){gm_entry *e=&gm_entries[top[j]];void_log("[gpumem] largest rank=%d kind=%u internal=%04X source=%08X dims=%ux%u levels=%u bytes=%llu",j+1,e->kind,e->internal,e->source,e->w,e->h,e->levels,(unsigned long long)e->bytes);}
}
static void gm_remove(void *key){if(!gm_on())return;for(unsigned i=0;i<gm_count;i++)if(gm_entries[i].key==key){gm_entries[i]=gm_entries[--gm_count];break;}}
static void gm_set(void *key,uint64_t bytes,unsigned kind,unsigned internal,unsigned source,unsigned w,unsigned h,unsigned levels){
    if(!gm_on())return;gm_remove(key);if(gm_count==gm_cap){unsigned c=gm_cap?gm_cap*2:256;void *p=realloc(gm_entries,c*sizeof *gm_entries);if(!p)return;gm_entries=p;gm_cap=c;}
    gm_entries[gm_count++]=(gm_entry){key,bytes,kind,internal,source,w,h,levels};d3d_gpumem_report();
}
static void gm_surface(d3d_surface *s){if(!gm_on()||!s->gl)return;gm_set(s,(uint64_t)s->width*s->height*s->fmt->gl_bits/8*(s->multisample?s->multisample:1),s->fmt->depth?2:1,s->fmt->internal,s->format,s->width,s->height,1);}
static void gm_texture(d3d_texture *t){if(!gm_on())return;uint64_t b=0;unsigned skip=TEX_RT(t)->rt_mip_skip;const d3d_native_format *n=TEX_RT(t)->rt_native;
    for(unsigned l=skip;l<t->levels;l++){unsigned w=t->width>>l,h=t->height>>l,d=t->depth>>l;if(!w)w=1;if(!h)h=1;if(!d)d=1;b+=(n?d3d_native_size(n,w,h):(uint64_t)w*h*t->fmt->gl_bits/8)*d*t->faces;}
    gm_set(t,b,t->fmt->depth?2:(t->usage&D3DUSAGE_RENDERTARGET)?1:0,n?n->internal:t->fmt->internal,t->format,t->width,t->height,t->levels-skip);
}

void d3d_gpumem_shadow_add(unsigned long long bytes) { __atomic_fetch_add(&gm_shadow,bytes,__ATOMIC_RELAXED); }

void d3d_gpumem_stream(unsigned name, uint64_t bytes, int orphan) {
    if(!gm_on())return;
    if(orphan){gm_orphan_bytes+=bytes;gm_orphans++;}
    void *key=(void *)(((uintptr_t)name<<4)|1);
    for(unsigned i=0;i<gm_count;i++)if(gm_entries[i].key==key){gm_stream_bytes-=gm_entries[i].bytes;break;}
    gm_stream_bytes+=bytes;
    if(bytes)gm_set(key,bytes,4,0,0,(unsigned)bytes,1,1);else gm_remove(key);
}
