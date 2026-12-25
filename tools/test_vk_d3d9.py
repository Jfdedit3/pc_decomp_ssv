"""Execute production Vulkan pass construction/state mappings with a mock driver.

No device or Vulkan runtime: compile a freestanding Windows executable using the
same NDK clang as the Android build and the Windows SDK kernel32 import library.
"""
import os
import re
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def function(source, name):
    match = re.search(r"^static [^\n;{]*\b" + re.escape(name) + r"\(", source, re.MULTILINE)
    if not match:
        raise ValueError(f"Missing C definition: {name}")
    start = match.start()
    brace = source.index("{", match.end())
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def main():
    sdk = Path(os.environ.get("ANDROID_SDK_ROOT", Path.home() / "AppData/Local/Android/Sdk"))
    ndk = Path(os.environ.get("ANDROID_NDK_HOME", sdk / "ndk/30.0.16248370"))
    llvm = ndk / "toolchains/llvm/prebuilt/windows-x86_64"
    kit = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)")) / "Windows Kits/10/Lib"
    kernel = sorted(kit.glob("*/um/x64/kernel32.lib"))[-1]
    vk = (ROOT / "android/host/cdr_vk.c").read_text()
    fmt = (ROOT / "android/host/cdr_vk_format.inc").read_text()
    mrt = (ROOT / "android/host/cdr_vk_mrt.inc").read_text()
    source = r'''
#include <vulkan.h>
#include <stddef.h>
int _fltused;
void *memset(void *d, int x, size_t n) { unsigned char *p=d; while(n--) *p++=x; return d; }
void *memcpy(void *d, const void *s, size_t n) { unsigned char *p=d; const unsigned char *q=s; while(n--) *p++=*q++; return d; }
int memcmp(const void *a, const void *b, size_t n) { const unsigned char *p=a,*q=b; while(n--) { if(*p!=*q) return *p-*q; ++p; ++q; } return 0; }
__declspec(dllimport) void __stdcall ExitProcess(unsigned int);
#define CHECK(x) do { if (!(x)) ExitProcess(__LINE__); } while (0)
#define RP_N 8
typedef struct { VkFormat color, depth; uint32_t samples; VkRenderPass rp; uint32_t clears, msrtss; VkFormat mrt[3]; uint32_t depth_readonly; } rp_t;
static rp_t rps[RP_N];
static VkDevice device;
static VkResult render_pass_result;
static VkAttachmentDescription attachments[9];
static VkAttachmentReference colors[4], resolves[4], depth_ref;
static unsigned attachment_count, color_count, creations, destructions;
static VkRenderPass single_pass;
static VkClearAttachment clear_at[5];
static unsigned clear_count, clear_srgb;
static VkClearRect clear_rect;
static void VKAPI_PTR clear_attachments(VkCommandBuffer c, uint32_t n, const VkClearAttachment *a, uint32_t nr, const VkClearRect *r)
{ (void)c; CHECK(nr==1);clear_count=n;memcpy(clear_at,a,n*sizeof *a);clear_rect=*r; }
static VkResult VKAPI_PTR create_pass(VkDevice d, const VkRenderPassCreateInfo *p, const VkAllocationCallbacks *a, VkRenderPass *out)
{
    (void)d; (void)a;
    attachment_count=p->attachmentCount;
    color_count=p->pSubpasses->colorAttachmentCount;
    memcpy(attachments,p->pAttachments,attachment_count*sizeof attachments[0]);
    memcpy(colors,p->pSubpasses->pColorAttachments,color_count*sizeof colors[0]);
    memset(resolves,0,sizeof resolves);
    if(p->pSubpasses->pResolveAttachments) memcpy(resolves,p->pSubpasses->pResolveAttachments,color_count*sizeof resolves[0]);
    depth_ref=p->pSubpasses->pDepthStencilAttachment ? *p->pSubpasses->pDepthStencilAttachment : (VkAttachmentReference){VK_ATTACHMENT_UNUSED,0};
    *out=(VkRenderPass)(uintptr_t)(++creations);
    return VK_SUCCESS;
}
static void VKAPI_PTR destroy_pass(VkDevice d, VkRenderPass p, const VkAllocationCallbacks *a) { (void)d;(void)p;(void)a;++destructions; }
static VkResult VKAPI_PTR create_image(VkDevice,const VkImageCreateInfo *,const VkAllocationCallbacks *,VkImage *);
static void VKAPI_PTR copy_volume(VkCommandBuffer,VkBuffer,VkImage,VkImageLayout,uint32_t,const VkBufferImageCopy *);
static struct { PFN_vkCreateImage vkCreateImage; PFN_vkCmdCopyBufferToImage vkCmdCopyBufferToImage; PFN_vkCreateRenderPass vkCreateRenderPass; PFN_vkDestroyRenderPass vkDestroyRenderPass; PFN_vkCmdClearAttachments vkCmdClearAttachments; } V={create_image,copy_volume,create_pass,destroy_pass,clear_attachments};
static VkRenderPass render_pass(VkFormat c, VkFormat d, uint32_t s, uint32_t m) { (void)c;(void)d;(void)s;(void)m;return single_pass; }
#define FOURCC(a,b,c,d) ((uint32_t)(a)|((uint32_t)(b)<<8)|((uint32_t)(c)<<16)|((uint32_t)(d)<<24))
enum { CONV_NONE,CONV_DXT1,CONV_DXT3,CONV_DXT5,CONV_ATI1,CONV_ATI2 };
typedef struct { uint32_t d3d; int depth,conv; uint32_t bits,block_bytes; } d3d_format;
typedef struct { int unused; } d3d_native_format;
static VkFormat native_format(const d3d_native_format *n) { (void)n;return VK_FORMAT_UNDEFINED; }
'''
    for text, names in ((fmt, ("srgb_format", "block_compressed", "color_usage", "storage_format")),
                        (vk, ("stencil_op", "stage_slot")), (mrt, ("mrt_count", "mrt_render_pass"))):
        source += "\n" + "\n".join(function(text, name) for name in names)
    source += r'''
typedef struct { VkFormat format; VkImageAspectFlags aspect; int stencil_used, sample_readonly,depth;
    uint32_t w,h,volume_depth,levels,layers,samples; VkComponentMapping swizzle; VkImageUsageFlags usage;
    VkImage image; VkDeviceMemory mem; VkImageView sample_view; VkImageLayout layout; uint8_t sub_read[6][16];
    uint64_t depth_version; } vimg;
static uint64_t depth_version_clock,gm_shadow;
typedef struct d3d_device d3d_device;
typedef struct d3d_surface { d3d_device *dev; vimg *im; } d3d_surface;
struct d3d_device { d3d_surface *rt[4]; struct { uint32_t rs[210]; } st; };
static vimg *image_of_surface(d3d_surface *s) { return s ? s->im : 0; }
static d3d_surface *d3d_gl_ui_target(d3d_device *d,d3d_surface *s) { (void)d;return s; }
static int clear_on_load;
static struct { uint32_t clears,w,h; VkClearColorValue color; VkClearDepthStencilValue depth; } begin_clear;
static uint32_t begin_cleared;
enum { RP_CLEAR_COLOR=1,RP_CLEAR_DEPTH=2,RP_CLEAR_STENCIL=4 };
static VkCommandBuffer cur_cb;
static void bb_written(const d3d_surface *s) { (void)s; }
static vimg *compatible_depth(vimg *c,vimg *d) { (void)c;return d; }
static int begin_targets_mode(const d3d_surface *r,vimg *c,vimg *d,int srgb)
{ (void)r;(void)c;(void)d;clear_srgb=srgb;begin_cleared=0;return 1; }
static void mark(void) {}
'''
    source += "\n" + function(vk, "depth_written") + "\n"
    source += r'''
typedef struct { uint32_t width,height,depth,levels,gl; const d3d_format *fmt;
    uint32_t *sysmem,format,usage,pool; uint8_t volume_locked[16];uint32_t volume_lock_flags[16]; } d3d_texture;
static vimg volume_image;
static VkImageCreateInfo volume_info;
static VkImageViewType volume_view_type;
static unsigned volume_copies, volume_zmask;
static unsigned char staging[8];
static size_t stg_bytes=4;
static struct { VkBuffer stg; } slots[1];
static int cur_slot;
static struct { unsigned uploads; } vk_stats;
static VkResult VKAPI_PTR create_image(VkDevice d,const VkImageCreateInfo *p,const VkAllocationCallbacks *a,VkImage *out)
{ (void)d;(void)a;volume_info=*p;*out=(VkImage)(uintptr_t)1;return VK_SUCCESS; }
static void VKAPI_PTR copy_volume(VkCommandBuffer c,VkBuffer b,VkImage i,VkImageLayout l,uint32_t n,const VkBufferImageCopy *p)
{
    (void)c;(void)b;(void)i;CHECK(l==VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL&&n==1);
    CHECK(p->imageExtent.width==2&&p->imageExtent.height==1&&p->imageExtent.depth==1);
    CHECK(p->imageSubresource.layerCount==1&&p->imageSubresource.baseArrayLayer==0);
    uint16_t value;memcpy(&value,staging,2);
    CHECK(value==100+p->imageOffset.z*4+p->imageOffset.y*2);
    volume_zmask|=1u<<p->imageOffset.z;++volume_copies;
}
static vimg *img_insert(d3d_texture *t) { (void)t;memset(&volume_image,0,sizeof volume_image);return &volume_image; }
static vimg *img_find(d3d_texture *t) { (void)t;return &volume_image; }
static void img_free(vimg *im) { (void)im;ExitProcess(9001); }
static VkDeviceMemory bind_image(VkImage i,VkMemoryPropertyFlags f,VkDeviceSize *s) { (void)i;(void)f;(void)s;return (VkDeviceMemory)(uintptr_t)1; }
static VkImageView make_view(VkImage i,VkFormat f,VkImageViewType t,VkImageAspectFlags a,uint32_t base,uint32_t levels,uint32_t layer,uint32_t layers,VkComponentMapping sw)
{ (void)i;(void)f;(void)a;(void)base;(void)levels;(void)layer;(void)layers;(void)sw;volume_view_type=t;return (VkImageView)(uintptr_t)1; }
static void end_pass(void) {}
static int ensure_cb(void) { return 1; }
static void barrier_img(vimg *im,VkImageLayout layout) { im->layout=layout; }
static uint32_t d3d_format_rows(const d3d_format *f,uint32_t h) { (void)f;return h; }
static const void *d3d_format_convert(const d3d_format *f,const uint8_t *p,uint32_t w,uint32_t h,uint32_t pitch,void **owned,size_t *bytes,int rt)
{ (void)f;(void)w;(void)rt;*owned=0;*bytes=(size_t)pitch*h;return p; }
static int take_4444_upload(uint32_t w,uint32_t h,const void **p,size_t *b,uint8_t **o) { (void)w;(void)h;(void)p;(void)b;(void)o;return 0; }
static int luma_expand_kind(const d3d_format *f) { (void)f;return 0; }
static int take_luma_upload(const d3d_format *f,uint32_t w,uint32_t h,const void **p,size_t *b,uint8_t **o) { (void)f;(void)w;(void)h;(void)p;(void)b;(void)o;return 0; }
static void void_fatal(const char *s) { (void)s;ExitProcess(9002); }
static void free(void *p) { CHECK(!p); }
static void *bump_retry(int which,VkDeviceSize n,VkDeviceSize align,VkDeviceSize *offset)
{ (void)align;CHECK(which==2&&n==4);*offset=0;return staging; }
static void flush_staging(void) {}
'''
    source += "\n" + function(fmt, "texel_bytes") + "\n" + function(vk, "volume_create") + "\n"
    # The upload entry is public rather than static.
    source += function(vk.replace("void cdr_vk_volume_upload(", "static void cdr_vk_volume_upload("), "cdr_vk_volume_upload")
    source += r'''
#define D3D_OK 0
#define D3DERR_INVALIDCALL 0x8876086cu
#define D3DERR_OUTOFVIDEOMEMORY 0x8876017cu
#define D3DLOCK_READONLY 0x10u
#define D3DRTYPE_VOLUME 2
static uint8_t guest[65536];static uint32_t guest_at=1024,sysmem_array[16],resource_uploads;
#define GPTR(x) (guest+(x))
#define MEM32(x) (*(uint32_t *)GPTR(x))
static void *calloc(size_t n,size_t size) { CHECK(n*size<=sizeof sysmem_array);memset(sysmem_array,0,sizeof sysmem_array);return sysmem_array; }
static uint32_t void_galloc(uint32_t size) { uint32_t out=guest_at;guest_at+=size;CHECK(guest_at<sizeof guest);return out; }
static void level_dims(uint32_t w,uint32_t h,uint32_t l,uint32_t *ow,uint32_t *oh) { *ow=w>>l;*oh=h>>l;if(!*ow)*ow=1;if(!*oh)*oh=1; }
static uint32_t d3d_format_pitch(const d3d_format *f,uint32_t w) { return w*f->bits/8; }
static void d3d_texture_upload_level(d3d_texture *t,uint32_t face,uint32_t level,const void *data,uint32_t pitch)
{ (void)t;CHECK(face==0&&level==0&&pitch==4);uint16_t value;memcpy(&value,(const uint8_t *)data+18,2);CHECK(value==0x7bff);++resource_uploads; }
'''
    resource = (ROOT / "android/host/d3d9_resource.c").read_text()
    source += "\n" + "\n".join(function(resource, name) for name in ("volume_memory", "volume_desc", "volume_lock", "volume_unlock"))
    source += "\n" + function(mrt, "mrt_images") + "\n" + function(vk, "clear_target")
    source += r'''
void entry(void)
{
    VkFormat f[4]={VK_FORMAT_B8G8R8A8_UNORM,VK_FORMAT_R16G16B16A16_SFLOAT,VK_FORMAT_R32_SFLOAT,0};
    VkRenderPass a=mrt_render_pass(f,VK_FORMAT_D24_UNORM_S8_UINT,1,0);
    CHECK(a && color_count==3 && attachment_count==4 && depth_ref.attachment==3);
    CHECK(attachments[1].format==VK_FORMAT_R16G16B16A16_SFLOAT);
    CHECK(mrt_render_pass(f,VK_FORMAT_D24_UNORM_S8_UINT,1,0)==a && creations==1);
    f[1]=0;
    CHECK(mrt_render_pass(f,VK_FORMAT_D24_UNORM_S8_UINT,4,0)!=a);
    CHECK(color_count==3 && attachment_count==5 && colors[1].attachment==VK_ATTACHMENT_UNUSED);
    CHECK(colors[2].attachment==1 && depth_ref.attachment==2);
    CHECK(resolves[0].attachment==3 && resolves[1].attachment==VK_ATTACHMENT_UNUSED && resolves[2].attachment==4);
    CHECK(attachments[0].samples==VK_SAMPLE_COUNT_4_BIT && attachments[3].samples==VK_SAMPLE_COUNT_1_BIT);
    f[3]=VK_FORMAT_R8G8B8A8_UNORM;
    CHECK(mrt_render_pass(f,0,2,0) && color_count==4 && attachment_count==6);
    CHECK(colors[3].attachment==2 && resolves[3].attachment==5);
    f[0]=VK_FORMAT_B8G8R8A8_SRGB;
    CHECK(mrt_render_pass(f,0,2,0) && attachments[0].format==VK_FORMAT_B8G8R8A8_SRGB);
    CHECK(mrt_render_pass(f,VK_FORMAT_D24_UNORM_S8_UINT,2,1));
    CHECK(attachments[depth_ref.attachment].initialLayout==VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    CHECK(depth_ref.layout==VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    f[1]=f[2]=f[3]=0; single_pass=(VkRenderPass)(uintptr_t)100;
    CHECK(mrt_render_pass(f,0,1,0)==single_pass);
    CHECK(srgb_format(VK_FORMAT_R8G8B8A8_UNORM)==VK_FORMAT_R8G8B8A8_SRGB);
    CHECK(srgb_format(VK_FORMAT_BC3_UNORM_BLOCK)==VK_FORMAT_BC3_SRGB_BLOCK);
    CHECK(srgb_format(VK_FORMAT_R16_SFLOAT)==VK_FORMAT_R16_SFLOAT);
    CHECK(srgb_format(VK_FORMAT_D16_UNORM)==VK_FORMAT_D16_UNORM);
    CHECK(color_usage(VK_FORMAT_D16_UNORM,1,1)&VK_IMAGE_USAGE_SAMPLED_BIT);
    int depth=0;
    d3d_format df16={FOURCC('D','F','1','6'),1,0},intz={FOURCC('I','N','T','Z'),1,0},r16={111,0,0};
    CHECK(storage_format(&df16,0,&depth)==VK_FORMAT_D16_UNORM && depth);
    CHECK(storage_format(&intz,0,&depth)==VK_FORMAT_D24_UNORM_S8_UINT && depth);
    CHECK(storage_format(&r16,0,&depth)==VK_FORMAT_R16_SFLOAT && !depth);
    VkStencilOp expected[]={VK_STENCIL_OP_KEEP,VK_STENCIL_OP_ZERO,VK_STENCIL_OP_REPLACE,VK_STENCIL_OP_INCREMENT_AND_CLAMP,
        VK_STENCIL_OP_DECREMENT_AND_CLAMP,VK_STENCIL_OP_INVERT,VK_STENCIL_OP_INCREMENT_AND_WRAP,VK_STENCIL_OP_DECREMENT_AND_WRAP};
    for(unsigned i=0;i<8;++i) CHECK(stencil_op(i+1)==expected[i]);
    d3d_device d={0};
    vimg im[4]={{.format=VK_FORMAT_B8G8R8A8_UNORM},{0},{.format=VK_FORMAT_R32_SFLOAT},{.format=VK_FORMAT_R8G8B8A8_UNORM}};
    vimg dep={.aspect=VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT,.depth=1};
    d3d_surface rt[4]={{&d,im},{&d,im+1},{&d,im+2},{&d,im+3}};
    d.rt[0]=rt;d.rt[2]=rt+2;d.rt[3]=rt+3;d.st.rs[194]=1;
    vimg *bound[4]; VkFormat formats[4];
    CHECK(mrt_images(rt,im,bound,formats,1)==4);
    CHECK(formats[0]==VK_FORMAT_B8G8R8A8_SRGB && !formats[1] && formats[3]==VK_FORMAT_R8G8B8A8_UNORM);
    clear_target(rt,im,&dep,7,0x80402010u,0.25f,123,3,4,50,60);
    CHECK(clear_count==4 && clear_srgb);
    CHECK(clear_at[0].colorAttachment==0 && clear_at[1].colorAttachment==2 && clear_at[2].colorAttachment==3);
    CHECK(clear_at[0].clearValue.color.float32[0]==64/255.0f && clear_at[0].clearValue.color.float32[3]==128/255.0f);
    CHECK(clear_at[3].aspectMask==(VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT));
    CHECK(clear_at[3].clearValue.depthStencil.depth==0.25f && clear_at[3].clearValue.depthStencil.stencil==123);
    CHECK(clear_rect.rect.offset.x==3 && clear_rect.rect.extent.height==60);
    CHECK(dep.depth_version==1 && depth_version_clock==1);
    clear_target(rt,im,&dep,4,0,1.0f,9,0,0,50,60);
    CHECK(clear_count==1 && clear_at[0].aspectMask==VK_IMAGE_ASPECT_STENCIL_BIT);
    CHECK(dep.depth_version==1 && depth_version_clock==1);
    CHECK(stage_slot(1,2)==18&&stage_slot(1,3)==19&&stage_slot(0,2)==2&&stage_slot(1,4)==-1);
    d3d_texture vol={2,2,3,2,0,&r16};
    CHECK(volume_create(&vol,VK_FORMAT_R16_SFLOAT,(VkComponentMapping){0}));
    CHECK(volume_info.imageType==VK_IMAGE_TYPE_3D&&volume_info.extent.depth==3&&volume_info.arrayLayers==1);
    CHECK(volume_view_type==VK_IMAGE_VIEW_TYPE_3D&&vol.gl);
    uint16_t voxels[12];for(unsigned i=0;i<12;++i) voxels[i]=100+i;
    cdr_vk_volume_upload(&vol,0,0,0,2,2,(const uint8_t *)voxels,4);
    CHECK(volume_copies==6&&volume_zmask==7&&volume_image.layout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    r16.bits=16;vol.format=111;
    uint32_t shadow=volume_memory(&vol,0);CHECK(shadow);
    memcpy(GPTR(shadow),voxels,sizeof voxels);
    MEM32(64)=1;MEM32(68)=0;MEM32(72)=2;MEM32(76)=1;MEM32(80)=2;MEM32(84)=3;
    CHECK(volume_lock(&vol,0,128,64,0)==D3D_OK);
    CHECK(MEM32(128)==4&&MEM32(132)==8&&MEM32(136)==shadow+18);
    uint16_t edited=0x7bff;memcpy(GPTR(MEM32(136)),&edited,2);
    CHECK(volume_unlock(&vol,0)==D3D_OK&&resource_uploads==1);
    CHECK(volume_lock(&vol,0,128,0,D3DLOCK_READONLY)==D3D_OK);
    CHECK(volume_unlock(&vol,0)==D3D_OK&&resource_uploads==1);
    CHECK(volume_unlock(&vol,0)==D3DERR_INVALIDCALL);
    CHECK(volume_desc(&vol,0,256)==D3D_OK&&MEM32(260)==D3DRTYPE_VOLUME&&MEM32(280)==3);
    ExitProcess(0);
}
'''
    with tempfile.TemporaryDirectory(prefix="splitsecond-vk-test-") as temp:
        c, exe = Path(temp) / "test.c", Path(temp) / "test.exe"
        c.write_text(source)
        cmd = [str(llvm / "bin/clang.exe"), "--target=x86_64-pc-windows-msvc", "-std=c11",
               "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-c",
               "-I", str(llvm / "sysroot/usr/include/vulkan"), "-idirafter", str(llvm / "sysroot/usr/include"), str(c), "-o", str(c.with_suffix(".obj"))]
        subprocess.run(cmd, check=True)
        subprocess.run([str(llvm / "bin/ld.lld.exe"), "-flavor", "link", "/entry:entry", "/subsystem:console",
                        str(c.with_suffix(".obj")), str(kernel), f"/out:{exe}"], check=True)
        result = subprocess.run([str(exe)], timeout=15)
        if result.returncode:
            raise AssertionError(f"Vulkan mock assertion failed at generated C line {result.returncode}")
    import shader_vulkan
    shader = shader_vulkan.vulkanize("#version 300 es\nuniform sampler2D vs_s2;\nuniform sampler3D vs_s3;\nvoid main() { gl_Position = textureLod(vs_s2, vec2(0.5), 0.0) + textureLod(vs_s3, vec3(0.5), 0.0); }", 0, [])
    assert "set=0" in shader and "sampler3D" in shader and "textureLod" in shader
    with tempfile.TemporaryDirectory(prefix="splitsecond-vtf-") as temp:
        src = Path(temp) / "test.vert"
        src.write_text(shader)
        subprocess.run([str(shader_vulkan.GLSLC), "--target-env=vulkan1.0", str(src), "-o", str(src.with_suffix(".spv"))], check=True)
    print("PASS: MRT/cache/MSAA/clears, stencil, read-only depth, sRGB, full 3D uploads and vertex texture SPIR-V")


if __name__ == "__main__":
    main()
