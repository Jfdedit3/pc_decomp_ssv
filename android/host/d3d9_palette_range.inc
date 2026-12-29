/* Slot16 inputs from the game's shader dumps. Bounds include unused envelope vertices.
 * Lock only invalidates; lazy scans share a bounded render-frame vertex budget. */
#include "d3d9_palette_inputs.inc"
#define PALETTE_SCAN_VERTICES 16384u
static uint32_t palette_scan_frame=UINT32_MAX, palette_scan_used;
static const palette_input *palette_input_lookup(const palette_input *table, unsigned size, uint64_t key)
{
    unsigned lo=0, hi=size;
    while (lo<hi) {
        unsigned mid=lo+(hi-lo)/2;
        if (table[mid].key<key) lo=mid+1; else hi=mid;
    }
    return lo<size && table[lo].key==key ? &table[lo] : NULL;
}
static const palette_input *palette_input_find(uint64_t key)
{
    return palette_input_lookup(palette_inputs,sizeof palette_inputs/sizeof palette_inputs[0],key);
}
typedef struct palette_range {
    uint32_t offset, stride, first, last, type, lanes;
    uint64_t layout_key, vertices_key;
    uint32_t needed;
    unsigned valid, dirty, fault;
    float lo, hi;
} palette_range;
typedef struct palette_buffer {
    struct palette_buffer *next;
    d3d_buffer *buffer;
    unsigned replace, recent;
    palette_range ranges[32];
} palette_buffer;
static palette_buffer *palette_buffers[256];

static palette_buffer *palette_buffer_find(d3d_buffer *b, int create)
{
    unsigned h=((uintptr_t)b>>4)&255u;
    for (palette_buffer *p=palette_buffers[h];p;p=p->next) if (p->buffer==b) return p;
    if (!create) return NULL;
    palette_buffer *p=calloc(1,sizeof *p);
    if (!p) return NULL;
    p->buffer=b; p->next=palette_buffers[h]; palette_buffers[h]=p;
    return p;
}
static void palette_buffer_drop(d3d_buffer *b)
{
    unsigned h=((uintptr_t)b>>4)&255u;
    for (palette_buffer **p=&palette_buffers[h];*p;p=&(*p)->next) if ((*p)->buffer==b) {
        palette_buffer *old=*p; *p=old->next; free(old); return;
    }
}
static void palette_buffer_dirty(d3d_buffer *b)
{
    palette_buffer *p=palette_buffer_find(b,0);
    if (p) for (unsigned i=0;i<32;++i) if (p->ranges[i].valid) p->ranges[i].dirty=1;
}
static float palette_component(const uint8_t *s, unsigned type, unsigned component)
{
    float f; int16_t v; uint16_t u; uint32_t bits;
    static const unsigned components[17]={1,2,3,4,4,4,2,4,4,2,4,2,4,3,3,2,4};
    if (type>=17 || component>=4) return NAN;
    if (component>=components[type]) return component==3 ? 1.0f : 0.0f;
    if (type<=3) s+=4*component;
    else if (type==5 || type==8) s+=component;
    else if ((type>=6 && type<=12) || type==15 || type==16) s+=2*component;
    if (type<=3) { memcpy(&f,s,4); return f; }
    if (type==4) return s[component==0?2:component==2?0:component]/255.0f; /* D3DCOLOR is swizzled BGRA by the shader. */
    if (type==5) return s[0];
    if (type==6 || type==7) { memcpy(&v,s,2); return v; }
    if (type==8) return s[0]/255.0f;
    if (type==9 || type==10) { memcpy(&v,s,2); return fmaxf(v/32767.0f,-1); }
    if (type==11 || type==12) { memcpy(&u,s,2); return u/65535.0f; }
    if (type==13 || type==14) {
        memcpy(&bits,s,4); bits=(bits>>(10*component))&1023;
        return type==13 ? (float)bits : fmaxf((bits&512 ? (int)bits-1024 : (int)bits)/511.0f,-1);
    }
    if (type==15 || type==16) {
        memcpy(&u,s,2);
        unsigned exp=(u>>10)&31, frac=u&1023;
        f=exp==31 ? (frac?NAN:INFINITY) : exp ? ldexpf(1+frac/1024.0f,(int)exp-15) : ldexpf((float)frac,-24);
        return u&32768 ? -f : f;
    }
    return NAN;
}
static void palette_range_scan(d3d_buffer *b, palette_range *r)
{
    if (palette_scan_frame!=palette_present_serial) { palette_scan_frame=palette_present_serial; palette_scan_used=0; }
    uint64_t count=(uint64_t)r->last-r->first+1;
    if (r->first<=r->last && count>PALETTE_SCAN_VERTICES-palette_scan_used) {
        ++palette_stats.range_deferred; return;
    }
    r->dirty=0; r->fault=0; r->lo=INFINITY; r->hi=-INFINITY;
    static const unsigned bytes[17]={4,8,12,16,4,4,4,8,4,4,8,4,8,4,4,4,8};
    if (r->type>=17 || !r->stride || r->first>r->last || !BUF_RT(b)->rt_shadow ||
        (uint64_t)r->offset+(uint64_t)r->last*r->stride+bytes[r->type]>b->size) { r->fault=4; return; }
    palette_scan_used+=(uint32_t)count; palette_stats.range_vertices+=count;
    const uint8_t *src=(const uint8_t *)GPTR(BUF_RT(b)->rt_shadow)+r->offset;
    for (uint32_t i=r->first;;++i) {
        for (unsigned j=0;j<4;++j) if (r->lanes & (1u<<j)) {
            float f=palette_component(src+(size_t)i*r->stride,r->type,j);
            if (!isfinite(f)) r->fault |= 1;
            else {
                if (f<r->lo) r->lo=f;
                if (f>r->hi) r->hi=f;
                if (fabsf(f-roundf(f))>0.001f) r->fault |= 2;
            }
        }
        if (i==r->last) break;
    }
    r->needed=0;
    if (r->lo<0 || r->hi>=4294967295.0) r->fault |= 8;
    else if (!r->fault) r->needed=(uint32_t)r->hi+1u;
}

