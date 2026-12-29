/* The size of the 3D picture, apart from the size of the finished picture.
 *
 * The game knows one resolution: the back buffer's. Its render graph (00A07190 at a change between menus and race,
 * 00A07470 at a change of the options) gets that size from 00D4BE58/5C, doubled in the highest quality tier, and makes
 * every target of the scene from it. Here the back buffer has the size of the screen and 00D4BE58/5C the size the player
 * chose, so only the graph's last node (00A07600: the finished picture, on which messages, menus and icons are drawn)
 * has the screen's own size: the last draw of the 3D picture enlarges it, text and HUD stay sharp. The places that make
 * the step of a blur or a mask from the size of the back buffer take the scene's size too (hook_scene in
 * tools/lift_splitsecond.py).
 *
 * On a slow GPU the finished picture has 864 lines, or as many as the 3D picture if that has more, and the window pass
 * enlarges it: all lines of the screen cost a Redmi Note 8 Pro (Mali-G76 MC4) 7 % of its frame rate.
 *
 * A change while the game runs takes the way of the game's own options (00470C80): new size, new graph, reset of the
 * device, before a frame of the race or the menus begins, where the game itself looks for a lost device. */
#include "host.h"
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <jni.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>
#include <unistd.h>

enum { MODE = 0xD4BE58, DISPLAY = 0xD57DA8, QUALITY = 0xD0B4D0 };
enum { SURE_LINES = 864, FULL_LINES = 1080 };
extern float d3d_gl_frame_rate(void);
void void_screen_extent(int *w, int *h);
static _Atomic int scene_percent;          /* lines of the 3D picture in percent of the screen's; 0 = automatic */
static _Atomic uint64_t scene_changed;     /* when, in ms: a row that is still being moved waits */
static uint32_t graph;                     /* 1 = race, 2 = menus */
static int front_size[2];                  /* the finished picture of the graph that is made now */

static uint64_t now_ms(void)
{
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

/* Which GPUs get all lines of the screen, by name. Mali: from G610 on, G77, G78, Immortalis, not those that name less than
 * six cores; Adreno: 650, 660, 690 and from 730 on without the small 810; PowerVR: DXT with 48 units (Pixel 10).
 * Measured are only the Mali-G715 MC7 of the Pixel 10a (fast) and the Mali-G76 MC4 of the Redmi Note 8 Pro (slow). */
static int fast_name(const char *name)
{
    const char *mali = strstr(name, "Mali-G"), *adreno = strstr(name, "Adreno"), *dxt = strstr(name, "DXT-"), *cores = strstr(name, " MC");
    int n = mali ? atoi(mali + 6) : 0;
    if (adreno) {
        n = atoi(adreno + strcspn(adreno, "0123456789"));
        return n == 650 || n == 660 || n == 690 || (n >= 730 && n != 810);
    }
    if (dxt) return atoi(dxt + 4) >= 48;
    return (strstr(name, "Immortalis") || n >= 610 || n == 77 || n == 78) && (!cores || atoi(cores + 3) >= 6);
}

/* The size of the picture is fixed before the game starts its renderer, so the name comes from a context of our own. */
static int gpu_fast;
static void read_gpu(void)
{
    char name[96] = "";
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    const EGLint want[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE };
    const EGLint one[] = { EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE }, version[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    EGLConfig config; EGLint found = 0;
    if (eglGetCurrentContext() == EGL_NO_CONTEXT && eglInitialize(d, NULL, NULL) && eglChooseConfig(d, want, &config, 1, &found) && found) {
        EGLSurface surface = eglCreatePbufferSurface(d, config, one);
        EGLContext context = eglCreateContext(d, config, EGL_NO_CONTEXT, version);
        if (eglMakeCurrent(d, surface, surface, context)) {
            const char *text = (const char *)glGetString(GL_RENDERER);
            snprintf(name, sizeof name, "%s", text ? text : "");
            eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        }
        if (context != EGL_NO_CONTEXT) eglDestroyContext(d, context);
        if (surface != EGL_NO_SURFACE) eglDestroySurface(d, surface);
        eglReleaseThread();
    }
    const char *test = getenv("SS_GPU_FAST");
    gpu_fast = fast_name(name);
    if (test && *test) gpu_fast = atoi(test) != 0;
    void_log("[scene] GPU \"%s\": %s", name, gpu_fast ? "fast" : "slow");
}
static int fast(void)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, read_gpu);
    return gpu_fast;
}

