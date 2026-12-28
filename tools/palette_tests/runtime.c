#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <stdarg.h>
#include <windows.h>
#undef far
#undef GPTR
typedef unsigned GLuint, GLenum;
typedef int GLsizei, GLint;
typedef struct { unsigned format,type; } d3d_format;
typedef struct { uint64_t bytecode_key; } shader_lib;
typedef struct { shader_lib *lib; uint64_t code_key; } d3d_shader;
typedef struct sync_state { unsigned ready, name; } *GLsync;
enum { GL_NO_ERROR=0, GL_TEXTURE_2D=1, GL_RGBA32F, GL_TEXTURE_MAX_LEVEL,
    GL_SYNC_GPU_COMMANDS_COMPLETE, GL_SYNC_FLUSH_COMMANDS_BIT, GL_TIMEOUT_EXPIRED,
    GL_ALREADY_SIGNALED, GL_CONDITION_SATISFIED, GL_OUT_OF_MEMORY=0x505,
    D3DUSAGE_RENDERTARGET=256, D3DUSAGE_DEPTHSTENCIL=512 };
typedef struct { unsigned guest; } com;
typedef struct d3d_buffer { com com; unsigned size; uintptr_t rt_shadow; int rt_locks; unsigned format; } d3d_buffer;
typedef struct d3d_vertex_element { uint16_t stream,offset; uint8_t type,method,usage,usage_index; } d3d_vertex_element;
typedef struct d3d_decl { d3d_vertex_element e, extra[3]; unsigned count; } d3d_decl;
typedef struct d3d_texture { unsigned format,height,levels,target,usage,width,gl; com com; unsigned lockshadow_gpu; d3d_format *fmt; } d3d_texture;
typedef struct d3d_surface { int dummy; } d3d_surface;
typedef struct d3d_device { unsigned frame; d3d_surface *rt[4],*ds;
    struct { void *textures[20],*streams[16],*decl,*indices; unsigned stream_offset[16],stream_stride[16]; float vs_f[49][4]; } st;
} d3d_device;
static d3d_device device;
#define g_d3d_device (&device)
#define BUF_RT(b) (b)
static uint64_t shadow_reads;
#define GPTR(a) (++shadow_reads,(void *)(uintptr_t)(a))
static const d3d_vertex_element *d3d_decl_element(const d3d_decl *d,unsigned usage,unsigned index) {
    if(d)for(unsigned j=0;j<d->count;j++)
        if(d->extra[j].usage==usage && d->extra[j].usage_index==index)return d->extra+j;
    return d && d->e.usage==usage && d->e.usage_index==index ? &d->e : NULL;
}
static unsigned bound,new_name=100,alive[4096],storage[4096],busy[4096],fences,waits,deleted;
static unsigned log_count,pair_logs,index_logs,gen_calls,storage_calls;
static unsigned bad_callbacks,rt_calls,settled_errors,earlier_logs,allocation_logs;
static int upload_open=1;
static unsigned upload_x,upload_w; static const void *upload_data;
static GLenum face_target(d3d_texture *t,unsigned face) { return GL_TEXTURE_2D; }
static void glTexSubImage2D(GLenum target,int level,int x,int y,int w,int h,GLenum format,GLenum type,const void *data) {
    upload_x=x;upload_w=w;upload_data=data;
}
static int fail_fence,fail_gen,fail_storage,fail_parameter,zero_gen,alloc_after=-1;
static GLenum gl_error;
static int streaming=1;
uint32_t d3d_gl_frames_sent,d3d_gl_frames_done;
int d3d_gl_ring_active(void) { return streaming; }
static uint64_t void_perf_now_ns(void) { LARGE_INTEGER n,f;QueryPerformanceCounter(&n);QueryPerformanceFrequency(&f);return (uint64_t)(n.QuadPart*(1e9/f.QuadPart)); }
static char last_bad[4096],last_summary[4096];
static void void_log(const char *fmt,...) {
    va_list a;va_start(a,fmt);
    if(strstr(fmt,"earlier GL error"))++earlier_logs;
    if(strstr(fmt,"allocation failed"))++allocation_logs;
    if(strstr(fmt,"[palette-bad]")){++log_count;vsnprintf(last_bad,sizeof last_bad,fmt,a);}
    if(strstr(fmt,"[palette-count]"))vsnprintf(last_summary,sizeof last_summary,fmt,a);
    if(strstr(fmt,"[palette-pair]"))++pair_logs;
    if(strstr(fmt,"[palette-index]"))++index_logs;
    va_end(a);
}
static void void_fatal(const char *fmt,...) { fprintf(stderr,"fatal: %s\n",fmt);exit(70); }
static void d3d_gl_upload_unit(void) {}
static void d3d_gl_forget_texture(GLuint n) { if(!alive[n])exit(71); }
static void glGenTextures(int count,GLuint *n) {
    ++gen_calls;
    if(zero_gen){*n=0;return;}
    *n=++new_name;alive[*n]=1;if(fail_gen)gl_error=GL_OUT_OF_MEMORY;
}
static void glDeleteTextures(int count,GLuint *n) { if(!alive[*n])exit(72);alive[*n]=0;storage[*n]=0;++deleted; }
static void glBindTexture(GLenum t,GLuint n) { if(!alive[n])exit(73);bound=n; }
static void glTexStorage2D(GLenum t,int l,GLenum f,GLsizei w,GLsizei h) { ++storage_calls;if(fail_storage)gl_error=GL_OUT_OF_MEMORY;else storage[bound]=1; }
static void glTexParameteri(GLenum t,GLenum p,int v) { if(fail_parameter)gl_error=GL_OUT_OF_MEMORY; }
static GLenum glGetError(void) { GLenum e=gl_error;gl_error=0;return e; }
static GLsync glFenceSync(GLenum t,unsigned flags) { ++fences;if(fail_fence)return NULL;GLsync s=calloc(1,sizeof *s);s->name=bound;busy[bound]=1;return s; }
static GLenum glClientWaitSync(GLsync s,unsigned flags,uint64_t timeout) { ++waits;if(s->ready)return GL_ALREADY_SIGNALED;if(!timeout)return GL_TIMEOUT_EXPIRED;s->ready=1;busy[s->name]=0;return GL_CONDITION_SATISFIED; }
static void glDeleteSync(GLsync s) { free(s); }
static void d3d_rt_call(void (*f)(void *),const void *a,unsigned size) { ++rt_calls;f((void *)a); }
static void d3d_gl_settle_errors(void) { if(upload_open && glGetError())++settled_errors; }
static void *gm_keys[64];static uint64_t gm_bytes[64];static unsigned gm_count;
static void gm_remove(void *key) { for(unsigned i=0;i<gm_count;++i)if(gm_keys[i]==key){--gm_count;gm_keys[i]=gm_keys[gm_count];gm_bytes[i]=gm_bytes[gm_count];return;} }
static void gm_set(void *key,uint64_t bytes,unsigned kind,unsigned internal,unsigned source,unsigned w,unsigned h,unsigned levels) {
    gm_remove(key);gm_keys[gm_count]=key;gm_bytes[gm_count++]=bytes;
}
static void *test_calloc(size_t n,size_t size) { if(alloc_after==0)return NULL;if(alloc_after>0)--alloc_after;return calloc(n,size); }
#define calloc test_calloc
#define __ATOMIC_ACQUIRE 0
#define __atomic_load_n(p,order) (*(p))
#define __ATOMIC_RELEASE 0
#define __ATOMIC_ACQ_REL 0
#define __atomic_store_n(p,v,order) ((void)InterlockedExchange((volatile LONG *)(p),(LONG)(v)))
#define __atomic_exchange_n(p,v,order) ((unsigned)InterlockedExchange((volatile LONG *)(p),(LONG)(v)))
#include "src/android/host/d3d9_palette.inc"
#include "src/android/host/d3d9_palette_range.inc"
#include "src/android/host/d3d9_debris.inc"
#include "wiring.inc"
#undef calloc
#define CHECK(x) do { if(!(x)){fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#x);return 1;} } while(0)
static float ident[12]={1,0,0,0,0,1,0,0,0,0,1,0},image[1392];
static float packed[3]={3.0f/348,0.5f/348,1.0f/348};
static d3d_texture t={116,1,1,GL_TEXTURE_2D,0,348,1,{1234}};
static void draw(void) { bound=t.gl;d3d_palette_draw(&t,16,packed); }
static void upload(palette_entry *p,unsigned frame) { palette_observe(p,image,0,t.width,frame,42,0x5113e0); }
static uint64_t busy_count(void) {
#ifdef K4
    return palette_stats.between;
#else
    return palette_stats.busy_updates;
#endif
}
static uint64_t inplace_count(void) {
#ifdef K4
    return 0;
#else
    return palette_stats.inplace_busy;
#endif
}
static uint64_t index_bad(void) {
#ifdef K4
    return 0;
#else
    return palette_stats.index_bad;
#endif
}
static uint64_t unchecked(void) {
#ifdef K4
    return 0;
#else
    return palette_stats.unchecked;
#endif
}
static void on_bad(uint32_t frame) { ++bad_callbacks; }
#include "debris_tests.inc"
int main(int argc,char **argv) {
    if(argc!=2)return 2;
    const char *test=argv[1];
    _putenv_s("SS_PALETTE_RING",!strcmp(test,"default_off") ? "" : !strcmp(test,"off") ? "0" : "1");
    alive[1]=storage[1]=1;bound=1;
    if(!strcmp(test,"debris"))return test_debris();
    for(unsigned i=0;i<116;++i)memcpy(image+i*12,ident,48);
    if(!strcmp(test,"cpu_record") || !strcmp(test,"cpu_image")) {
        alloc_after=!strcmp(test,"cpu_record")?0:1;
        CHECK(palette_find(&t,1)==NULL);CHECK(!fences && !waits);puts("PASS allocation fallback");return 0;
    }
    palette_entry *p=palette_find(&t,1);CHECK(p);upload(p,0);
    if(!strcmp(test,"earlier_closed")) {
        draw();upload(p,1);upload_open=0;gl_error=GL_OUT_OF_MEMORY;
        CHECK(palette_rename(p) && gen_calls==1 && earlier_logs==1 && !allocation_logs);
    } else if(!strcmp(test,"failure_budget")) {
        draw();upload(p,1);fail_storage=1;
        for(unsigned j=0;j<20;++j) {
            CHECK(!palette_rename(p));
            for(unsigned k=0;k<60;++k)d3d_palette_present(++device.frame);
        }
        CHECK(palette_stats.allocation_failed==20 && allocation_logs==8);
    } else if(!strcmp(test,"missing_components")) {
        for(unsigned type=0;type<17;++type) {
            static const unsigned n[17]={1,2,3,4,4,4,2,4,4,2,4,2,4,3,3,2,4};
            for(unsigned c=n[type];c<4;++c)CHECK(palette_component(NULL,type,c)==(c==3?1.0f:0.0f));
        }
    } else if(!strcmp(test,"race_end_atomic")) {
        d3d_palette_race_end();CHECK(!rt_calls && !last_summary[0]);
        d3d_palette_present(13);CHECK(strstr(last_summary,"frame=13 end_race=1"));
        last_summary[0]=0;d3d_palette_present(14);CHECK(!last_summary[0]);
    }
    else if(!strcmp(test,"finite_matrix")) {
        draw();image[3]=50000;upload(p,1000000);CHECK(palette_stats.bad==1 && strstr(last_bad,"budget_reason=64"));
    }
    else if(!strcmp(test,"finite_points")) {
        d3d_palette_draw(&t,18,packed);image[0]=100000;upload(p,1000000);
        CHECK(palette_stats.bad==1 && strstr(last_bad,"budget_reason=64"));
    }
    else if(!strcmp(test,"absolute_budget")) {
        draw();image[3]=50000;
        for(unsigned i=0;i<5;++i)upload(p,1000000+i*10);
        CHECK(log_count==4);image[3]=50101;upload(p,1000041);
        CHECK(log_count==5 && strstr(last_bad,"budget_reason=16"));
    }
    else if(!strcmp(test,"settle_error")) {
        draw();upload(p,1);gl_error=GL_OUT_OF_MEMORY;
        CHECK(palette_rename(p) && settled_errors==1);
    }
    else if(!strcmp(test,"retry_growth")) {
        draw();upload(p,1);fail_storage=1;CHECK(!palette_rename(p));
        fail_storage=0;for(unsigned i=1;i<=59;++i)d3d_palette_present(i);CHECK(!palette_rename(p));
        d3d_palette_present(60);CHECK(palette_rename(p) && palette_stats.allocations==1);
    }
    else if(!strcmp(test,"join_bind")) {
        memcpy(device.st.vs_f[40],packed,sizeof packed);real_bind(&device,&t,16);
        CHECK(p->matrix && p->last_read==d3d_gl_frames_sent+1 && p->read_known);
    }
    else if(!strcmp(test,"join_upload")) {
        static d3d_format fmt={1,1};t.fmt=&fmt;
        draw();float row[4]={1,0,0,7};palette_observe(p,row,0,1,1,42,0);
        CHECK(palette_rename(p));real_upload(p,1,0,1,row);
        CHECK(upload_x==0 && upload_w==t.width && upload_data==p->image);
        CHECK(((const float *)upload_data)[3]==7 && ((const float *)upload_data)[10]==1);
    }
    else if(!strcmp(test,"idle")) { draw();d3d_gl_frames_done=d3d_gl_frames_sent+1;upload(p,3);CHECK(!palette_rename(p) && t.gl==1 && !gen_calls && !fences && !waits); }
    else if(!strcmp(test,"first_upload")) { CHECK(!palette_rename(p) && !gen_calls);draw();CHECK(p->matrix && !palette_stats.bad); }
    else if(!strcmp(test,"cross_frame")) { draw();d3d_gl_frames_sent=1;upload(p,1);CHECK(busy_count()==1);CHECK(palette_rename(p));CHECK(!inplace_count() && !fences && !waits); }
    else if(!strcmp(test,"summary")) {
        draw();streaming=0;upload(p,1);CHECK(!palette_rename(p));d3d_palette_present(600);
        CHECK(strstr(last_summary,"busy_updates=1") && strstr(last_summary,"inplace_busy=1") &&
            strstr(last_summary,"untracked_rewrites=1") && strstr(last_summary,"slot18=finite-abs1e4"));
    }
    else if(!strcmp(test,"fence_failure")) { draw();fail_fence=1;upload(p,1);CHECK(palette_rename(p));CHECK(!fences && !waits); }
    else if(!strcmp(test,"storage_oom") || !strcmp(test,"gen_oom") || !strcmp(test,"gen_zero") || !strcmp(test,"parameter_oom")) {
        draw();fail_storage=!strcmp(test,"storage_oom");fail_gen=!strcmp(test,"gen_oom");zero_gen=!strcmp(test,"gen_zero");fail_parameter=!strcmp(test,"parameter_oom");
        upload(p,1);CHECK(!palette_rename(p) && t.gl==1 && storage[1]);unsigned calls=gen_calls;
        CHECK(!palette_rename(p) && gen_calls==calls && !gm_count);CHECK(inplace_count()==2 && !fences && !waits);
        CHECK(deleted==(!zero_gen));
    }
    else if(!strcmp(test,"stale_error")) { draw();upload(p,1);gl_error=0x500;CHECK(palette_rename(p) && storage[t.gl] && !glGetError() && !fences); }
    else if(!strcmp(test,"no_stream") || !strcmp(test,"default_off") || !strcmp(test,"off")) {
        draw();if(!strcmp(test,"no_stream"))streaming=0;upload(p,1);
        CHECK(!palette_rename(p) && t.gl==1 && !gen_calls && !fences && !waits && inplace_count()==1);
    }
    else if(!strcmp(test,"cap")) {
        draw();for(unsigned i=0;i<40;++i) { upload(p,i+1);palette_rename(p);draw(); }
        CHECK(p->count==32 && gen_calls==31 && inplace_count()==9 && busy_count()==40 && !fences && !waits);
    }
    else if(!strcmp(test,"reuse")) {
        draw();upload(p,1);CHECK(palette_rename(p));unsigned second=t.gl;draw();
        d3d_gl_frames_done=1;d3d_gl_frames_sent=2;draw();upload(p,2);
        CHECK(palette_rename(p) && t.gl==1 && gen_calls==1 && !fences && !waits);
        upload(p,2);CHECK(!palette_rename(p) && t.gl==1);CHECK(second!=1);
    }
    else if(!strcmp(test,"wrap")) {
        d3d_gl_frames_sent=UINT32_MAX;d3d_gl_frames_done=UINT32_MAX;draw();upload(p,1);
        CHECK(busy_count()==1 && palette_rename(p));d3d_gl_frames_done=0;draw();upload(p,2);CHECK(!palette_rename(p));
    }
    else if(!strcmp(test,"budget")) {
        draw();memset(image,0,sizeof image);upload(p,1);CHECK(log_count==1);
        for(unsigned i=0;i<10;++i)upload(p,i+2);
        CHECK(log_count==4);image[0]=NAN;upload(p,20);CHECK(log_count==5 && strstr(last_bad,"budget_reason=1"));
        CHECK(strstr(last_bad,"bad_slots=116"));
    }
    else if(!strcmp(test,"callback")) {
        draw();d3d_palette_bad_hook=on_bad;memset(image,0,sizeof image);upload(p,1);
        CHECK(bad_callbacks==1 && palette_stats.bad==1 && log_count==1);
    }
    else if(!strcmp(test,"worst")) {
        draw();image[0]=3;image[115*12]=5;upload(p,1);
        CHECK(log_count==1 && strstr(last_bad,"worst_slot=115") && strstr(last_bad,"max_norm2=25"));
    }
    else if(!strcmp(test,"reason_budgets")) {
        draw();memset(image,0,sizeof image);
        for(unsigned i=0;i<20;++i)upload(p,i*10+10);CHECK(log_count==4);
        for(unsigned i=0;i<116;++i)memcpy(image+i*12,ident,48);
        image[0]=0.1f;for(unsigned i=0;i<20;++i)upload(p,i*10+300);CHECK(log_count==8);
        image[0]=3;for(unsigned i=0;i<20;++i)upload(p,i*10+600);CHECK(log_count==16);
        image[0]=1;image[3]=2e6f;for(unsigned i=0;i<20;++i)upload(p,i*10+900);CHECK(log_count==20);
        image[3]=0;image[0]=NAN;for(unsigned i=0;i<20;++i)upload(p,i*10+1200);CHECK(log_count==28);
    }
    else if(!strcmp(test,"aged_jump")) {
        draw();for(unsigned i=0;i<116;++i)image[i*12+3]=101;upload(p,100);
        CHECK(!palette_stats.bad && !log_count);image[3]=0;upload(p,101);CHECK(palette_stats.bad==1 && log_count==1);
    }
    else if(!strcmp(test,"points18")) {
        image[0]=NAN;upload(p,1);d3d_palette_draw(&t,18,packed);
        CHECK(palette_stats.nonfinite==1 && log_count==1);upload(p,2);CHECK(log_count==2);
    }
    else if(!strcmp(test,"accounting")) {
        draw();upload(p,1);CHECK(palette_rename(p));CHECK(gm_count==1 && gm_bytes[0]==t.width*16);
        palette_drop(&t);CHECK(!gm_count && !palette_stats.bytes && alive[t.gl]);
        puts("PASS accounting");return 0;
    }
    else if(!strcmp(test,"partial")) {
        draw();float row[4]={1,0,0,7};palette_observe(p,row,0,1,1,42,0x5113e0);
        CHECK(palette_rename(p) && p->image[3]==7 && p->image[5]==1 && p->image[10]==1);
    }
    else if(!strncmp(test,"mesh_",5)) {
        draw();shader_lib lib={UINT64_C(0xfcffbf992113fd39)};d3d_shader vs={&lib,UINT64_C(0xfcffbf992113fd39)};float verts[16]={0,1,2,3,4,5,6,7};
        d3d_buffer b={{5678},sizeof verts,(uintptr_t)verts,0};d3d_decl decl={{0,0,0,0,5,0}};
        device.st.decl=&decl;device.st.textures[16]=&t;device.st.streams[0]=&b;device.st.stream_stride[0]=4;
#ifndef K4
        p->upload_texture=t.com.guest;p->upload_width=t.width;p->upload_vb=b.com.guest;p->upload_vb_size=b.size;
#endif
        if(!strcmp(test,"mesh_oob"))verts[7]=116;
        if(!strcmp(test,"mesh_negative"))verts[0]=-1;
        if(!strcmp(test,"mesh_nan"))verts[0]=NAN;
        if(!strcmp(test,"mesh_fraction"))verts[0]=0.5f;
        if(!strcmp(test,"mesh_bounds"))b.size=7;
        if(!strcmp(test,"mesh_pair"))b.com.guest=9876;
        if(!strcmp(test,"mesh_lib_null")) { vs.lib=NULL;verts[7]=9999; }
        if(!strcmp(test,"mesh_tc1x")) { vs.code_key=UINT64_C(0x056e73532b43c2c7);decl.e.usage_index=1;verts[7]=9999; }
        if(!strcmp(test,"mesh_tc1y")) { vs.code_key=UINT64_C(0x25a566b51351bca3);decl.e.usage_index=1;decl.e.type=1;
            device.st.stream_stride[0]=8;verts[15]=9999; }

        if(!strcmp(test,"mesh_unknown"))decl.e.type=17;
        real_draw(&device,&vs,1);
        if(!strcmp(test,"mesh_clean"))CHECK(!index_bad() && !pair_logs && !unchecked());
        else if(!strcmp(test,"mesh_pair"))CHECK(!pair_logs && !index_bad());
        else if(!strcmp(test,"mesh_size")) {
            d3d_palette_present(600);CHECK(strstr(last_summary,"subset_draws=1") && !pair_logs);
        } else if(!strcmp(test,"mesh_unlock")) {
            palette_buffer *pb=palette_buffer_find(&b,0);CHECK(pb && !pb->ranges[pb->recent].dirty);
            palette_buffer_dirty(&b);real_unlock(&b);CHECK(pb->ranges[pb->recent].dirty);
            real_draw(&device,&vs,1);CHECK(!pb->ranges[pb->recent].dirty);
        } else if(!strcmp(test,"mesh_bound")) {
            static float big[70000];d3d_buffer huge={{9012},sizeof big,(uintptr_t)big,0};
            device.st.streams[0]=&huge;
            uint64_t before=shadow_reads;
            d3d_palette_present(++device.frame);d3d_palette_mesh(&device,vs.code_key,0,16383,1);
            palette_buffer_dirty(&huge);d3d_palette_mesh(&device,vs.code_key,0,7,1);
            CHECK(shadow_reads==before+1);
            streaming=0;d3d_palette_present(++device.frame);
            d3d_palette_mesh(&device,vs.code_key,0,7,1);CHECK(shadow_reads==before+2);
            palette_buffer_drop(&huge);
        } else if(!strcmp(test,"mesh_all51")) {
            decl.e.type=1;device.st.stream_stride[0]=8;
            for(unsigned i=0;i<sizeof palette_inputs/sizeof palette_inputs[0];++i) {
                memset(verts,0,sizeof verts);
                verts[14+palette_inputs[i].component]=9999;
                decl.e.usage_index=palette_inputs[i].usage_index;
                vs.code_key=lib.bytecode_key=palette_inputs[i].key;
                palette_buffer_dirty(&b);real_draw(&device,&vs,1);
                CHECK(index_bad()==i+1 && !unchecked());
            }
        } else if(!strcmp(test,"mesh_refresh")) {
            CHECK(!index_bad());verts[7]=116;
            real_draw(&device,&vs,1);CHECK(!index_bad());
            palette_buffer_dirty(&b);palette_buffer_refresh(&b);
            real_draw(&device,&vs,1);CHECK(index_bad()==1);
        } else if(!strcmp(test,"mesh_bench")) {
            uint64_t start=void_perf_now_ns();
            for(unsigned i=0;i<1000000;++i)real_draw(&device,&vs,1);
            CHECK(!index_bad() && !pair_logs);
            printf("cached draw %.1f ns/draw\n",(void_perf_now_ns()-start)/1000000.0);
        } else CHECK(index_bad()==1 && index_logs==1);
        palette_buffer_drop(&b);
    }
    else if(!strcmp(test,"bench")) {
        draw();uint64_t start=void_perf_now_ns();
        for(unsigned i=0;i<100000;++i)upload(p,3);
        printf("bench width348 matrices116 %.1f ns/upload\n",(void_perf_now_ns()-start)/100000.0);
    }
    else {fprintf(stderr,"unknown test %s\n",test);return 2;}
    palette_drop(&t);CHECK(!palette_stats.bytes && !gm_count);
    printf("PASS %s\n",test);return 0;
}
