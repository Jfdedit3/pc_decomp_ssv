/* Included by d3d9_device.c. Deadline is solo. Submit untextured watch
 * meshes to the 3D colour target while its depth surface is still bound.
 * The game's DrawPrimitiveUP path copies vertices into the render queue. */
extern unsigned ss_modes_objects(float out[64][3]);
extern _Atomic int ss_modes_drawing;
#include "ss_modes_tuning.h"
static unsigned deadline_draws;

typedef struct { float x, y, z; uint32_t color; } watch_vertex;

static watch_vertex watch_point(const float p[3], float rx, float rz, float x, float y, float z, uint32_t color)
{
    return (watch_vertex){p[0] + rx*x - rz*z, p[1] + ss_modes_tuning.pickup_height + y, p[2] + rz*x + rx*z, color};
}

static unsigned watch_mesh(watch_vertex *v, const float p[3], float rx, float rz)
{
    unsigned n = 0;
    for (unsigned j = 0; j < 20; ++j) {
        float a = j * .314159265f, b = (j+1) * .314159265f;
        float x = cosf(a), y = sinf(a), s = cosf(b), t = sinf(b);
        uint32_t rim = y > 0 ? 0xffcaffea : 0xff4ce89c;
        watch_vertex l = watch_point(p,rx,rz,x,y,0,rim), r = watch_point(p,rx,rz,s,t,0,rim);
        watch_vertex i = watch_point(p,rx,rz,x*.81f,y*.81f,0,rim);
        watch_vertex k = watch_point(p,rx,rz,s*.81f,t*.81f,0,rim);
        v[n++]=l; v[n++]=r; v[n++]=i; v[n++]=r; v[n++]=k; v[n++]=i;
        i.color=k.color=0xff063829;
        v[n++]=i; v[n++]=k; v[n++]=watch_point(p,rx,rz,0,0,0,0xff0a6143);
        i=watch_point(p,rx,rz,x,y,.20f,0xff108051);
        k=watch_point(p,rx,rz,s,t,.20f,0xff108051);
        v[n++]=l; v[n++]=r; v[n++]=i; v[n++]=r; v[n++]=k; v[n++]=i;
    }
    const float hands[][4] = {{-.08f,-.08f,.08f,.64f},{-.08f,-.08f,.51f,.08f},{-.24f,1,.24f,1.18f}};
    for (int j=0; j<3; ++j) {
        const float *h=hands[j];
        const unsigned order[]={0,1,2,2,1,3};
        for (int a=0; a<6; ++a) {
            unsigned c=order[a];
            v[n++]=watch_point(p,rx,rz,h[(c&1)*2],h[(c&2)+1],-.02f,0xffffffff);
        }
    }
    return n;
}

static void deadline_pass_end(d3d_device *d)
{
    unsigned draws = deadline_draws;
    deadline_draws = 0;
    if (draws < 12 || !d->ds || !d->rt[0] || d->rt[1] || !d->in_scene || d->recording) return;
    /* The main HDR pass is A16B16G16R16F. Exclude the two smaller
     * A8R8G8B8 passes which use a different camera. */
    if (d->rt[0]->format != 113 || d->rt[0]->width != d->ds->width || d->rt[0]->height != d->ds->height ||
        d->rt[0]->height < 320 || d->rt[0]->width < d->rt[0]->height * 3 / 2) return;
    float points[64][3];
    unsigned count = ss_modes_objects(points);
    uint32_t views = MEM32(0xd596a0);
    if (!count || !views || !void_vm_readable(views, 576)) return;
    float m[16];
    memcpy(m, GPTR(views + 104 + 408), sizeof m);
    float len = hypotf(m[0],m[8]);
    if (!(len > .001f)) return;
    static watch_vertex batch[318 * 64];
    unsigned n = 0;
    for (unsigned i=0; i<count; ++i) {
        const float *p = points[i];
        float w=m[3]*p[0]+m[7]*(p[1]+ss_modes_tuning.pickup_height)+m[11]*p[2]+m[15];
        if (w > 1) n += watch_mesh(batch+n,p,m[0]/len,m[8]/len);
    }
    if (!n) return;
    static d3d_decl decl = {.count=2,.elements={{0,0,2,0,0,0},{0,12,4,0,10,0}},.fvf=0x42};
    static d3d_state saved;
    saved = d->st;
    d3d_state *s = &d->st;
    s->decl=&decl; s->fvf=0x42; s->vs=s->ps=NULL;
    memset(s->textures,0,sizeof s->textures);
    memset(s->streams,0,sizeof s->streams);
    memset(s->tss,0,sizeof s->tss);
    s->tss[0][1]=s->tss[0][4]=2;  /* SELECTARG1, DIFFUSE */
    s->tss[1][1]=s->tss[1][4]=1;
    s->rs[7]=1; s->rs[14]=1; s->rs[15]=0; s->rs[22]=1; s->rs[23]=4;
    s->rs[27]=s->rs[28]=s->rs[52]=s->rs[137]=s->rs[174]=s->rs[175]=s->rs[195]=0;
    s->rs[168]=7; /* leave the object ID in alpha alone */
    const float identity[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    memcpy(s->transforms[256],identity,sizeof identity);
    memcpy(s->transforms[2],identity,sizeof identity);
    memcpy(s->transforms[3],m,sizeof m);
    D3D_RT_DIRTY(d,d->st);
    d3d_gl_draw(d,4,0,n,n/3,0,0,0,0,batch,sizeof batch[0],NULL,0);
    d->st=saved;
    D3D_RT_DIRTY(d,d->st);
    static unsigned logged;
    if (logged++ < 10) void_log("[modes] 3D %u clocks %ux%u format %u depth %u draws %u",
        n/318,d->rt[0]->width,d->rt[0]->height,d->rt[0]->format,d->ds->format,draws);
}