/* The automatic size: every line of the screen (at most 1080) on a fast GPU at the lowest quality tier, else 864 lines,
 * the size of all versions before this one. No name says how fast a GPU is in this game, so a race decides in the end:
 * when it missed the frame limit, the next ones have 864 lines, for this tier and this limit. One heavy scene or a hot phone
 * is no verdict for ever: after some races in a row that held the limit (RETRY_FIRST, twice as many after every miss, at
 * most RETRY_MOST) one is tried with all lines again. The size never changes during a race. Kept between starts. */
enum { RETRY_FIRST = 3, RETRY_MOST = 24 };
static int missed_tier = -2, missed_limit; /* the pair that missed; -2 = file not read yet, -1 = none */
static int held, retry_after = RETRY_FIRST; /* races that held the limit since then; how many it takes for a new try */
/* Two players on one screen are two pictures: what such a race misses says nothing about the others. It counts for the
 * next race of two at this limit only, and is not kept in the file. */
static int split_race, split_missed; /* the limit that was missed, 0 = none */
static FILE *missed_file(const char *mode)
{
    char path[128];
    snprintf(path, sizeof path, "/data/user/%u/org.splitsecond.port/files/scene-auto", (unsigned)getuid() / 100000);
    return fopen(path, mode);
}
static void missed_write(void)
{
    FILE *f = missed_file("w");
    if (!f) return;
    if (missed_tier >= 0 || retry_after > RETRY_FIRST) fprintf(f, "%d %d %d %d\n", missed_tier, missed_limit, held, retry_after);
    fclose(f);
}
static int automatic_lines(int h)
{
    if (missed_tier == -2) {
        FILE *f = missed_file("r");
        int n = f ? fscanf(f, "%d %d %d %d", &missed_tier, &missed_limit, &held, &retry_after) : 0;     /* older versions wrote two */
        if (n < 2) missed_tier = -1;
        if (n < 4 || held < 0 || retry_after < RETRY_FIRST || retry_after > RETRY_MOST) { held = 0; retry_after = RETRY_FIRST; }
        if (f) fclose(f);
    }
    int tier = (int)MEM32(QUALITY);
    int full = tier == 0 && fast() && !(split_race && split_missed && split_missed <= (int)d3d_gl_frame_rate()) && !(missed_tier == tier && missed_limit <= (int)d3d_gl_frame_rate() && held < retry_after);
    int lines = full ? FULL_LINES : SURE_LINES;
    int fps = port_fps_effective();
    if (fps > 60) lines = (int)(lines * sqrt(60.0 / fps));
    return h < lines ? h : lines;
}

/* Frame rate of the race that runs; a gap of more than 0.2 s is a loading or a pause. */
static uint64_t race_last, race_ms;
static uint32_t race_frames;
static void race_over(int lines)
{
    double limit = d3d_gl_frame_rate(), fps = race_ms ? race_frames * 1000.0 / race_ms : 0;
    if (race_frames > 30 * limit) {
        void_log("[scene] race%s: %.1f of %.0f fps with %d lines", split_race ? " of two" : "", fps, limit, lines);
        int tier = (int)MEM32(QUALITY), missed = missed_tier == tier && missed_limit <= (int)limit;
        if (atomic_load(&scene_percent)) { }
        else if (split_race) {
            if (lines > SURE_LINES && fps < 0.92 * limit) split_missed = (int)limit;
        } else if (lines <= SURE_LINES) {
            if (missed && held < retry_after) {
                held = fps >= 0.97 * limit ? held + 1 : 0;
                void_log("[scene] %d of %d races in a row held the limit%s", held, retry_after, held < retry_after ? "" : ": the next one has all lines again");
                missed_write();
            }
        } else if (fps >= 0.92 * limit) {
            if (missed) { missed_tier = -1; held = 0; missed_write(); }
        } else {
            if (missed && retry_after < RETRY_MOST) retry_after *= 2;      /* the new try missed as well */
            missed_tier = tier; missed_limit = (int)limit; held = 0;
            void_log("[scene] the next races have %d lines, until %d in a row held the limit", SURE_LINES, retry_after);
            missed_write();
        }
    }
    race_ms = race_frames = 0;
}