void d3d_palette_mesh(d3d_device *d, uint64_t shader, uint32_t first, uint32_t last, int supported)
{
    d3d_texture *t=d->st.textures[16];
    palette_entry *p=t ? palette_find(t,0) : NULL;
    if (!p || !p->matrix) return;
    const palette_input *input=palette_input_find(shader);
    if (!input) { ++palette_stats.unchecked; return; }
    const d3d_vertex_element *e=d3d_decl_element((const d3d_decl *)d->st.decl,5,input->usage_index);
    d3d_buffer *b=e && e->stream<16 ? d->st.streams[e->stream] : NULL;
    if (!supported || !b || BUF_RT(b)->rt_locks) { ++palette_stats.unchecked; return; }
    palette_buffer *pb=palette_buffer_find(b,1);
    if (!pb) { ++palette_stats.unchecked; return; }
    uint32_t offset=d->st.stream_offset[e->stream]+e->offset, stride=d->st.stream_stride[e->stream];
    if (offset<d->st.stream_offset[e->stream]) { ++palette_stats.unchecked; return; }
    uint64_t layout_key=((uint64_t)offset<<32)|stride, vertices_key=((uint64_t)first<<32)|last;
    uint32_t lanes=input->influences>1 ? (1u<<input->influences)-1 : 1u<<input->component;
    palette_range *r=&pb->ranges[pb->recent];
    if (!r->valid || r->layout_key!=layout_key || r->vertices_key!=vertices_key || r->type!=e->type || r->lanes!=lanes) {
        r=NULL;
        for (unsigned i=0;i<32;++i) {
            palette_range *c=&pb->ranges[i];
            if (c->valid && c->layout_key==layout_key && c->vertices_key==vertices_key && c->type==e->type && c->lanes==lanes) { r=c; pb->recent=i; break; }
        }
    }
    if (!r) {
        /* Keep unchanged ranges resident even when a buffer has more than 32 meshes. */
        if (pb->replace==32) {
            unsigned i;
            for (i=0;i<32;++i) if (pb->ranges[i].dirty) break;
            if (i==32) { ++palette_stats.unchecked; return; }
            pb->recent=i;
        } else pb->recent=pb->replace++;
        r=&pb->ranges[pb->recent];
        *r=(palette_range){.offset=offset,.stride=stride,.first=first,.last=last,.type=e->type,.lanes=lanes,
            .layout_key=layout_key,.vertices_key=vertices_key,.valid=1,.dirty=1};
    }
    if (r->dirty) palette_range_scan(b,r);
    if (r->dirty) { ++palette_stats.unchecked; return; }
    if (!r->fault && r->needed<t->width/3u) ++palette_stats.subset_draws;
    if (!r->fault && r->needed<=t->width/3u) return;
    ++palette_stats.index_bad;
    if (palette_stats.range_logged<8) {
        ++palette_stats.range_logged;
        void_log("[palette-index] frame=%u texture=%08X width=%u matrices=%u upload_frame=%u vb=%08X vb_bytes=%u stream=%u offset=%u stride=%u type=%u usage_index=%u lanes=%u first=%u last=%u piece_min=%.9g piece_max=%.9g fault=%u envelope=1",
            d->frame,t->com.guest,t->width,t->width/3,p->frame,b->com.guest,b->size,e->stream,offset,stride,e->type,input->usage_index,lanes,
            first,last,(double)r->lo,(double)r->hi,r->fault);
    }
}
