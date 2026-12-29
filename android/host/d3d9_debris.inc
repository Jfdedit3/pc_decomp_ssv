/* A torn seam may still have a triangle joining the pieces. Index bounds and
 * the length of each individual rotation row are both valid in this case.
 * Inspect the *posed* edges, never their apparent length on the screen.
 * Only the render thread reads the shadows and the caller copies the result
 * before the next draw. Neither the simulation nor the source IB is changed. */
#include "d3d9_deform_inputs.inc"
typedef struct {
    const uint8_t *data;
    uint32_t type, stride;
} debris_attr;

typedef struct {
    float rest[3], xyz[3];
    unsigned part;
} debris_point;

typedef struct {
    debris_attr position, a, b;
    const float *pose;
    uint32_t width, lane, influences;
    float scale, offset;
    int deform;
} debris_mesh;

/* Render-thread counts for each summary interval. A missing [debris] line
 * alone does not distinguish an intact mesh from an unexamined one. */
typedef struct {
    uint32_t draws, no_pose, at_rest, skipped_buffer, unknown_shader;
    uint32_t unsupported_layout, bad_vertex, scanned, changed, cut;
    uint64_t first_unknown;
} debris_counts;
static debris_counts debris_stats[2];

static void debris_summary(uint32_t frame)
{
    for (unsigned i=0;i<2;++i) {
        debris_counts *s=debris_stats+i;
        if (!s->draws) continue;
        void_log("[debris-check] frame=%u slot=%u interval_draws=%u no_pose=%u at_rest=%u buffer=%u unknown_shader=%u first_unknown=%016llX layout=%u bad_vertex=%u scanned=%u changed=%u cut_faces=%u",
            frame,i?18u:16u,s->draws,s->no_pose,s->at_rest,s->skipped_buffer,s->unknown_shader,
            (unsigned long long)s->first_unknown,s->unsupported_layout,s->bad_vertex,s->scanned,s->changed,s->cut);
        memset(s,0,sizeof *s);
    }
}

static float debris_dist2(const float *a, const float *b)
{
    float x=a[0]-b[0], y=a[1]-b[1], z=a[2]-b[2];
    return x*x+y*y+z*z;
}

/* Once per upload, including a partial update. Intact cars have local
 * control points with w=1. The detached groups in the game's s2 textures
 * have w=0 and can travel tens of units from the body. Two parts rotating
 * about a common pivot can have zero translation but distant endpoints.
 * These are just broad-phase hints and never reject a face by themselves. */
static int debris_separated(palette_entry *p, int deform)
{
    if (p->span_serial==p->serial) return p->separated;
    p->span_serial=p->serial;
    const float *m=p->image;
    if (deform) {
        for (unsigned i=0;i<p->texture->width;++i,m+=4)
            if (m[3]==0 && m[0]*m[0]+m[1]*m[1]+m[2]*m[2]>16) return p->separated=1;
    } else {
        const float *first=m;
        for (unsigned i=0;i<p->texture->width/3;++i,m+=12) {
            if (m[3]*m[3]+m[7]*m[7]+m[11]*m[11]>4) return p->separated=1;
            /* Ignore small basis noise on resting props. Compare with the
             * first part, since a common rotation cannot open a seam. */
            if (i && (debris_dist2(m,first)>1e-6f || debris_dist2(m+4,first+4)>1e-6f ||
                      debris_dist2(m+8,first+8)>1e-6f)) return p->separated=1;
        }
    }
    return p->separated=0;
}

static int debris_stream(debris_attr *out, d3d_device *d, unsigned usage, unsigned index, uint32_t last)
{
    const d3d_vertex_element *e=d3d_decl_element((const d3d_decl *)d->st.decl,usage,index);
    if (!e || e->stream>=16 || e->type>=17) return 0;
    d3d_buffer *b=d->st.streams[e->stream];
    if (!b || BUF_RT(b)->rt_locks || !BUF_RT(b)->rt_shadow) return 0;
    static const unsigned size[17]={4,8,12,16,4,4,4,8,4,4,8,4,8,4,4,4,8};
    uint64_t off=(uint64_t)d->st.stream_offset[e->stream]+e->offset;
    uint32_t stride=d->st.stream_stride[e->stream];
    if (!stride || off>=b->size || (uint64_t)last*stride+size[e->type]>b->size-off) return 0;
    out->data=(const uint8_t *)GPTR(BUF_RT(b)->rt_shadow)+off;
    out->stride=stride; out->type=e->type;
    return 1;
}

static float debris_read(debris_attr a, uint32_t v, unsigned lane)
{
    const uint8_t *ptr=a.data+(size_t)v*a.stride;
    if (a.type<=3 && lane<=a.type) {
        float x;
        memcpy(&x,ptr+4*lane,4);
        return x;
    }
#if defined(__aarch64__)
    if (a.type==16 || (a.type==15 && lane<2)) {
        __fp16 x;
        memcpy(&x,ptr+2*lane,2);
        return (float)x;
    }
#endif
    return palette_component(ptr,a.type,lane);
}