/* A picture with `lines` lines in the shape of w x h; all lines = every pixel of it. */
static void shape(int lines, int w, int h, int size[2])
{
    if (lines < 360) lines = 360;
    if (lines >= h) { size[0] = w; size[1] = h; return; }
    size[1] = lines & ~7;
    size[0] = (int)((double)w * size[1] / h + 4) / 8 * 8;
}

/* The 3D picture and the finished one on this screen. */
static void sizes(int scene[2], int front[2])
{
    static int fixed = -1;           /* userdata/scene-lines, for tests */
    if (fixed < 0) {
        const char *text = getenv("SS_SCENE_LINES");
        fixed = text && *text ? atoi(text) : 0;
    }
    int w, h, p = atomic_load(&scene_percent);
    void_screen_extent(&w, &h);
    shape(fixed > 0 ? fixed : p > 0 ? (h * p + 50) / 100 : automatic_lines(h), w, h, scene);
    shape(fast() ? h : scene[1] > SURE_LINES ? scene[1] : SURE_LINES, w, h, front);
}

/* The finished picture that the game starts with (display.c). */
void ss_scene_start(int *w, int *h)
{
    int scene[2], front[2];
    sizes(scene, front);
    *w = front[0]; *h = front[1];
}

static int scene_lines;
static void set_scene(void)
{
    int scene[2], front[2];
    sizes(scene, front);
    if (scene[1] >= front_size[1]) { scene[0] = front_size[0]; scene[1] = front_size[1]; }
    MEM32(MODE) = (uint32_t)scene[0];
    MEM32(MODE + 4) = (uint32_t)scene[1];
    if (scene_lines != scene[1]) void_log("[scene] 3D picture %dx%d, finished picture %dx%d", scene[0], scene[1], front_size[0], front_size[1]);
    scene_lines = scene[1];
}

/* 00A07140 has just stored the display mode as the size of the render graph. */
void ss_scene_extent(void)
{
    front_size[0] = (int)MEM32(MODE); front_size[1] = (int)MEM32(MODE + 4);
    scene_lines = 0;
    set_scene();
}

/* 00A07600: width (0) or height (1) of the finished picture. The highest tier draws it twice as large, as before. */
uint32_t ss_scene_front(int height)
{
    return (uint32_t)front_size[height] << (MEM32(QUALITY) == 3);
}

/* 00A07190: the graph of the logos (0), of a race (1) or of the menus (2) is about to be made. */
void ss_scene_graph(uint32_t kind)
{
    extern void d3d_shader_retry_scene(void);
    extern void port_fps_scene(unsigned);
    d3d_shader_retry_scene();
    if (graph == 1) {
        extern void d3d_palette_race_end(void);
        d3d_palette_race_end();
        race_over(scene_lines);
    }
    port_fps_scene(kind);
    split_race = kind == 1 && MEM32(0xD621A4u) == 2; /* players on this screen */
    if (graph && kind) set_scene();
    graph = kind;
}

/* The effects at the end of a frame (00493D10) go to and fro between the finished picture and one more target of the
 * scene's size, "FullScreenPingPong", so that the last one writes the finished picture. With three of them (tone map, motion
 * blur, colours: tier 2) the first one writes it too, and the picture would be enlarged, made small and enlarged again.
 * One more target like the other keeps the first step at the scene's size. */
