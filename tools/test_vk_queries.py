"""Run the production occlusion implementation against a deterministic mock GPU."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

def main():
    sdk = Path(os.environ.get("ANDROID_SDK_ROOT", Path.home() / "AppData/Local/Android/Sdk"))
    ndk = Path(os.environ.get("ANDROID_NDK_HOME", sdk / "ndk/30.0.16248370"))
    llvm = ndk / "toolchains/llvm/prebuilt/windows-x86_64"
    kits = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)")) / "Windows Kits/10/Lib"
    kernel = sorted(kits.glob("*/um/x64/kernel32.lib"))[-1]
    source = r"""
#include <vulkan.h>
#include <stddef.h>
__declspec(dllimport) void __stdcall ExitProcess(unsigned int);
#define CHECK(x) do { if (!(x)) ExitProcess(__LINE__); } while (0)
void *memset(void *d,int c,size_t n) { unsigned char *p=d;while(n--) *p++=c;return d; }
void *memcpy(void *d,const void *s,size_t n) { unsigned char *p=d;const unsigned char *q=s;while(n--) *p++=*q++;return d; }
static unsigned char heap[1048576];static size_t heap_at;
void *calloc(size_t n,size_t s) { size_t bytes=n*s;heap_at=(heap_at+15)&~(size_t)15;CHECK(bytes<=sizeof heap-heap_at);void *p=heap+heap_at;heap_at+=bytes;memset(p,0,bytes);return p; }
void free(void *p) { (void)p; }
static void void_fatal(const char *s) { (void)s;ExitProcess(9001); }
static void lost_if(VkResult r,const char *s) { (void)r;(void)s;ExitProcess(9002); }
typedef struct { int unused; } d3d_query;
static VkDevice device=(VkDevice)(uintptr_t)1;
static VkCommandBuffer cur_cb;
static int cb_used;
static uint32_t up_epoch;
static struct { d3d_query *q; } qside[64];
typedef struct { VkQueryPool query_pool; } retire_t;
static retire_t retired[64];static unsigned retire_count;
static retire_t *retire_alloc(void) { CHECK(retire_count<64);return retired+retire_count++; }
static void end_pass(void) {}
static int ensure_cb(void) { return 1; }
typedef struct { uint64_t value[256];unsigned used; } mock_pool;
static mock_pool mock[32];static unsigned pool_count,destroy_count;
static int available;static uint64_t next_count;
static VkQueryPool open_pool;static uint32_t open_index;
static VkResult VKAPI_PTR create_pool(VkDevice d,const VkQueryPoolCreateInfo *p,const VkAllocationCallbacks *a,VkQueryPool *out)
{ (void)d;(void)a;CHECK(p->queryType==VK_QUERY_TYPE_OCCLUSION&&p->queryCount==256);CHECK(pool_count<32);*out=(VkQueryPool)(mock+pool_count++);return VK_SUCCESS; }
static void VKAPI_PTR destroy_pool(VkDevice d,VkQueryPool p,const VkAllocationCallbacks *a) { (void)d;(void)p;(void)a;++destroy_count; }
static void VKAPI_PTR reset_pool(VkCommandBuffer c,VkQueryPool p,uint32_t first,uint32_t n)
{ (void)c;CHECK(!first&&n==256);memset((void *)p,0,sizeof(mock_pool)); }
static void VKAPI_PTR begin_query(VkCommandBuffer c,VkQueryPool p,uint32_t i,VkQueryControlFlags flags)
{ (void)c;CHECK(!open_pool&&flags==VK_QUERY_CONTROL_PRECISE_BIT);open_pool=p;open_index=i; }
static void VKAPI_PTR end_query(VkCommandBuffer c,VkQueryPool p,uint32_t i)
{ (void)c;CHECK(open_pool==p&&open_index==i);mock_pool *m=(mock_pool *)p;m->value[i]=next_count;m->used=i+1;open_pool=0; }
static VkResult VKAPI_PTR results(VkDevice d,VkQueryPool p,uint32_t first,uint32_t n,size_t bytes,void *out,VkDeviceSize stride,VkQueryResultFlags flags)
{
    (void)d;CHECK(!(flags&VK_QUERY_RESULT_WAIT_BIT));CHECK(flags==(VK_QUERY_RESULT_64_BIT|VK_QUERY_RESULT_WITH_AVAILABILITY_BIT));
    CHECK(bytes>=n*stride&&stride==16);mock_pool *m=(mock_pool *)p;CHECK(first+n<=m->used);
    uint64_t (*v)[2]=out;for(unsigned i=0;i<n;++i) { v[i][0]=m->value[first+i];v[i][1]=available; }
    return available ? VK_SUCCESS : VK_NOT_READY;
}
static struct {
    PFN_vkCreateQueryPool vkCreateQueryPool;PFN_vkDestroyQueryPool vkDestroyQueryPool;
    PFN_vkCmdResetQueryPool vkCmdResetQueryPool;PFN_vkCmdBeginQuery vkCmdBeginQuery;
    PFN_vkCmdEndQuery vkCmdEndQuery;PFN_vkGetQueryPoolResults vkGetQueryPoolResults;
} V={create_pool,destroy_pool,reset_pool,begin_query,end_query,results};
"""
    source += (ROOT / "android/host/cdr_vk_query.inc").read_text()
    source += r"""
