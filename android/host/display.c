/* copied from crashday/android/host/display.c 2026-12-05, adapted for split_second_pc */
#include "host.h"
#include "input.h"
#include <unistd.h>

extern uint32_t void_android_refresh_count(void) __attribute__((weak));
extern uint32_t void_android_refresh_rate(int index) __attribute__((weak));
extern void void_android_request_refresh(uint32_t rate) __attribute__((weak));

/* One process-wide guest extent, chosen before GetCommandLine is cached.
 * The screen's own size (600 lines below 4 GiB RAM) is the most that the picture gets; the size that the game starts
 * with and the size of its 3D picture come from there (ss_scene.c). 4096 = attachment limit of all GLES 3 phones. */
extern int void_android_display_size(int *, int *) __attribute__((weak));
static pthread_once_t extent_once = PTHREAD_ONCE_INIT;
static int virtual_width, virtual_height, screen_width, screen_height;
extern void ss_scene_start(int *w, int *h);
static void startup_extent(void)
{
    int sw = 1920, sh = 1080;
    if (void_android_display_size) void_android_display_size(&sw, &sh);
    if (sw <= 0 || sh <= 0) { sw = 1920; sh = 1080; }
    const char *aspect = getenv("SPLITSECOND_ASPECT");
    int across = aspect && !strcmp(aspect, "16:9") ? 16 : aspect && !strcmp(aspect, "5:4") ? 5 : 0, down = across == 16 ? 9 : 4;
    if (across && sw * down > sh * across) sw = sh * across / down;      /* bars at the sides */
    else if (across) sh = sw * down / across;
    /* GL capabilities are not known before guest command-line construction.
     * RAM provides the early low-memory signal; the texture policy also checks S3TC. */
    long pages = sysconf(_SC_PHYS_PAGES), page_size = sysconf(_SC_PAGESIZE);
    uint64_t ram = pages > 0 && page_size > 0 ? (uint64_t)pages * page_size : 0;
    int low = ram && ram < (UINT64_C(4) << 30);
    char path[256], mode[16] = "auto";
    snprintf(path, sizeof path, "/data/user/%u/org.splitsecond.port/files/tex-memory",
        (unsigned)getuid() / 100000);
    FILE *f = fopen(path, "r");
    if (f) { if (fscanf(f, "%15s", mode) != 1) strcpy(mode, "auto"); fclose(f); }
    if (!strcmp(mode, "low")) low = 1;
    if (!strcmp(mode, "full")) low = 0;
    const char *lines = getenv("SS_SCREEN_LINES");
    virtual_height = lines && *lines ? atoi(lines) : low ? 600 : sh;
    if (virtual_height > sh || virtual_height < 480) virtual_height = sh;
    double width = (double)sw * virtual_height / sh;
    if (width > 4096) { virtual_height = (int)(4096.0 * sh / sw); width = 4096; }
    virtual_width = virtual_height == sh ? sw & ~1 : (int)(width + 4) / 8 * 8;   /* a pixel of the screen is a pixel of the picture */
    if (virtual_width < 800 || virtual_height < 600) {
        virtual_width = low ? 1280 : 1536; virtual_height = low ? 600 : 864;
    }
    screen_width = virtual_width; screen_height = virtual_height;
    ss_scene_start(&virtual_width, &virtual_height);
    char text[24];
    snprintf(text, sizeof text, "%d", virtual_width); setenv("CRASHDAY_RENDER_WIDTH", text, 1);
    snprintf(text, sizeof text, "%d", virtual_height); setenv("CRASHDAY_RENDER_HEIGHT", text, 1);
    void_log("[display] startup drawable=%dx%d virtual=%dx%d aspect=%s", sw, sh,
             virtual_width, virtual_height, aspect ? aspect : "device");
}
void void_display_extent(int *w, int *h)
{
    pthread_once(&extent_once, startup_extent);
    *w = virtual_width; *h = virtual_height;
}

/* All that the picture can have, for ss_scene.c; not before the game's own size is known. */
void void_screen_extent(int *w, int *h) { *w = screen_width; *h = screen_height; }