static int debris_vertex(const debris_mesh *m, uint32_t v, debris_point *out)
{
    float *q=out->rest;
    for (unsigned i=0;i<3;i++) q[i]=debris_read(m->position,v,i);
    if (!m->deform) {
        /* s0 skinning shaders fetch up to four rows of indices from
         * TEXCOORDn and the corresponding weights from TEXCOORD(n-1).
         * A single index cannot stand in for the blend: the first MAD
         * can even reference a zero-weight lane. Keep shader weights as
         * supplied and include each translation in the weighted sum. */
        if (m->influences>1) {
            unsigned active=0;
            out->xyz[0]=out->xyz[1]=out->xyz[2]=0;
            for (unsigned j=0;j<m->influences;++j) {
                float w=debris_read(m->b,v,j);
                if (w==0) continue;
                float piece=debris_read(m->a,v,j);
                if (!isfinite(w) || !(piece>=0 && piece<m->width/3u) || piece!=(unsigned)piece) return 0;
                unsigned id=(unsigned)piece;
                if (!active) out->part=id;
                else if (out->part!=id) out->part=UINT32_MAX;
                ++active;
                const float *row=m->pose+12*id;
                for (unsigned i=0;i<3;++i,row+=4)
                    out->xyz[i]+=w*(row[0]*q[0]+row[1]*q[1]+row[2]*q[2]+row[3]);
            }
            return active && isfinite(out->xyz[0]) && isfinite(out->xyz[1]) && isfinite(out->xyz[2]);
        }
        float piece=debris_read(m->a,v,m->lane);
        if (!(piece>=0 && piece<m->width/3u) || piece!=(unsigned)piece) return 0;
        out->part=(unsigned)piece;
        const float *row=m->pose+12*out->part;
        for (unsigned i=0;i<3;++i,row+=4)
            out->xyz[i]=row[0]*q[0]+row[1]*q[1]+row[2]*q[2]+row[3];
        return 1;
    }
    /* DeformVertexPosition: s2 holds control points. POSITION.xyz are two
     * barycentric weights and an offset along the triangle's unit normal.
     * Sample the three texel centres using the draw's actual c48 packing. */
    const float *p[3];
    out->part=0;
    for (unsigned i=0;i<3;++i) {
        float id=i ? debris_read(m->b,v,i-1) : debris_read(m->a,v,3);
        float at=id*m->scale+m->offset;
        if (!(at>=0 && at<m->width)) return 0;
        p[i]=m->pose+4*(unsigned)at;
        out->part |= p[i][3]==0;
    }
    float u[3], t[3], n[3];
    for (unsigned i=0;i<3;i++) {
        u[i]=p[0][i]-p[2][i]; t[i]=p[1][i]-p[2][i];
        out->xyz[i]=p[2][i]+q[0]*u[i]+q[1]*t[i];
    }
    if (q[2]!=0) {
        n[0]=u[1]*t[2]-u[2]*t[1]; n[1]=u[2]*t[0]-u[0]*t[2]; n[2]=u[0]*t[1]-u[1]*t[0];
        float norm=n[0]*n[0]+n[1]*n[1]+n[2]*n[2];
        if (norm>0) {
            float k=q[2]/sqrtf(norm);
            for (unsigned i=0;i<3;i++) out->xyz[i]+=n[i]*k;
        }
    }
    return 1;
}

static int debris_torn(const debris_point *a, const debris_point *b, int deform)
{
    /* A whole flying panel is valid, however far it travelled. On s2 only
     * cut edges longer than an entire vehicle (intact samples <7 units).
     * For the larger rigid scenery also require >8x the original edge. */
    /* Two blended vertices can use the same pair of matrices with very
     * different weights. Only a shared, rigid transform is an early out. */
    if (deform ? !(a->part|b->part) : (a->part==b->part && a->part!=UINT32_MAX)) return 0;
    float len2=debris_dist2(a->xyz,b->xyz);
    return len2>64 && (deform || len2>64*debris_dist2(a->rest,b->rest));
}

