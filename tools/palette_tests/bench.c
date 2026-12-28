#define main harness_main
#include "test_palette.c"
#undef main
int main(int argc,char **argv) {
    unsigned meshes=argc>1?atoi(argv[1]):40;
    alive[1]=storage[1]=1;_putenv_s("SS_PALETTE_RING","0");
    for(unsigned i=0;i<116;++i)memcpy(image+i*12,ident,48);
    palette_entry *p=palette_find(&t,1);upload(p,0);draw();
    static float v[400000];d3d_buffer b={{5678},sizeof v,(uintptr_t)v,0};
    d3d_decl decl={{0,0,0,0,5,0}};device.st.decl=&decl;device.st.streams[0]=&b;
    device.st.stream_stride[0]=4;device.st.textures[16]=&t;
    for(unsigned f=0;f<80;++f) {
        d3d_palette_present(++device.frame);
        uint64_t before=palette_stats.range_vertices;
        for(unsigned j=0;j<meshes;++j)d3d_palette_mesh(&device,UINT64_C(0xfcffbf992113fd39),j*5000,j*5000+4999,1);
        CHECK(palette_stats.range_vertices-before<=16384);
    }
    uint64_t before=palette_stats.range_vertices,start=void_perf_now_ns();
    for(unsigned f=0;f<10000;++f) {
        d3d_palette_present(++device.frame);
        for(unsigned j=0;j<meshes;++j)d3d_palette_mesh(&device,UINT64_C(0xfcffbf992113fd39),j*5000,j*5000+4999,1);
    }
    double us=(void_perf_now_ns()-start)/10000000.0;
    printf("%u meshes: %.3f us/frame; rescanned=%llu\n",meshes,us,(unsigned long long)(palette_stats.range_vertices-before));
    CHECK(palette_stats.range_vertices==before);CHECK(us<=5.0);
    CHECK(sizeof(palette_buffer_find(&b,0)->ranges)/sizeof(palette_range)==32);
    return 0;
}