static void draw(uint64_t samples) { CHECK(occlusion_prepare());next_count=samples;occlusion_draw_begin();occlusion_draw_end(); }
void entry(void)
{
    d3d_query a={0},b={0},empty={0};uint32_t count=0;
    cdr_vk_occlusion_issue(&a,2);draw(5);
    cdr_vk_occlusion_issue(&b,2);draw(7);cdr_vk_occlusion_issue(&a,1);
    draw(11);cdr_vk_occlusion_issue(&b,1);
    CHECK(!cdr_vk_occlusion_result(&a,&count));available=1;
    CHECK(cdr_vk_occlusion_result(&a,&count)&&count==12);
    CHECK(cdr_vk_occlusion_result(&b,&count)&&count==18);
    cdr_vk_occlusion_issue(&empty,2);cdr_vk_occlusion_issue(&empty,1);
    CHECK(cdr_vk_occlusion_result(&empty,&count)&&count==0);
    cdr_vk_occlusion_issue(&a,2);for(unsigned i=0;i<300;++i) draw(2);cdr_vk_occlusion_issue(&a,1);
    CHECK(pool_count>=2&&cdr_vk_occlusion_result(&a,&count)&&count==600);
    cdr_vk_occlusion_issue(&a,2);draw(UINT64_MAX);draw(1);cdr_vk_occlusion_issue(&a,1);
    CHECK(cdr_vk_occlusion_result(&a,&count)&&count==UINT32_MAX);
    qside[0].q=&a;cdr_vk_query_destroy(&a);CHECK(!qside[0].q);
    cdr_vk_query_destroy(&b);cdr_vk_query_destroy(&empty);CHECK(!occ_queries);
    CHECK(retire_count>0);occlusion_shutdown();CHECK(!occ_chunks&&!occ_current&&destroy_count>0);
    ExitProcess(0);
}
"""
    with tempfile.TemporaryDirectory(prefix="splitsecond-query-test-") as temp:
        c, exe = Path(temp) / "test.c", Path(temp) / "test.exe"
        c.write_text(source)
        subprocess.run([str(llvm / "bin/clang.exe"), "--target=x86_64-pc-windows-msvc", "-std=c11",
                        "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-mno-stack-arg-probe", "-c",
                        "-I", str(llvm / "sysroot/usr/include/vulkan"), "-idirafter", str(llvm / "sysroot/usr/include"),
                        str(c), "-o", str(c.with_suffix(".obj"))], check=True)
        subprocess.run([str(llvm / "bin/ld.lld.exe"), "-flavor", "link", "/entry:entry", "/subsystem:console",
                        str(c.with_suffix(".obj")), str(kernel), f"/out:{exe}"], check=True)
        run = subprocess.run([str(exe)], timeout=15)
        if run.returncode:
            raise AssertionError(f"Production query assertion failed at C line {run.returncode}")
    print("PASS: asynchronous precise counts, overlapping/empty queries, rollover, saturation and retirement")

if __name__ == "__main__":
    main()