static void display_mode(uint32_t out, int width, int height, uint32_t rate)
{
    memset(GPTR(out), 0, 220);
    void_utf8_to_gw("Crashday Android display", out, 32);
    MEM16(out + 64) = 0x0401;
    MEM16(out + 68) = 220;
    MEM32(out + 72) = 0x00040000u | 0x00080000u | 0x00100000u | 0x00400000u | 0x20u;
    MEM32(out + 76 + 8) = 0;
    MEM32(out + 76 + 12) = 0;
    MEM16(out + 166) = 96;
    MEM32(out + 168) = 32;
    MEM32(out + 172) = (uint32_t)width;
    MEM32(out + 176) = (uint32_t)height;
    MEM32(out + 184) = rate;
}

WINAPI_EXPORT("user32.dll", EnumDisplaySettingsW, 3)
{
    uint32_t index = ARG(1);
    int current = index == 0xFFFFFFFFu || index == 0xFFFFFFFEu;
    uint32_t count = void_android_refresh_count ? void_android_refresh_count() : 1;
    if (!current && index >= count) return 0;
    uint32_t rate = void_android_refresh_rate ? void_android_refresh_rate(current ? -1 : (int)index) : 60;
    int width, height;
    void_display_extent(&width, &height);
    display_mode(ARG(2), width, height, rate);
    return 1;
}

WINAPI_EXPORT("user32.dll", EnumDisplayDevicesW, 4)
{
    if (ARG(1) != 0 || ARG(3) != 0) return 0;
    uint32_t out = ARG(2);
    memset(GPTR(out), 0, 836);
    void_utf8_to_gw("\\\\.\\DISPLAY1", out, 32);
    void_utf8_to_gw("Crashday Android display", out + 64, 128);
    MEM32(out + 320) = 1 | 4;
    void_utf8_to_gw("ANDROID", out + 324, 128);
    void_utf8_to_gw("SplitSecond", out + 580, 128);
    return 1;
}

WINAPI_EXPORT("user32.dll", ChangeDisplaySettingsExW, 5)
{
    uint32_t mode = ARG(1);
    if (mode && !(ARG(3) & 2u)) { /* CDS_TEST only validates the mode. */
        int width = (int)MEM32(mode + 172), height = (int)MEM32(mode + 176);
        if (width > 0 && height > 0) void_input_set_screen_size(width, height);
        if (void_android_request_refresh) void_android_request_refresh(MEM32(mode + 184));
    }
    return 0;
}

WINAPI_EXPORT("user32.dll", EnumDisplayMonitors, 4)
{
    int width, height;
    void_display_extent(&width, &height);
    uint32_t rect = void_galloc(16);
    MEM32(rect) = 0;
    MEM32(rect + 4) = 0;
    MEM32(rect + 8) = (uint32_t)width;
    MEM32(rect + 12) = (uint32_t)height;
    uint32_t args[4] = { 1, ARG(1), rect, ARG(3) };
    uint32_t result = void_call_guest(ARG(2), 4, args, 1);
    void_gfree(rect);
    return result;
}

WINAPI_EXPORT("user32.dll", ChangeDisplaySettingsA, 2)
{
    uint32_t mode=ARG(0);if(!mode)return 0;
    if(!void_vm_readable(mode,124)||MEM16(mode+36)<124)return (uint32_t)-2;
    uint32_t fields=MEM32(mode+40);
    if((fields&0x80000)&&(!MEM32(mode+108)||MEM32(mode+108)>16384))return (uint32_t)-2;
    if((fields&0x100000)&&(!MEM32(mode+112)||MEM32(mode+112)>16384))return (uint32_t)-2;
    if(!(ARG(1)&2)) {
        if((fields&0x180000)==0x180000)void_input_set_screen_size(MEM32(mode+108),MEM32(mode+112));
        if((fields&0x400000)&&void_android_request_refresh)void_android_request_refresh(MEM32(mode+120));
    }
    return 0;
}
