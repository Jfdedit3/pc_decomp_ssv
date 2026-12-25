/* How much of the world the camera shows.
 *
 * Width: the game keeps the horizontal field of view of a 16:9 screen on every screen (00793550 with "wide" set answers
 * 16/9, 004B8EC0 and 00A74DC0 divide by the real aspect; 00451350, the camera of the menus, does the same), so a wider
 * screen lost picture above and below: a fifth on a 20:9 phone, where the menus' cards ran into their titles and over
 * the edge of the screen. ss_view_aspect answers with the real aspect on screens wider than 16:9: the vertical field of view stays
 * as designed and the sides show more. The view's frustum is made from the same two numbers, so culling follows.
 *
 * Field of view: the driving cameras alone (chase, bumper, bonnet) take their angle from a curve over the speed in
 * 00AAC2C0. The player's percentage is applied to that target, the game's own smoothing and changes stay.
 *
 * Level horizon: while the player steers by tilting the phone, the camera rolls against the phone (nativeCameraRoll). The
 * roll goes into the step that turns the finished cameras into the views of the renderer (004B8EC0), so the view matrix,
 * the frustum of the culling, the sky, the shadows and the places of the power play icons all come from the rolled camera,
 * and the cameras themselves, which are smoothed from their own last value, never see it. */
#include "host.h"
#include <jni.h>
#include <math.h>
#include <stdatomic.h>

#define WIDE (16.0f / 9.0f)
static _Atomic int percent = 100;
static _Atomic float roll_wanted;   /* radians, clockwise on the screen is positive */

float ss_view_aspect(float wide)
{
    uint32_t display = MEM32(0xD57DA8);
    float w = (float)(int32_t)MEM32(display + 48), h = (float)(int32_t)MEM32(display + 52);
    return h > 0 && w / h > wide ? w / h : wide;
}

float ss_view_wider(void) { return ss_view_aspect(WIDE) / WIDE; }

/* Flat Flash movies (headlines, messages, pause menu, loading pages) are drawn for a stage of 1280 x 720 and were
 * stretched to the whole width. On a wider screen the renderer now shows more than the stage at the sides, so the movie
 * keeps its shape in the middle. Bars, panels and backgrounds that end at the edge of the stage would end in the
 * picture then: the vertex shaders of the shapes carry such corners on to the edge of the screen (tools/
 * build_boot_shaders.py; the numbers go into the unused z of the first two matrix rows). */
static float flash_next = 1, flash_wider = 1;

void ss_flash_place(uint32_t target) /* 00536ED0, 00537100: a flat movie is about to be drawn */
{
    uint32_t display = MEM32(0xD57DA8);
    /* A movie drawn into a texture has another target. */
    flash_next = target && MEM32(target + 76) == MEM32(display + 48) && MEM32(target + 80) == MEM32(display + 52) ? ss_view_wider() : 1;
}

void ss_flash_frame(uint32_t sides) /* 00535240, start of a movie: left and right side of the part that is shown */
{
    float left = MEMF(sides), more = (MEMF(sides + 4) - left) * (flash_next - 1) * .5f;
    flash_wider = flash_next; flash_next = 1;
    if (more > 0) { MEMF(sides) = left - more; MEMF(sides + 4) += more; }
}

void ss_flash_edge(uint32_t rows) /* 005350A0, the matrix of a shape: 1280 units end here, and by how much to go on */
{
    if (flash_wider > 1) { MEMF(rows + 8) = .998f / flash_wider; MEMF(rows + 24) = flash_wider - 1; }
}

/* 0055CE20: the power play icons are square in pixels already, so their box is widened by what ss_flash_frame takes. */
double ss_flash_icon_left(uint32_t icon) { return MEMF(icon) - (MEMF(icon + 8) - MEMF(icon)) * (ss_view_wider() - 1) * .5f; }

/* angle: vertical, radians. The widest original angle is 90 degrees (the game's own limit). */
float ss_driving_view_angle(float angle)
{
    int p = atomic_load_explicit(&percent, memory_order_relaxed);
    return p == 100 ? angle : fminf(angle * (float)p * .01f, 2.2f);
}

JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeFieldOfView(JNIEnv *env, jclass type, jint value)
{
    (void)env; (void)type;
    atomic_store_explicit(&percent, value < 50 ? 50 : value > 150 ? 150 : value, memory_order_relaxed);
}

/* 004B8EC0, once per frame: camera i of the manager (+8 -> 1632 bytes each) has its place at +1088, then the directions to
 * the right (+1104), up (+1120) and ahead (+1136). The two that span the picture are turned for this call only. */
void ss_camera_views(void (*lifted)(void))
{
    static float roll;
    static uint64_t last;
    uint64_t now = void_monotonic_ns();
    float wanted = atomic_load_explicit(&roll_wanted, memory_order_relaxed), dt = (float)(now - last) * 1e-9f;
    last = now;
    /* The sensor reports 50 times a second, the picture comes 60 times: smoothed over about 50 ms. */
    roll += (wanted - roll) * (1 - expf(-fminf(dt, .1f) / .05f));
    if (fabsf(roll) < .0005f && !(fabsf(wanted) >= .0005f)) roll = 0;
    uint32_t views = MEM32(0xD596A0), cameras = MEM32(g_ecx + 8), right = cameras + 1104, up = cameras + 1120;
    int one = MEM32(views + 8) == 1 || MEM32(views) == 1;   /* 007933E0; a split screen has two cameras and no tilting */
    if (roll == 0 || !one) { lifted(); return; }
    float r[3], u[3], c = cosf(roll), s = sinf(roll);
    for (unsigned i = 0; i < 3; ++i) { r[i] = MEMF(right + 4 * i); u[i] = MEMF(up + 4 * i); }
    for (unsigned i = 0; i < 3; ++i) { MEMF(right + 4 * i) = c * r[i] - s * u[i]; MEMF(up + 4 * i) = c * u[i] + s * r[i]; }
    lifted();
    for (unsigned i = 0; i < 3; ++i) { MEMF(right + 4 * i) = r[i]; MEMF(up + 4 * i) = u[i]; }
}

/* How far the picture is turned against the phone, in degrees; 0 = as in the original. */
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeCameraRoll(JNIEnv *env, jclass type, jfloat degrees)
{
    (void)env; (void)type;
    if (isfinite(degrees)) atomic_store_explicit(&roll_wanted, fmaxf(-50, fminf(50, degrees)) * .017453293f, memory_order_relaxed);
}

/* One line per race and per change of the option, a second after it: what the camera really shows. often: every two
 * seconds (userdata/menu-debug). */
void ss_camera_log(int driving, uint32_t world, int often)
{
    static uint32_t last_world, wait;
    static int last_percent;
    int p = atomic_load_explicit(&percent, memory_order_relaxed);
    if (!driving) return;
    if (world != last_world || p != last_percent) { last_world = world; last_percent = p; wait = 60; }
    if (!wait || --wait) return;
    if (often) wait = 120;
    uint32_t views = MEM32(0xD596A0), display = MEM32(0xD57DA8);
    if (!views || !void_vm_readable(views + 104, 8)) return;
    float w = MEMF(views + 104), h = MEMF(views + 108), degrees = 114.59156f;
    void_log("[race] view: picture %ux%u, vertical %.1f, horizontal %.1f degrees, shape %.3f, field of view %d %%",
        MEM32(display + 48), MEM32(display + 52), degrees * atanf(h * .5f), degrees * atanf(w * .5f), h > 0 ? w / h : 0, p);
}