const void *d3d_debris_indices(d3d_device *d, uint64_t shader, uint32_t samplers,
    uint32_t base, uint32_t start, uint32_t count, uint32_t first, uint32_t last, const uint32_t *sparse)
{
    if (!count || count%3 || first>last || (samplers!=4 && samplers!=1 && samplers!=3)) return NULL;
    int deform=samplers==4;
    debris_counts *s=debris_stats+deform;
    ++s->draws;
    d3d_texture *t=d->st.textures[deform?18:16];
    palette_entry *p=t ? palette_find(t,0) : NULL;
    if (!p || !p->valid || (deform ? !p->points || p->matrix : !p->matrix)) { ++s->no_pose; return NULL; }
    if (!debris_separated(p,deform)) { ++s->at_rest; return NULL; }
    d3d_buffer *ib=d->st.indices;
    if (!ib || !BUF_RT(ib)->rt_shadow || BUF_RT(ib)->rt_locks || (ib->format!=101 && ib->format!=102)) {
        ++s->skipped_buffer; return NULL;
    }
    unsigned step=ib->format==102?4:2, out_step=sparse?4:step;
    static uint32_t scratch[65536];
    if (((uint64_t)start+count)*step>ib->size || count>sizeof scratch/out_step) {
        ++s->skipped_buffer; return NULL;
    }
    debris_mesh m={0};
    m.pose=p->image; m.width=t->width; m.deform=deform;
    const palette_input *in=deform ?
        palette_input_lookup(deform_inputs,sizeof deform_inputs/sizeof deform_inputs[0],shader) :
        palette_input_find(shader);
    if (!in) {
        if (!s->unknown_shader++) s->first_unknown=shader;
        return NULL;
    }
    if (!debris_stream(&m.position,d,0,0,last) || !debris_stream(&m.a,d,5,in->usage_index,last))
        goto layout_error;
    if (deform) {
        /* Use the shader's own input semantics. Depth-only programs can
         * skip TEXCOORD0 even though the mesh still declares that field. */
        if (!debris_stream(&m.b,d,5,in->usage_index+1,last)) goto layout_error;
        if (m.a.type!=3 && m.a.type!=4 && m.a.type!=5 && m.a.type!=7 &&
            m.a.type!=8 && m.a.type!=10 && m.a.type!=12 && m.a.type!=16) goto layout_error;
        m.scale=d->st.vs_f[48][0]*m.width; m.offset=d->st.vs_f[48][1]*m.width;
        if (!(m.scale>0 && isfinite(m.scale) && fabsf(m.offset-.5f)<.001f)) goto layout_error;
    } else {
        const float *c=d->st.vs_f[40];
        if (!(fabsf(c[0]*m.width-3)<.001f && fabsf(c[1]*m.width-.5f)<.001f &&
            fabsf(c[2]*m.width-1)<.001f)) goto layout_error;
        m.lane=in->component;
        m.influences=in->influences;
        if (m.influences>1 && (m.influences>4 || !in->usage_index ||
            !debris_stream(&m.b,d,5,in->usage_index-1,last))) goto layout_error;
    }
    const uint8_t *raw=(const uint8_t *)GPTR(BUF_RT(ib)->rt_shadow)+(size_t)start*step;
    const uint8_t *src=sparse ? (const uint8_t *)sparse : raw;
    uint8_t *dst=(uint8_t *)scratch;
    /* Cache only inside this draw. Validate each actual IB reference before
     * using it. In particular BaseVertexIndex is signed and can be negative. */
    static struct {uint32_t draw,id; debris_point value;} cache[2048];
    static uint32_t serial;
    if (!++serial) { memset(cache,0,sizeof cache); ++serial; }
    unsigned cut=0;
    for (unsigned i=0;i<count;i+=3) {
        debris_point tri[3];
        for (unsigned j=0;j<3;j++) {
            uint32_t id;
            if (step==4) memcpy(&id,raw+4*(i+j),4);
            else { uint16_t u; memcpy(&u,raw+2*(i+j),2); id=u; }
            int64_t idx=(int64_t)id+(int32_t)base;
            if (idx<first || idx>last) { ++s->bad_vertex; return NULL; }
            unsigned h=id&2047u;
            if (cache[h].draw!=serial || cache[h].id!=id) {
                if (!debris_vertex(&m,(uint32_t)idx,&cache[h].value)) { ++s->bad_vertex; return NULL; }
                cache[h].draw=serial; cache[h].id=id;
            }
            tri[j]=cache[h].value;
        }
        if (!debris_torn(tri,tri+1,deform) && !debris_torn(tri+1,tri+2,deform) &&
            !debris_torn(tri+2,tri,deform)) continue;
        if (!cut++) memcpy(dst,src,(size_t)count*out_step);
        /* Degenerate exactly this face. Preserve the stream's original
         * index width, range, base and any sparse remapping done by GLES. */
        memcpy(dst+(size_t)(i+1)*out_step,src+(size_t)i*out_step,out_step);
    }
    ++s->scanned;
    if (!cut) return NULL;
    ++s->changed;
    s->cut+=cut;
    static unsigned logs;
    if (logs++<12) void_log("[debris] frame=%u slot=%u width=%u shader=%016llX cut=%u faces=%u",
        d->frame,deform?18:16,t->width,(unsigned long long)shader,cut,count/3);
    return scratch;
layout_error:
    ++s->unsupported_layout;
    return NULL;
}