static const char pong_name[] = "ScenePingPong";
void ss_scene_targets(void)              /* 00AE7EF0 has just listed the targets of the effects */
{
    static uint32_t entry, name;
    if ((int32_t)MEM32(QUALITY) < 2 || (int)MEM32(MODE + 4) == front_size[1]) return;
    if (!entry) { entry = void_galloc(96); name = void_galloc(sizeof pong_name); memcpy(GPTR(name), pong_name, sizeof pong_name); }
    uint32_t eax = g_eax, ecx = g_ecx, edx = g_edx;
    void_call_guest_this(0x004134A0u, entry, 1, &name);
    const uint32_t row[6] = { MEM32(MODE) << (MEM32(QUALITY) == 3), MEM32(MODE + 4) << (MEM32(QUALITY) == 3), 9 };
    memcpy(GPTR(entry + 72), row, sizeof row);
    void_call_guest_this(0x00AE7E60u, 0xD53510u, 1, &entry);
    void_call_guest_this(0x0052F5D0u, entry, 0, NULL);
    g_eax = eax; g_ecx = ecx; g_edx = edx;
}
static uint32_t pong;                    /* the extra target, if the effects of this frame begin there */
uint32_t ss_scene_first(uint32_t effects, uint32_t target)      /* where the first of the effects draws: with three the finished picture */
{
    pong = 0;
    if ((int32_t)MEM32(effects + 28) < 3 || target != MEM32(effects + 40)) return target;
    uint32_t nodes = MEM32(MEM32(DISPLAY)), at = MEM32(nodes + 24), key = UINT32_MAX;
    for (const char *c = pong_name; *c; ++c) {
        key ^= (uint8_t)*c;
        for (int bit = 0; bit < 8; ++bit) key = key >> 1 ^ (key & 1 ? 0xEDB88320u : 0);
    }
    for (uint32_t i = 0, n = MEM32(nodes + 20); i < n && !pong; ++i) if (MEM32(at + i * 8) == key) pong = MEM32(at + i * 8 + 4);
    return pong ? pong : target;
}
uint32_t ss_scene_second(uint32_t effects, uint32_t source, uint32_t target)      /* the second one: the other target, not the finished picture yet */
{
    return pong && source == pong ? MEM32(effects + 48) : target;
}

/* A frame begins (the callers of 0050E440); device = the game's device object. */
void ss_scene_frame(uint32_t device)
{
    uint64_t since = atomic_load_explicit(&scene_changed, memory_order_relaxed), now = now_ms();
    if (graph == 1 && now - race_last < 200) { race_ms += now - race_last; ++race_frames; }
    race_last = now;
    if (!since || now - since < 400 || !device || MEM32(device + 2888) || graph < 1 || graph > 2) return;
    if (!atomic_compare_exchange_strong(&scene_changed, &since, 0)) return;
    int scene[2], front[2];
    sizes(scene, front);
    int other = (int)MEM32(device + 48) != front[0] || (int)MEM32(device + 52) != front[1];
    if (!other && (uint32_t)scene[0] == MEM32(MODE) && (uint32_t)scene[1] == MEM32(MODE + 4)) return;
    static uint32_t mode;
    if (!mode) mode = void_galloc(36);
    memcpy(GPTR(mode), GPTR(MODE), 36);
    MEM32(mode) = (uint32_t)front[0];
    MEM32(mode + 4) = (uint32_t)front[1];
    uint32_t eax = g_eax, ecx = g_ecx, edx = g_edx;
    uint32_t args[2] = { mode, MEM8(0xD8B628) };
    race_ms = race_frames = 0;
    void_call_guest(0x00A07140u, 2, args, 0);
    void_call_guest(0x00A07470u, 1, &graph, 0);
    if (other) void_call_guest_this(0x0050E4E0u, device, 1, &mode);    /* the back buffer has a new size too */
    else void_call_guest_this(0x0050E190u, device, 0, NULL);
    /* The pictures on the boards of the menus are drawn into textures that the game marks as sRGB when it makes them
     * (00776AF0), but not when it makes them again after a reset (00776C40): the boards would be too bright. */
    if (MEM8(0xD65534)) for (uint32_t node = MEM32(0xD13D40); node && node != 0xD13D44; node = MEM32(node))
        if (MEM32(node - 4) == 0xC0C9C4 && MEM32(node + 24)) MEM8(MEM32(node + 24) + 128) = 1;
    g_eax = eax; g_ecx = ecx; g_edx = edx;
}

JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeRenderScale(JNIEnv *env, jclass type, jint value)
{
    (void)env; (void)type;
    value = value < 0 ? 0 : value > 100 ? 100 : value;
    if (atomic_exchange(&scene_percent, value) == value) return;
    if (!value) { missed_tier = -1; held = split_missed = 0; retry_after = RETRY_FIRST; missed_write(); }   /* chosen again: try again */
    atomic_store(&scene_changed, now_ms());
}

/* The size that the option gives now, for its row in the menus. */
void ss_scene_chosen(int *sw, int *sh)
{
    int scene[2], front[2];
    sizes(scene, front);
    *sw = scene[0]; *sh = scene[1];
}
