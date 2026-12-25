/* Touch, text entry and skipping for the game's own front end.
 *
 * The menus are Scaleform movies (flat, or textures on 3D boards) that only show what the C++ side holds: focus index,
 * values, visible items. 004D6150 fills ten button bytes per frame for every menu (accept, back, X, Y, left, right, up,
 * down, two more), so that is the one place where a finger can act: ss_ui_frame() runs at its end on the guest main
 * thread, asks the movies which clip lies under the finger (MovieClip.hitTest, through the projection of the board),
 * and then presses the ordinary buttons until the game's own focus index says that the target is reached. Pad and
 * keyboard bytes are only ORed with, never replaced. Map of the front end: research note "front end" (UI.md). */
#include "host.h"
#include <jni.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "input.h"

extern int void_net_session_active(void); /* network.c: another player was heard in the last seconds */

void void_input_pad_buttons(uint32_t mask, int down); /* input.c: 0x40000000 = one press of the key in bits 16-23 */
int void_android_display_size(int *w, int *h);

enum { UI_A = 1, UI_B = 2, UI_X = 4, UI_Y = 8, UI_LEFT = 16, UI_RIGHT = 32, UI_UP = 64, UI_DOWN = 128, UI_START = 256 };
enum { EV_DOWN, EV_MOVE, EV_UP, EV_CANCEL, EV_BACK };

#define P_FRONTEND 0xD584A4u /* screen manager: +0xC current 3D screen node, +0x14 1 = the flat layer has the input */
#define P_PADS     0xD584A8u
#define P_LAYERS   0xD584ACu /* +8 all layers, +0xC open ones, +0x54 index of the open one with the input */
#define P_POPUP    0xD0E260u /* -1, or the layer that shows a message box */

/* First vtable of every screen class that takes input (RTTI names). */
enum {
    V_MAIN = 0xBB0F3C, V_MORE = 0xBAE60C, V_ONLINE = 0xBAFAF4, V_STATS = 0xBAD2E4, V_LEADER = 0xBAE374, V_DECALS = 0xBAE0BC,
    V_CONTROLS = 0xBAA82C, V_EVENT = 0xBB066C, V_EPISODE = 0xBB0C04, V_QUICK = 0xBAFD54, V_OPTIONS = 0xBAE934, V_POPUP3D = 0xBADA9C,
    V_LOBBY = 0xBAF834, V_VEHICLE = 0xBAEC7C, V_PROFILES = 0xBAD6DC, V_FRIENDS = 0xBAD36C, V_INVITES = 0xBAD5A4, V_TITLE = 0xBAA314,
    L_PRESS_START = 0xBB1284, L_HUD = 0xBB974C, L_SEARCH = 0xBB144C, L_ONLINE_NAME = 0xBB153C, L_PROFILE_NAME = 0xBB1644,
    L_PAUSE = 0xC1F264, L_SEASON_EVENT = 0xC2126C, L_SEASON_EPISODE = 0xC2107C, L_CAR = 0xC20CBC, L_DECAL = 0xC20DB4
};

typedef struct { float x, y; uint32_t ms; int action; } ui_event;
static pthread_mutex_t ui_lock = PTHREAD_MUTEX_INITIALIZER;
static ui_event ui_queue[128];
static unsigned ui_head, ui_count;
static float ui_mm_w = 150, ui_mm_h = 70; /* physical size of the picture */
static char ui_text_out[64];              /* text from the Android keyboard, waiting for the guest thread */
static int ui_text_submit;                /* 1 text, 2 text + accept */
static _Atomic int ui_keyboard;           /* counts taps on a text field, bit 0 = the second field of the screen */
static int text_row;
static _Atomic int ui_live;               /* a real screen (not the boot films, not the title) has been shown */
#define START_REST 3.0f                   /* seconds of the drive before the start that stay: the way to the car */
static _Atomic int ui_start_film;         /* that drive is running and a tap can shorten it */
static int film_skip;                     /* a tap wants the running film to end */
static _Atomic int ui_capture;            /* the controls screen waits for a key */
static _Atomic uint64_t ui_seen;         /* ms of the last frame in which a menu took input */
static char ui_text_now[64];              /* text of the open field, for the keyboard */
static int ui_debug = -1;

static uint32_t rd(uint32_t a) { return a >= 0x10000u && void_vm_readable(a, 4) ? MEM32(a) : 0; }
static float rf(uint32_t a) { return a >= 0x10000u && void_vm_readable(a, 4) ? MEMF(a) : 0; }

/* ---------------------------------------------------------------- Android side */
void ss_ui_touch_event(int action, float x, float y, uint32_t ms)
{
    pthread_mutex_lock(&ui_lock);
    if (action == EV_MOVE && ui_count > 1) { /* the newest move replaces the one before it */
        ui_event *last = &ui_queue[(ui_head + ui_count - 1) % 128];
        if (last->action == EV_MOVE) { *last = (ui_event){x, y, ms, action}; pthread_mutex_unlock(&ui_lock); return; }
    }
    if (ui_count < 128) ui_queue[(ui_head + ui_count++) % 128] = (ui_event){x, y, ms, action};
    pthread_mutex_unlock(&ui_lock);
}
void ss_ui_touch_size(float mm_w, float mm_h)
{
    pthread_mutex_lock(&ui_lock);
    if (mm_w > 20 && mm_w < 2000 && mm_h > 20 && mm_h < 2000) { ui_mm_w = mm_w; ui_mm_h = mm_h; }
    pthread_mutex_unlock(&ui_lock);
}
int ss_ui_keyboard_request(void) { return atomic_load(&ui_keyboard); }
int ss_ui_is_live(void) { return atomic_load(&ui_live); }
void ss_ui_text_get(char out[64])
{
    pthread_mutex_lock(&ui_lock); memcpy(out, ui_text_now, 64); pthread_mutex_unlock(&ui_lock);
}
void ss_ui_text_set(const char *text, int accept)
{
    pthread_mutex_lock(&ui_lock);
    snprintf(ui_text_out, sizeof ui_text_out, "%s", text ? text : ""); ui_text_submit = accept ? 2 : 1;
    pthread_mutex_unlock(&ui_lock);
}

/* ---------------------------------------------------------------- Scaleform view: GFxMovieRoot, 16-byte values */
static uint32_t ui_mem;
#define UI_PATH (ui_mem)
#define UI_RET  (ui_mem + 256)
#define UI_ARGS (ui_mem + 288)
#define UI_STR  (ui_mem + 384)   /* 640 bytes */
static uint32_t movie_root(uint32_t wrapper) { uint32_t r = rd(wrapper + 4); return r && rd(r) == 0xC41CA4u ? r : 0; }
static int gfx_path(const char *path)
{
    if (!ui_mem) ui_mem = void_galloc(1024);
    if (!ui_mem) return 0;
    snprintf((char *)GPTR(UI_PATH), 256, "%s", path);
    memset(GPTR(UI_RET), 0, 32);
    return 1;
}
static double value_number(uint32_t v, double none)
{
    uint32_t type = MEM32(v);
    if (type == 2) return MEM8(v + 8);
    if (type == 3) { double d; memcpy(&d, GPTR(v + 8), 8); return isfinite(d) ? d : none; }
    return none;
}
static double gfx_number(uint32_t root, const char *path, double none)
{
    if (!gfx_path(path)) return none;
    uint32_t args[2] = {UI_RET, UI_PATH};
    void_call_guest_this(MEM32(MEM32(root) + 0x30), root, 2, args);
    return value_number(UI_RET, none);
}
static void gfx_text(uint32_t root, const char *path, char *out, size_t cap)
{
    out[0] = 0;
    if (!gfx_path(path)) return;
    uint32_t args[2] = {UI_RET, UI_PATH};
    void_call_guest_this(MEM32(MEM32(root) + 0x30), root, 2, args);
    uint32_t s = MEM32(UI_RET + 8);
    if (MEM32(UI_RET) != 4) return;
    size_t n = 0;
    while (n + 1 < cap && s && void_vm_readable(s + (uint32_t)n, 1) && MEM8(s + (uint32_t)n)) { out[n] = (char)MEM8(s + (uint32_t)n); ++n; }
    out[n] = 0;
}
static void gfx_set_text(uint32_t root, const char *path, const char *text)
{
    if (!gfx_path(path)) return;
    snprintf((char *)GPTR(UI_STR), 600, "%s", text);
    memset(GPTR(UI_ARGS), 0, 16);
    MEM32(UI_ARGS) = 4; MEM32(UI_ARGS + 8) = UI_STR;
    uint32_t args[3] = {UI_PATH, UI_ARGS, 1};
    void_call_guest_this(MEM32(MEM32(root) + 0x2C), root, 3, args);
}
static int clip_hit(uint32_t root, const char *clip, double x, double y)
{
    char path[200]; snprintf(path, sizeof path, "%s.hitTest", clip);
    if (!gfx_path(path)) return 0;
    memset(GPTR(UI_ARGS), 0, 48);
    MEM32(UI_ARGS) = 3; memcpy(GPTR(UI_ARGS + 8), &x, 8);
    MEM32(UI_ARGS + 16) = 3; memcpy(GPTR(UI_ARGS + 24), &y, 8);
    MEM32(UI_ARGS + 32) = 2;
    uint32_t args[4] = {UI_PATH, UI_RET, UI_ARGS, 3};
    void_call_guest_this(MEM32(MEM32(root) + 0x48), root, 4, args);
    return value_number(UI_RET, 0) != 0;
}

/* ---------------------------------------------------------------- where a movie is on the screen (0..1 both ways) */
typedef struct { uint32_t root; int board; double h[9]; float cx, cy; } ui_map;
static int map_flat(uint32_t wrapper, ui_map *m)
{
    memset(m, 0, sizeof *m); m->root = movie_root(wrapper); return m->root != 0;
}
static int map_point(const ui_map *m, float nx, float ny, double *x, double *y)
{
    uint32_t r = m->root;
    float left = 0, top = 0, w = (float)(int)rd(r + 56), h = (float)(int)rd(r + 60);
    extern float ss_view_wider(void);
    double px, py;
    if (m->board) {
        double d = m->h[6] * nx + m->h[7] * ny + m->h[8];
        if (fabs(d) < 1e-12) return 0;
        px = (m->h[0] * nx + m->h[1] * ny + m->h[2]) / d * (int)rd(r + 72); /* the board shows the viewport */
        py = (m->h[3] * nx + m->h[4] * ny + m->h[5]) / d * (int)rd(r + 76);
    } else {
        left = (float)(int)rd(r + 64); top = (float)(int)rd(r + 68);
        /* ss_flash_frame; what ends at the edge of the stage goes on to the edge of the screen, for a finger too. */
        px = fminf(fmaxf((nx - .5f) * ss_view_wider() + .5f, .002f), .998f) * w - left; py = ny * h - top;
    }
    *x = px * rf(r + 112) + rf(r + 120); *y = py * rf(r + 116) + rf(r + 124);
    return isfinite(*x) && isfinite(*y);
}
/* World point -> screen; the model's view (+80) carries the view-projection at +408, as 0045A7D0 uses it. */
static int project(uint32_t view, const float p[3], float out[2])
{
    const float *m = (const float *)GPTR(view + 408);
    float w = p[0] * m[3] + p[1] * m[7] + p[2] * m[11] + m[15];
    if (!(w > 1e-3f)) return 0;
    out[0] = (p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + m[12]) / w * 0.5f + 0.5f;
    out[1] = 0.5f - (p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + m[13]) / w * 0.5f;
    return isfinite(out[0]) && isfinite(out[1]);
}
static int model_view(uint32_t model, uint32_t *view)
{
    *view = rd(model + 80);
    return *view && void_vm_readable(*view + 408, 64);
}
typedef struct { float x0, y0, x1, y1, cx, cy; } ui_rect;
static int model_rect(uint32_t model, ui_rect *r)
{
    uint32_t view; float box[2][3], q[2];
    if (!void_vm_readable(model, 208) || !model_view(model, &view)) return 0;
    for (int i = 0; i < 3; ++i) { box[0][i] = MEMF(model + 84 + 4 * i); box[1][i] = MEMF(model + 100 + 4 * i); }
    if (box[0][0] == box[1][0] && box[0][1] == box[1][1]) return 0;
    *r = (ui_rect){9, 9, -9, -9, 0, 0};
    for (int i = 0; i < 8; ++i) {
        float p[3] = {box[i & 1][0], box[i >> 1 & 1][1], box[i >> 2][2]};
        if (!project(view, p, q)) return 0;
        r->x0 = fminf(r->x0, q[0]); r->x1 = fmaxf(r->x1, q[0]); r->y0 = fminf(r->y0, q[1]); r->y1 = fmaxf(r->y1, q[1]);
    }
    r->cx = (r->x0 + r->x1) / 2; r->cy = (r->y0 + r->y1) / 2;
    return 1;
}
/* Unit square corners 00 10 11 01 -> screen quad, inverted: screen -> (u, v). */
static int homography(const float q[4][2], double out[9])
{
    double x0 = q[0][0], y0 = q[0][1], x1 = q[1][0], y1 = q[1][1], x2 = q[2][0], y2 = q[2][1], x3 = q[3][0], y3 = q[3][1];
    double dx1 = x1 - x2, dx2 = x3 - x2, sx = x0 - x1 + x2 - x3, dy1 = y1 - y2, dy2 = y3 - y2, sy = y0 - y1 + y2 - y3;
    double det = dx1 * dy2 - dx2 * dy1;
    if (fabs(det) < 1e-12) return 0;
    double g = (sx * dy2 - dx2 * sy) / det, h = (dx1 * sy - sx * dy1) / det;
    double m[9] = {x1 - x0 + g * x1, x3 - x0 + h * x3, x0, y1 - y0 + g * y1, y3 - y0 + h * y3, y0, g, h, 1};
    out[0] = m[4] * m[8] - m[5] * m[7]; out[1] = m[2] * m[7] - m[1] * m[8]; out[2] = m[1] * m[5] - m[2] * m[4];
    out[3] = m[5] * m[6] - m[3] * m[8]; out[4] = m[0] * m[8] - m[2] * m[6]; out[5] = m[2] * m[3] - m[0] * m[5];
    out[6] = m[3] * m[7] - m[4] * m[6]; out[7] = m[1] * m[6] - m[0] * m[7]; out[8] = m[0] * m[4] - m[1] * m[3];
    return 1;
}
/* The flat board of a model that shows a movie: the largest flat mesh; corners sorted as they appear on the screen. */
static int map_board(uint32_t model, uint32_t wrapper, ui_map *m)
{
    uint32_t view, count = rd(model + 128), list = rd(model + 132);
    memset(m, 0, sizeof *m); m->board = 1; m->root = movie_root(wrapper);
    if (!m->root || !model_view(model, &view) || !count || count > 32) return 0;
    float best = 0, quad[4][2];
    for (uint32_t k = 0; k < count; ++k) {
        uint32_t mesh = rd(list + 4 * k), local;
        if (!mesh || rd(mesh) != 0xC50350u) continue;
        local = void_call_guest_this(MEM32(0xC50350u + 36), mesh, 0, NULL); /* local bounds: min xyz_, max xyz_ */
        if (!local || !void_vm_readable(local, 28)) continue;
        float lo[3], hi[3], size[3]; int thin = 0;
        for (int i = 0; i < 3; ++i) { lo[i] = MEMF(local + 4 * i); hi[i] = MEMF(local + 16 + 4 * i); size[i] = hi[i] - lo[i]; }
        for (int i = 1; i < 3; ++i) if (size[i] < size[thin]) thin = i;
        int a = thin == 0 ? 2 : 0, b = thin == 1 ? 2 : 1; /* a: across, b: up */
        float area = size[a] * size[b], c[4][2]; int ok = 1;
        if (!(area > best)) continue;
        for (int i = 0; i < 4 && ok; ++i) {
            float l[3], w[3]; l[thin] = (lo[thin] + hi[thin]) / 2;
            l[a] = i == 1 || i == 2 ? hi[a] : lo[a]; l[b] = i >= 2 ? hi[b] : lo[b];
            for (int j = 0; j < 3; ++j) w[j] = l[0] * MEMF(mesh + 12 + 4 * j) + l[1] * MEMF(mesh + 28 + 4 * j) + l[2] * MEMF(mesh + 44 + 4 * j) + MEMF(mesh + 60 + 4 * j);
            ok = project(view, w, c[i]);
        }
        if (!ok) continue;
        best = area;
        int left = c[0][0] + c[3][0] < c[1][0] + c[2][0], up = c[0][1] + c[1][1] < c[2][1] + c[3][1]; /* is lo[a] left, lo[b] on top */
        int tl = up ? (left ? 0 : 1) : (left ? 3 : 2), tr = up ? (left ? 1 : 0) : (left ? 2 : 3);
        int bl = up ? (left ? 3 : 2) : (left ? 0 : 1), br = up ? (left ? 2 : 3) : (left ? 1 : 0);
        memcpy(quad[0], c[tl], 8); memcpy(quad[1], c[tr], 8); memcpy(quad[2], c[br], 8); memcpy(quad[3], c[bl], 8);
    }
    if (best <= 0) return 0;
    m->cx = (quad[0][0] + quad[1][0] + quad[2][0] + quad[3][0]) / 4; m->cy = (quad[0][1] + quad[1][1] + quad[2][1] + quad[3][1]) / 4;
    if (ui_debug > 0) void_log("[ui] board %08X quad %.3f,%.3f %.3f,%.3f %.3f,%.3f %.3f,%.3f", model, quad[0][0], quad[0][1],
        quad[1][0], quad[1][1], quad[2][0], quad[2][1], quad[3][0], quad[3][1]);
    return homography(quad, m->h);
}
/* Movie boards of the open 3D screen (models +0x14/+0x18, without the widgets of a dynamic menu). */
static int screen_boards(uint32_t screen, ui_map *out, int max)
{
    int n = 0; uint32_t count = rd(screen + 0x14), list = rd(screen + 0x18);
    if (count > 64) return 0;
    for (uint32_t i = 0; i < count && n < max; ++i) {
        uint32_t model = rd(list + 4 * i), swaps = rd(model + 180), array = rd(model + 184);
        if (!model || rd(model) != 0xBABAACu || swaps > 16) continue;
        for (uint32_t k = 0; k < swaps && n < max; ++k) {
            uint32_t wrapper = rd(rd(rd(array + 4 * k) + 292) + 12);
            if (wrapper && map_board(model, wrapper, &out[n])) ++n;
        }
    }
    return n;
}

/* ---------------------------------------------------------------- picking */
/* 0 = the finger is on the clip, 1.. = that many rings away (3 rings up to `mm`), -1 = not near */
static int clip_ring(const ui_map *m, const char *clip, float nx, float ny, float mm)
{
    static const float dir[8][2] = {{0,1},{0,-1},{1,0},{-1,0},{.7f,.7f},{-.7f,.7f},{.7f,-.7f},{-.7f,-.7f}};
    double x, y;
    if (map_point(m, nx, ny, &x, &y) && clip_hit(m->root, clip, x, y)) return 0;
    for (int ring = 1; ring <= 3; ++ring) for (int d = 0; d < 8; ++d)
        if (map_point(m, nx + dir[d][0] * mm * (float)ring / 3 / ui_mm_w, ny + dir[d][1] * mm * (float)ring / 3 / ui_mm_h, &x, &y) &&
            clip_hit(m->root, clip, x, y)) return ring;
    return -1;
}
static uint32_t layer_wrapper(uint32_t layer) { return rd(layer + 0x68); }
static uint32_t prompt_layer(void) { return rd(rd(rd(P_LAYERS) + 8)); }

/* Labelled buttons at the bottom. The bar fades its unused buttons to alpha 0. Returns the button, or 0; *visible = mask. */
static uint32_t pick_prompt(float nx, float ny, uint32_t *visible)
{
    static const struct { const char *name; uint32_t bit; } b[5] = {{"buttonA_mc", UI_A}, {"buttonB_mc", UI_B}, {"buttonX_mc", UI_X},
        {"buttonY_mc", UI_Y}, {"buttonSTART_mc", UI_START}};
    static const char *bars[2] = {"main.bar_mc", "main.barskew_mc"};
    ui_map m; uint32_t best = 0; int best_ring = 9;
    *visible = 0;
    uint32_t layer = prompt_layer();
    if (!layer || !map_flat(layer_wrapper(layer), &m)) return 0;
    for (int s = 0; s < 2; ++s) for (int i = 0; i < 5; ++i) {
        char path[96]; snprintf(path, sizeof path, "%s.%s", bars[s], b[i].name);
        char alpha[112]; snprintf(alpha, sizeof alpha, "%s._alpha", path);
        if (gfx_number(m.root, alpha, 0) < 20) continue;
        snprintf(alpha, sizeof alpha, "%s._visible", bars[s]);
        if (gfx_number(m.root, alpha, 1) == 0) continue;
        *visible |= b[i].bit;
        int ring = clip_ring(&m, path, nx, ny, 5);
        /* nothing else lies beside the buttons in their own line: up to 13 mm more to the left or right */
        for (int side = 1; ring < 0 && ny > .86f && side <= 4; ++side) {
            float dx = (float)side * 3.3f / ui_mm_w;
            if (clip_ring(&m, path, nx - dx, ny, 5) >= 0 || clip_ring(&m, path, nx + dx, ny, 5) >= 0) ring = 3 + side;
        }
        if (ring >= 0 && ring < best_ring) { best_ring = ring; best = b[i].bit; }
    }
    return best;
}

/* ---------------------------------------------------------------- dynamic menus (carousel, grid) */
static uint32_t menu_last(uint32_t m) { uint32_t n = rd(m + 96); return n ? rd(rd(m + 100) + 4 * (n - 1)) : rd(m + 88); }
static uint32_t menu_neighbour(uint32_t m, uint32_t dir, uint32_t id)
{
    uint32_t behaviour = rd(m + 132), args[3] = {dir, id, rd(m + 124)};
    if (!behaviour || !rd(behaviour)) return id;
    return void_call_guest_this(MEM32(MEM32(behaviour) + 16), behaviour, 3, args);
}
/* First button of the shortest way from the focused item to `target`; 0 = there, or no way. */
static uint32_t menu_route(uint32_t m, uint32_t target)
{
    static const uint32_t key[4] = {UI_LEFT, UI_RIGHT, UI_UP, UI_DOWN};
    uint32_t from = menu_last(m), list[64], n = 0; uint8_t first[64] = {0}; uint8_t seen[64] = {0};
    if (from == target || from >= 64 || target >= 64) return 0;
    list[n++] = from; seen[from] = 1;
    for (uint32_t i = 0; i < n; ++i) for (uint32_t d = 0; d < 4; ++d) {
        uint32_t next = menu_neighbour(m, d, list[i]);
        if (next >= 64 || seen[next]) continue;
        seen[next] = 1; first[next] = i ? first[list[i]] : (uint8_t)d;
        if (next == target) return key[first[next]];
        list[n++] = next;
    }
    return 0;
}
static int menu_pick(uint32_t m, float nx, float ny, uint32_t *id, float *pitch)
{
    uint32_t count = rd(m + 208), ids = rd(m + 212), widgets = rd(m + 120), cur = menu_last(m); int found = 0;
    float best = 1e9f, near = 9;
    if (count > 64) return 0;
    ui_rect focus = {0}; int have_focus = 0;
    for (uint32_t i = 0; i < count; ++i) {
        ui_rect r; uint32_t it = rd(ids + 4 * i), model = rd(rd(widgets + 4 * i));
        if (!model || !model_rect(model, &r)) continue;
        if (it == cur) { focus = r; have_focus = 1; }
        if (ui_debug > 0) void_log("[ui] widget %u id %u rect %.3f %.3f %.3f %.3f", i, it, r.x0, r.y0, r.x1, r.y1);
        float dx = fmaxf(fmaxf(r.x0 - nx, nx - r.x1), 0) * ui_mm_w, dy = fmaxf(fmaxf(r.y0 - ny, ny - r.y1), 0) * ui_mm_h;
        float gap = sqrtf(dx * dx + dy * dy); /* mm outside of the widget */
        if (gap > 5) continue;
        float score = gap * 10 + fabsf((float)it - (float)cur) * .5f + fabsf(nx - r.cx) + fabsf(ny - r.cy);
        if (score < best) { best = score; *id = it; found = 1; }
    }
    if (pitch && have_focus) {
        for (uint32_t i = 0; i < count; ++i) {
            ui_rect r; uint32_t model = rd(rd(widgets + 4 * i));
            if (rd(ids + 4 * i) != cur && model && model_rect(model, &r)) {
                float d = fabsf(r.cx - focus.cx);
                if (d > .03f && d < near) near = d;
            }
        }
        *pitch = near < 9 ? fminf(fmaxf(near, .08f), .35f) : .18f;
    }
    return found;
}

/* ---------------------------------------------------------------- rows of a movie */
typedef struct {
    uint32_t vt; const char *clip; uint8_t first, count; uint16_t index; int8_t base; uint16_t prev, next, accept; uint8_t scrub;
} ui_rows;
static const ui_rows rows3d[] = {
    {V_POPUP3D,  "mc_overlayMain.mc_option%u.mc_menuBar", 1, 5, 316, 0, UI_UP, UI_DOWN, UI_A, 1},
    {V_PROFILES, "mc_leaderBoard.mc_leaderBoard%u", 1, 8, 336, 0, UI_UP, UI_DOWN, UI_A, 0},
    {V_FRIENDS,  "mc_leaderBoard.mc_leaderBoard%u", 1, 8, 336, 0, UI_UP, UI_DOWN, UI_A, 0},
    {V_INVITES,  "mc_leaderBoard.mc_leaderBoard%u", 1, 8, 336, 0, UI_UP, UI_DOWN, UI_A, 0},
    {V_LEADER,   "mc_leaderBoard.mc_leaderBoard%u", 1, 8, 28340, 0, UI_UP, UI_DOWN, 0, 0},
    {V_LOBBY,    "mc_Controller.mc_Lobby.mc_pos%u", 1, 8, 536, 1, UI_UP, UI_DOWN, 0, 1},
    {V_CONTROLS, "CC.Billboard%u", 1, 8, 380, 1, UI_UP, UI_DOWN, UI_A, 0},
};
static const ui_rows rows2d[] = {
    {L_PAUSE, "mc_Main.mc_optionsAll.mc_option%u.mc_resume", 0, 4, 116, 0, UI_UP, UI_DOWN, UI_A, 1},
    {L_SEASON_EVENT, "billboard%u.mc_darkOverlay", 1, 6, 568, 0, UI_LEFT, UI_RIGHT, UI_A, 0},
};
/* Options: list at the left. Clip -> page (field +416). */
static const char *option_clips[8] = {"mc_resolutionOptions", "mc_qualityOptions", "mc_vsyncOption", "mc_videoOptions", "mc_splitScreenAnim",
    "mc_audioTitle", "mc_audioMusicTitle", "mc_vibrationTitle"};
static const uint32_t dynamic_menus[][3] = { /* class, field with the menu, accept button */
    {V_MAIN, 320, UI_A}, {V_MORE, 308, UI_A}, {V_ONLINE, 316, UI_A}, {V_STATS, 316, 0}, {V_LEADER, 308, 0}, {V_DECALS, 312, 0},
    {V_CONTROLS, 404, 0}, {V_EVENT, 396, UI_A}, {V_EPISODE, 320, UI_A}};
static uint32_t screen_menu(uint32_t screen, uint32_t *accept)
{
    uint32_t vt = rd(screen), menu = 0;
    if (vt == V_QUICK) { menu = rd(screen + (rd(screen + 576) ? 320 : 432)); *accept = UI_A; }
    else if (vt == V_EVENT && MEM8(screen + 472)) return 0; /* its time trial box is open */
    else for (unsigned i = 0; i < sizeof dynamic_menus / sizeof *dynamic_menus; ++i)
        if (dynamic_menus[i][0] == vt) { menu = rd(screen + dynamic_menus[i][1]); *accept = dynamic_menus[i][2]; }
    return menu && rd(menu) == 0xBABBD4u ? menu : 0;
}

/* ---------------------------------------------------------------- the engine */
/* What a finger is on. */
enum { H_NONE, H_KEY, H_MENU, H_ROW, H_OPTION, H_SLIDER, H_SWATCH, H_TEXT, H_SKIP, H_CAR, H_UNBIND, H_NEXT_MENU, H_PAGE };
typedef struct { int kind; uint32_t key; int target, part; const ui_rows *row; ui_map map; } ui_hit;
/* A focus move in progress: buttons until the index is there, then accept. */
static struct { int active; uint32_t owner, menu, index; int target, wrap, last, still, prev, next; uint32_t accept; int is_float; } goal;
static struct { uint32_t screen, menu, target; int frames; } next_pick; /* the tapped track, once its menu has the input */
static int steps_x, steps_y;                 /* button presses that a swipe still owes */
static uint32_t step_owner, step_keys[4];    /* left right up down of the swipe */
static struct {
    int down, moved, axis, scrub; float x0, y0, x, y, ax, ay, vx, vy; uint32_t ms; float unit_x, unit_y; int single, done_x, done_y; ui_hit hit;
} finger;

/* "Press a button" of the controls screen waits for a real key; without a keyboard only the port can leave it. */
static uint32_t key_capture(void)
{
    uint32_t screen = rd(rd(rd(P_FRONTEND) + 0xC) + 148);
    return screen && rd(screen) == V_CONTROLS && MEM8(screen + 384) ? screen : 0;
}
/* A film between two screens ("Coming up" of an episode); 007768F0 plays it and ends it on a button after its first second. */
static int film_on(void) { uint32_t screens = rd(P_FRONTEND); return screens && MEM8(screens + 0x4C + 24); }
/* The drive through the scene before the start (35 s at the beginning of the campaign, about 3 s elsewhere): the logic counts down
 * in cGameStateRaceGridCountDown (state 5) while the camera of each player follows a sequence. The PC game has no way to skip it.
 * Returns the seconds left, 0 = none; with `leave` the clock and the cameras go on to its last `leave` seconds together. */
static float start_film(float leave)
{
    uint32_t world = rd(0xD5A1C8u), logic = world ? rd(world + 0xE4) : 0, state, cameras = world ? rd(world + 0x2C) : 0;
    if (!logic || !cameras || rd(logic) != 0xBA9A8Cu || rd(logic + 16) != 5 || rd(cameras) != 0xC59B04u) return 0;
    uint32_t kind = rd(rd(world + 0x14)); /* 6, 7 = network game: all players start together */
    if (kind == 6 || kind == 7 || void_net_session_active()) return 0;
    uint32_t hud = rd(0xD5A170u), paused = hud ? rd(hud + 8) : 0;
    if (paused == 2 || paused == 3) return 0;
    state = rd(logic + 0x24 + 5 * 4);
    if (!state || rd(state) != 0xBAA0C4u || MEM8(state + 8)) return 0; /* +8: the clock is not set yet */
    float left = MEMF(state + 12); uint32_t found = 0;
    for (uint32_t i = 0; i < 2; ++i) {
        uint32_t player = cameras + 996 + 0x660 * i, mode = rd(player + 60);
        if (!mode || mode != rd(player + 84) || rd(mode) != 0xC5ED24u || !rd(mode + 96)) continue;
        found = 1;
        if (leave > 0 && left > leave) MEMF(mode + 88) = fmaxf(MEMF(mode + 88), MEMF(rd(mode + 96)) - leave);
    }
    if (!found || !(left > 0)) return 0;
    if (leave > 0 && left > leave) { MEMF(state + 12) = leave; void_log("[ui] start sequence skipped, %.1f s of it", left - leave); }
    return left;
}
static void receiver(uint32_t *layer, uint32_t *screen)
{
    uint32_t fe = rd(P_FRONTEND), ctx = rd(P_LAYERS), popup = MEM32(P_POPUP);
    *layer = *screen = 0;
    if (!ctx) return;
    if (popup != 0xFFFFFFFFu) { *layer = popup < 256 ? rd(rd(ctx + 8) + 4 * popup) : 0; return; }
    uint32_t mode = fe ? rd(fe + 0x14) : 1, index = MEM32(ctx + 0x54);
    if (mode == 0) { uint32_t node = rd(fe + 0xC); *screen = node ? rd(node + 148) : 0; if (*screen) return; }
    if (index < 18) *layer = rd(ctx + 0xC + 4 * index);
}
static void goal_index(uint32_t owner, uint32_t index, int target, int wrap, uint32_t prev, uint32_t next, uint32_t accept)
{
    memset(&goal, 0, sizeof goal); goal.active = 1; goal.owner = owner; goal.index = index; goal.target = target; goal.wrap = wrap;
    goal.prev = (int)prev; goal.next = (int)next; goal.accept = accept; goal.last = -999;
}
static void goal_menu(uint32_t owner, uint32_t menu, uint32_t target, uint32_t accept)
{
    memset(&goal, 0, sizeof goal); goal.active = 1; goal.owner = owner; goal.menu = menu; goal.target = (int)target; goal.accept = accept; goal.last = -999;
}
/* One frame of a goal: at most one button. */
static uint32_t goal_step(void)
{
    if (!goal.active) return 0;
    int cur = goal.menu ? (int)menu_last(goal.menu) : goal.is_float ? (int)lrintf(rf(goal.index) * 20) : (int)rd(goal.index);
    if (goal.wrap && !goal.is_float && goal.wrap < 0) cur %= -goal.wrap;
    if (cur == goal.target) { goal.active = 0; return goal.accept; }
    if (cur == goal.last) {
        if (++goal.still > (goal.accept == UI_A && !goal.menu ? 12 : 45)) { /* rows answer at once; cars, colours and carousels move first */ goal.active = 0; void_log("[ui] focus stays at %d, wanted %d", cur, goal.target); return 0; }
        if (goal.still % 3) return 0;
    } else { goal.last = cur; goal.still = 0; }
    if (goal.menu) return menu_route(goal.menu, (uint32_t)goal.target);
    if (goal.wrap > 0) { /* cyclic list: the shorter way */
        int up = (goal.target - cur + goal.wrap) % goal.wrap;
        return (uint32_t)(goal.prev == 0 || up * 2 <= goal.wrap ? goal.next : goal.prev);
    }
    return (uint32_t)(goal.target > cur ? goal.next : goal.prev);
}

static int options_boards(uint32_t screen, ui_map *poster, ui_map *billboard)
{
    ui_map m[4]; int n = screen_boards(screen, m, 4), found = 0;
    for (int i = 0; i < n; ++i) {
        if (gfx_number(m[i].root, "mc_optionsMain._visible", -1) >= 0) { *billboard = m[i]; found |= 2; }
        else if (gfx_number(m[i].root, "mc_videoOptions._visible", -1) >= 0) { *poster = m[i]; found |= 1; }
    }
    return found;
}
#define SLIDER_X0 288.65 /* mc_Slider + the marker's zero: value 0 and 100 on the 1024 wide board */
#define SLIDER_X1 636.65
static float slider_value(const ui_map *m, float nx, float ny)
{
    double x, y;
    if (!map_point(m, nx, ny, &x, &y)) return -1;
    return (float)fmin(fmax((x - SLIDER_X0) / (SLIDER_X1 - SLIDER_X0), 0), 1);
}
#include "ss_ui_settings.inc"
#include "ss_ui_pause.inc"
static int swatch_at(uint32_t screen, float nx, float ny, float mm, ui_map *m)
{
    int best = -1, ring_best = 9; uint32_t count = rd(screen + 420);
    if (!map_flat(rd(screen + 428), m) || count < 2 || count > 12) return -1;
    for (uint32_t i = 0; i < count; ++i) {
        char clip[64]; snprintf(clip, sizeof clip, "blackholder.swatch%u.theSwatch", i);
        int ring = clip_ring(m, clip, nx, ny, mm);
        if (ring >= 0 && ring < ring_best) { ring_best = ring; best = (int)i; }
    }
    return best;
}
static int rows_at(const ui_rows *r, const ui_map *m, float nx, float ny, float mm)
{
    int best = -1, ring_best = 9;
    for (unsigned i = r->first; i < (unsigned)r->first + r->count; ++i) {
        char clip[96]; snprintf(clip, sizeof clip, r->clip, i);
        int ring = clip_ring(m, clip, nx, ny, mm);
        if (ring >= 0 && ring < ring_best) { ring_best = ring; best = (int)(i - r->first); }
    }
    return best;
}
static int row_target(const ui_rows *r, uint32_t owner, int row)
{
    int target = row + r->base;
    if (r->vt == L_PAUSE) { /* +124: the line of each of the four options, -1 = not offered in this race */
        for (uint32_t i = 0; i < 4; ++i) if ((int)rd(owner + 124 + 4 * i) == row) return (int)i;
        return -1;
    }
    if (r->vt == V_CONTROLS && (int)rd(owner + r->index) > 8) target += 8; /* second page */
    if (r->vt == V_POPUP3D && (row >= (int)rd(owner + 320) || !MEM8(owner + 333 + (uint32_t)row))) return -1; /* greyed */
    return target;
}

static ui_hit pick(float nx, float ny, uint32_t layer, uint32_t screen)
{
    ui_hit h = {0}; uint32_t visible = 0, key = pick_prompt(nx, ny, &visible);
    uint32_t vt = layer ? rd(layer) : rd(screen);
    int popup = MEM32(P_POPUP) != 0xFFFFFFFFu;
    if (film_on()) { h.kind = H_SKIP; h.key = UI_A; return h; }
    if (atomic_load(&ui_start_film)) { h.kind = H_SKIP; return h; }
    if (!popup && (vt == V_TITLE || vt == L_PRESS_START)) { h.kind = H_SKIP; h.key = UI_A | UI_START; return h; }
    if (key_capture()) { h.kind = H_UNBIND; return h; }
    if (key) { h.kind = H_KEY; h.key = key; return h; }
    if (!popup && screen && rd(screen + 144) == 2) {
        uint32_t accept = 0, menu = screen_menu(screen, &accept), id = 0;
        ui_map m[6];
        if (vt == V_OPTIONS) {
            if (pg_active(screen)) { h.part = pg_pick(screen, nx, ny, &h.map, &h.target); h.kind = h.part ? H_PAGE : H_NONE; return h; }
            ui_map poster, board; int have = options_boards(screen, &poster, &board), ring_best = 9;
            if (have & 1) for (int i = 0; i < 8; ++i) {
                if (i == 7 && !MEM8(screen + 508)) continue;
                int ring = clip_ring(&poster, i == PG_ENTRY && pg.made ? "ssRow7" : option_clips[i], nx, ny, 3);
                if (ring >= 0 && ring < ring_best) { ring_best = ring; h.kind = H_OPTION; h.target = i; }
            }
            if (h.kind) return h;
            if (have & 2) {
                int page = (int)rd(screen + 416);
                if (pg_screen(screen) && pg_taken(page) >= 0) { h.part = pg_pick(screen, nx, ny, &h.map, &h.target); h.kind = h.part ? H_PAGE : H_NONE; return h; }
                if (page == PG_ENTRY && pg.made) { if (map_point(&board, nx, ny, &(double){0}, &(double){0})) { h.kind = H_KEY; h.key = UI_A; } return h; }
                static const char *off[8] = {0,0,"MC_offVSyncOption",0,"mc_horizOpt",0,0,"MC_offOption"};
                static const char *on[8] = {0,0,"mc_onVSyncOption",0,"mc_vertOpt",0,0,"mc_onOption"}; double x, y; char clip[96];
                if ((page == 3 || page == 5 || page == 6) && clip_ring(&board, "mc_optionsMain.mc_Slider", nx, ny, 6) >= 0) { h.kind = H_SLIDER; h.map = board; return h; }
                if (page >= 0 && page < 8 && off[page]) {
                    snprintf(clip, sizeof clip, "mc_optionsMain.%s", off[page]); int a = clip_ring(&board, clip, nx, ny, 4);
                    snprintf(clip, sizeof clip, "mc_optionsMain.%s", on[page]); int b = clip_ring(&board, clip, nx, ny, 4);
                    if (a >= 0 || b >= 0) { h.kind = H_KEY; h.key = b < 0 || (a >= 0 && a <= b) ? UI_LEFT : UI_RIGHT; return h; }
                }
                if ((page == 0 || page == 1) && map_point(&board, nx, ny, &x, &y) && x > 0 && x < 1024 && y > 150 && y < 512) { h.kind = H_KEY; h.key = x < 512 ? UI_LEFT : UI_RIGHT; return h; }
            }
            return h;
        }
        for (unsigned i = 0; i < sizeof rows3d / sizeof *rows3d; ++i) if (rows3d[i].vt == vt) {
            int n = screen_boards(screen, m, 6);
            for (int k = 0; k < n; ++k) {
                int row = rows_at(&rows3d[i], &m[k], nx, ny, 3);
                if (row < 0) continue;
                h.kind = H_ROW; h.row = &rows3d[i]; h.target = row_target(&rows3d[i], screen, row); h.map = m[k]; return h;
            }
        }
        if (menu && menu_pick(menu, nx, ny, &id, NULL)) { h.kind = H_MENU; h.target = (int)id; h.key = accept; return h; }
        if (vt == V_QUICK && menu) { /* modes and tracks stand side by side: a tap on the other one */
            uint32_t other = rd(screen + (rd(screen + 576) ? 432 : 320));
            if (other && rd(other) == 0xBABBD4u && menu_pick(other, nx, ny, &id, NULL)) {
                if (rd(other + 208) > rd(menu + 208)) { h.kind = H_NEXT_MENU; h.target = (int)id; h.key = accept; } /* a track: take the mode, then it */
                else { h.kind = H_KEY; h.key = UI_B; } /* back to the modes */
                return h;
            }
        }
        if (vt == V_VEHICLE) {
            int s = swatch_at(screen, nx, ny, 5, &h.map);
            if (s >= 0) { h.kind = H_SWATCH; h.target = s; return h; }
            if (nx < .22f || nx > .78f) { h.kind = H_CAR; h.key = nx < .5f ? UI_LEFT : UI_RIGHT; return h; }
            return h;
        }
        return h;
    }
    if (!popup && layer) {
        ui_map m;
        if (vt == L_SEARCH || vt == L_PROFILE_NAME || vt == L_ONLINE_NAME) { h.kind = ny < .8f ? H_TEXT : H_NONE; h.target = vt == L_ONLINE_NAME && ny > .485f; return h; }
        for (unsigned i = 0; i < sizeof rows2d / sizeof *rows2d; ++i) if (rows2d[i].vt == vt && map_flat(layer_wrapper(layer), &m)) {
            if (vt == L_SEASON_EVENT && (MEM8(layer + 572) || MEM8(layer + 589))) break; /* a box over the billboards */
            if (vt == L_PAUSE && pp.root && pg_count) {
                h.part = pp_pick(layer, nx, ny, &h.map, &h.target);
                if (h.part) { h.kind = H_PAGE; return h; }
                if (pg.page) return h;
            }
            int row = rows_at(&rows2d[i], &m, nx, ny, 3);
            if (row >= 0) { h.kind = H_ROW; h.row = &rows2d[i]; h.target = row_target(&rows2d[i], layer, row); h.map = m; }
            return h;
        }
        if (vt == L_CAR || vt == L_SEASON_EPISODE || vt == L_DECAL) {
            h.kind = H_KEY; h.key = nx < .33f ? UI_LEFT : nx > .67f ? UI_RIGHT : vt == L_DECAL && visible != UI_A ? 0 : UI_A;
            if (!h.key) h.kind = H_NONE;
            return h;
        }
    }
    /* Films, the title and boxes with one answer: anywhere. */
    if (visible && !(visible & (visible - 1))) { h.kind = H_KEY; h.key = visible; }
    else if (!visible) { h.kind = H_SKIP; h.key = UI_A | UI_START; }
    return h;
}

/* What a swipe scrolls here: the buttons for left, right, up, down and the finger travel per press (0..1 of the picture). */
static void swipe_setup(uint32_t layer, uint32_t screen)
{
    uint32_t vt = layer ? rd(layer) : rd(screen), accept = 0;
    memset(step_keys, 0, sizeof step_keys); steps_x = steps_y = 0; step_owner = layer ? layer : screen;
    finger.unit_x = .16f; finger.unit_y = .09f; finger.scrub = 0;
    if (MEM32(P_POPUP) != 0xFFFFFFFFu) return;
    if (screen) {
        uint32_t menu = screen_menu(screen, &accept), id;
        if (menu) {
            step_keys[0] = UI_LEFT; step_keys[1] = UI_RIGHT;
            menu_pick(menu, finger.x0, finger.y0, &id, &finger.unit_x);
            if (vt == V_EPISODE) { finger.unit_x = .28f; finger.single = 1; }
            if (menu_neighbour(menu, 2, menu_last(menu)) != menu_last(menu) || menu_neighbour(menu, 3, menu_last(menu)) != menu_last(menu)) {
                step_keys[2] = UI_UP; step_keys[3] = UI_DOWN; finger.unit_y = .22f;
            }
        }
        for (unsigned i = 0; i < sizeof rows3d / sizeof *rows3d; ++i) if (rows3d[i].vt == vt) { step_keys[2] = UI_UP; step_keys[3] = UI_DOWN; finger.scrub = rows3d[i].scrub; }
        if (vt == V_OPTIONS) { step_keys[0] = step_keys[2] = UI_UP; step_keys[1] = step_keys[3] = UI_DOWN; finger.unit_x = .25f; finger.unit_y = .0525f; finger.scrub = !pg_active(screen) || pg.n <= PG_ROWS; }
        if (vt == V_VEHICLE) { step_keys[0] = UI_LEFT; step_keys[1] = UI_RIGHT; finger.unit_x = .28f; finger.single = 1; }
    } else if (layer) {
        if (vt == L_PAUSE) { step_keys[2] = UI_UP; step_keys[3] = UI_DOWN; finger.scrub = !pg.page || pg.n <= PG_ROWS; finger.unit_y = pg.page ? .065f : .09f; }
        if (vt == L_SEASON_EVENT) { step_keys[0] = UI_LEFT; step_keys[1] = UI_RIGHT; finger.unit_x = .13f; }
        if (vt == L_CAR || vt == L_SEASON_EPISODE || vt == L_DECAL) { step_keys[0] = UI_LEFT; step_keys[1] = UI_RIGHT; finger.unit_x = .28f; finger.single = 1; }
    }
}
static int drags(const ui_hit *h) { return h->kind == H_SLIDER || h->kind == H_SWATCH || (h->kind == H_PAGE && h->part == PT_SLIDER); }
static void drag_value(uint32_t screen)
{
    if (finger.hit.kind == H_PAGE) pg_slide(&finger.hit.map, finger.x, finger.y);
    else if (finger.hit.kind == H_SLIDER && screen && rd(screen) == V_OPTIONS) {
        static const uint16_t field[8] = {0, 0, 0, 424, 0, 432, 436, 0}; uint32_t page = rd(screen + 416);
        float v = slider_value(&finger.hit.map, finger.x, finger.y);
        if (page > 7 || !field[page] || v < 0) return;
        if (page == 3) v = .05f + v * .95f;
        goal_index(screen, screen + field[page], (int)lrintf(v * 20), 0, UI_LEFT, UI_RIGHT, 0); goal.is_float = 1;
    } else if (finger.hit.kind == H_SWATCH && screen && rd(screen) == V_VEHICLE) {
        ui_map m; int s = swatch_at(screen, finger.x, finger.y, 9, &m);
        if (s >= 0 && (!goal.active || goal.target != s)) goal_index(screen, screen + 416, s, (int)rd(screen + 420), 0, UI_Y, 0);
    }
}
static void leave_capture(void)
{
    uint32_t screen = key_capture(), off = 0;
    if (screen) void_call_guest_this(0x0044E160u, screen, 1, &off);
}
static void activate(const ui_hit *h, uint32_t layer, uint32_t screen, uint32_t *press)
{
    static const char *names[] = {"nothing", "button", "item", "row", "section", "slider", "colour", "text field", "skip", "car", "key capture", "item of the next menu", "page"};
    uint32_t owner = layer ? layer : screen;
    void_log("[ui] tap %.3f %.3f on %s key=%03X target=%d (layer %08X screen %08X class %08X)", finger.x, finger.y, names[h->kind],
        h->key, h->target, layer, screen, rd(owner));
    switch (h->kind) {
    case H_KEY: *press |= h->key; break;
    case H_SKIP:
        *press |= h->key;
        if (film_on()) film_skip = 1;
        start_film(START_REST);
        if (atomic_load(&ui_live) && (rd(owner) == V_TITLE || rd(owner) == L_PRESS_START)) void_input_pad_buttons(0x40000000u | 13u << 16, 1); /* the title reads the key itself */
        break;
    case H_MENU: { uint32_t accept = 0, menu = screen_menu(screen, &accept); if (menu) goal_menu(screen, menu, (uint32_t)h->target, accept); break; }
    case H_ROW:
        if (h->target >= 0 && h->row->vt == L_PAUSE && pp.sel >= 0) pp_focus(layer, pp_line(layer, h->target));
        if (h->target >= 0) goal_index(owner, owner + h->row->index, h->target, h->row->vt == L_SEASON_EVENT ? -6 : 0, h->row->prev, h->row->next, h->row->accept); break;
    case H_OPTION:
        pg_list_focus(screen, h->target); pg_draw_list(screen);
        if (h->target == PG_ENTRY) *press |= UI_A;
        break;
    case H_PAGE: if (h->part == PT_SLIDER) pg_slide(&h->map, finger.x, finger.y); else if (h->part == PT_ENTRY) { pp_focus(layer, pp_lines(layer) + h->target); *press |= UI_A; } else pg_tap(h->part, h->target); break;
    case H_CAR: *press |= h->key; break;
    case H_SLIDER: case H_SWATCH: drag_value(screen); break;
    case H_TEXT: text_row = h->target; atomic_store(&ui_keyboard, ((atomic_load(&ui_keyboard) >> 1) + 1) << 1 | text_row); break;
    case H_UNBIND: leave_capture(); break;
    case H_NEXT_MENU: *press |= h->key; next_pick.screen = screen; next_pick.menu = screen_menu(screen, &(uint32_t){0}); next_pick.target = (uint32_t)h->target; next_pick.frames = 90; break;
    }
}
static void scrub(uint32_t layer, uint32_t screen)
{
    ui_hit h = pick(finger.x, finger.y, layer, screen);
    uint32_t owner = layer ? layer : screen;
    if (h.kind == H_ROW && h.target >= 0 && h.row->vt == L_PAUSE && pp.sel >= 0) pp_focus(layer, pp_line(layer, h.target));
    if (h.kind == H_PAGE && h.part == PT_ENTRY) pp_focus(layer, pp_lines(layer) + h.target);
    else if (h.kind == H_ROW && h.target >= 0) goal_index(owner, owner + h.row->index, h.target, 0, h.row->prev, h.row->next, 0);
    else if (h.kind == H_OPTION) { pg_list_focus(screen, h.target); pg_draw_list(screen); }
    else if (h.kind == H_PAGE && h.part == PT_ROW) pg_focus(h.target);
}
static void finger_event(const ui_event *e, uint32_t layer, uint32_t screen, uint32_t *press)
{
    float dt = (float)(e->ms - finger.ms) * .001f;
    if (e->action == EV_BACK) { leave_capture(); return; }
    if (e->action == EV_DOWN) {
        memset(&finger, 0, sizeof finger);
        finger.down = 1; finger.x0 = finger.x = finger.ax = e->x; finger.y0 = finger.y = finger.ay = e->y; finger.ms = e->ms;
        steps_x = steps_y = 0; goal.active = 0;
        finger.hit = pick(e->x, e->y, layer, screen);
        return;
    }
    if (!finger.down) return;
    if (e->action == EV_CANCEL) { finger.down = 0; steps_x = steps_y = 0; return; }
    if (dt > 0 && dt < .2f) { finger.vx = finger.vx * .5f + (e->x - finger.x) / dt * .5f; finger.vy = finger.vy * .5f + (e->y - finger.y) / dt * .5f; }
    else if (dt >= .2f) finger.vx = finger.vy = 0;
    if (dt > 0) finger.ms = e->ms;
    finger.x = e->x; finger.y = e->y;
    float mx = (e->x - finger.x0) * ui_mm_w, my = (e->y - finger.y0) * ui_mm_h;
    if (!finger.moved && mx * mx + my * my > 2.5f * 2.5f) {
        finger.moved = 1; finger.axis = fabsf(mx) > fabsf(my) ? 1 : 2; finger.ax = finger.x0; finger.ay = finger.y0;
        if (!drags(&finger.hit)) swipe_setup(layer, screen);
        void_log("[ui] swipe %s from %s", finger.axis == 1 ? "across" : "up/down", finger.hit.kind == H_SLIDER ? "slider" : finger.hit.kind == H_SWATCH ? "colours" : "page");
    }
    if (finger.moved) {
        if (drags(&finger.hit)) drag_value(screen);
        else if (finger.scrub && finger.axis == 2) scrub(layer, screen);
        else {
            /* the content goes with the finger: a swipe to the left brings the next item */
            int nx = (int)((finger.ax - e->x) / finger.unit_x), ny = (int)((finger.ay - e->y) / finger.unit_y);
            if (finger.axis == 1 && nx) { steps_x += nx; finger.done_x += nx; finger.ax -= (float)nx * finger.unit_x; }
            if (finger.axis == 2 && ny) { steps_y += ny; finger.done_y += ny; finger.ay -= (float)ny * finger.unit_y; }
        }
    }
    if (e->action == EV_UP) {
        finger.down = 0;
        if (!finger.moved) activate(&finger.hit, layer, screen, press);
        else if (!drags(&finger.hit) && !(finger.scrub && finger.axis == 2)) {
            /* the rest of the way: half an item counts, a flick goes on with its speed */
            int across = finger.axis == 1; float v = across ? finger.vx : finger.vy, unit = across ? finger.unit_x : finger.unit_y;
            float rest = (across ? finger.ax - e->x : finger.ay - e->y) / unit, fly = fabsf(v) > .5f ? -v * .16f / unit : 0;
            int n = (int)lrintf(fminf(fmaxf(rest + fly, -8), 8));
            if (finger.single) { /* one swipe, one page */
                int done = across ? finger.done_x : finger.done_y;
                n = done ? 0 : (int)copysignf(rest + fly != 0, rest + fly);
            }
            if (finger.axis == 1) steps_x += n; else steps_y += n;
        }
    }
}
static uint32_t swipe_step(uint32_t owner, uint32_t screen)
{
    static int wait;
    if (!steps_x && !steps_y) { wait = 0; return 0; }
    if (owner != step_owner) { steps_x = steps_y = 0; return 0; }
    uint32_t accept, menu = screen ? screen_menu(screen, &accept) : 0;
    if (menu && rd(menu + 96) >= 3) return 0; /* its queue of moves is full */
    if (screen && rd(screen) == V_VEHICLE && !MEM8(screen + 552)) return 0; /* the last car is still coming in */
    if (wait > 0) { --wait; return 0; }
    wait = menu ? 0 : 2;
    int *s = steps_x ? &steps_x : &steps_y, forward = *s > 0; uint32_t key = step_keys[(steps_x ? 0 : 2) + forward];
    *s += forward ? -1 : 1;
    if ((key == UI_UP || key == UI_DOWN) && pg_at_end(key == UI_DOWN)) key = 0;
    if (!key) *s = 0;
    return key;
}

/* ---------------------------------------------------------------- text fields */
static const char *text_path(uint32_t layer)
{
    uint32_t vt = rd(layer);
    if (vt == L_ONLINE_NAME && text_row) return "_level0.mcSystemScreenTransition.mc_systemscreen.systemscreen2_txt.text"; /* password */
    return vt == L_SEARCH || vt == L_PROFILE_NAME || vt == L_ONLINE_NAME ? "_level0.mcSystemScreenTransition.mc_systemscreen.systemscreen_txt.text" : NULL;
}
static void text_frame(uint32_t layer, uint32_t *press)
{
    const char *path = layer ? text_path(layer) : NULL; uint32_t root = path ? movie_root(layer_wrapper(layer)) : 0;
    char now[64] = "", set[64]; int submit;
    if (root) gfx_text(root, path, now, sizeof now);
    pthread_mutex_lock(&ui_lock);
    submit = ui_text_submit; ui_text_submit = 0; memcpy(set, ui_text_out, sizeof set);
    memcpy(ui_text_now, submit ? set : now, sizeof now);
    pthread_mutex_unlock(&ui_lock);
    if (!submit || !root) return;
    gfx_set_text(root, path, set);
    void_log("[ui] text field set, %u characters, accept=%d", (unsigned)strlen(set), submit == 2);
    if (submit == 2) *press |= UI_A;
}

/* ---------------------------------------------------------------- films and title */
static int skip_films(void) { const char *s = getenv("PORT_SKIP_INTRO"); return s && !strcmp(s, "1"); }
/* 004183D0 opens the next entry of the boot list. With the option on it starts behind the last film, so none is opened. */
void ss_ui_boot_next(uint32_t list)
{
    if (!list || !skip_films()) return;
    int index = (int)MEM32(list + 572), count = (int)MEM32(list + 568), first = index;
    while (index + 1 < count && !MEM8(list + 56u * (uint32_t)(index + 1) + 10)) ++index;
    MEM32(list + 572) = (uint32_t)index;
    void_log("[intro] boot list %d of %d: %d entries not opened", first, count, index - first);
}
/* A key press also tells the game which device the player uses (00410810). The tutorial texts look its key names up and
 * expect one (00561EF0), so without a press the keyboard, the device of "Press Enter", is entered here. */
static void bind_keyboard(uint32_t pads)
{
    uint32_t input = rd(0xD57D68u), count = rd(input + 53100), list = rd(input + 53104), user = rd(rd(0xD584B0u) + 0x14);
    if (rd(pads + 108) || !list || count > 64) return;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t entry = list + 1412 * i + 1380, args[2] = {1, 0};
        if (MEM32(entry) != 1 || MEM32(entry + 4) != 0) continue;
        if (user) void_call_guest_this(0x00532990u, user, 2, args);
        MEM32(pads + 108) = entry;
        void_log("[ui] input device: keyboard");
        return;
    }
    void_log("[ui] no keyboard among %u input devices", count);
}
/* ---------------------------------------------------------------- split screen: a pad for each player */
/* The game lists its pads once, at the start, and gets one: the port's. From the choice of the split screen until the main
 * menu comes back (D621A4 = 2 players) it has a second one, entered by its own callback 0040FF00 behind the keyboards; then
 * the record goes out of the list again, so single races and the page of the controls never see it. The game notes the
 * device that confirms a car as that player's (slots at pads + 76, 8 bytes each, with a lock). Here player 1 always gets
 * the port's pad = touch, and player 2 the second one = the physical pad, or the arrow keys as long as there is none. */
#define P_INPUT   0xD57D68u /* +53100 number of records, +53104 records of 1412 bytes, { type, index } at +1380 of each */
#define P_PLAYERS 0xD621A4u
static _Atomic int split_state; /* bit 0: split screen, bit 1: left and right halves, bits 2 and 3: void_input_split bits 1 and 2 */
int ss_split_state(void) { return atomic_load(&split_state); }

static uint32_t input_record(uint32_t type, uint32_t index)
{
    uint32_t input = rd(P_INPUT), count = rd(input + 53100), entry = rd(input + 53104) + 1380;
    for (uint32_t i = 0; entry > 1380 && i < count && i < 16; ++i, entry += 1412)
        if (rd(entry) == type && rd(entry + 4) == index) return entry;
    return 0;
}
static void split_frame(uint32_t pads)
{
    extern void void_dinput_second_pad(uint32_t callback, uint32_t ref);
    static uint32_t on, second, single, world, told[2]; static int had = -1;
    uint32_t input = rd(P_INPUT), split = rd(P_PLAYERS) == 2, first = input_record(0, 0), gas[2];
    if (split != on && first) {
        on = split;
        if (on && !second) {
            single = rd(input + 53100);
            MEM32(0xD58348u) = 0; /* the start's list of XInput devices, freed long ago; 0040F820 would walk it */
            void_dinput_second_pad(0x0040FF00u, input);
            second = input_record(0, 1);
        } else if (second) MEM32(input + 53100) = single + on;
        if (on && second) { memcpy(GPTR(second - 1380), GPTR(first - 1380), 1380); MEM8(second + 8) = 1; } /* the player's own keys */
        if (!on && second) {
            uint32_t last = rd(rd(rd(0xD584B0u) + 0x14) + 4); /* the device whose key names the game shows */
            if (last && !rd(last) && rd(last + 4) == 1) MEM32(last + 4) = 0;
            for (uint32_t i = 76; i <= 108; i += 8) if (MEM32(pads + i) == second) MEM32(pads + i) = first;
        }
        had = -1; world = 0;
        void_log("[split] %s, second pad %08X, input devices %u", on ? "on" : "off", second, rd(input + 53100));
    }
    int state = void_input_split(on && second, MEM8(pads + 88), gas);
    atomic_store(&split_state, on ? 1 | (rd(0xD596A0u) && MEM8(rd(0xD596A0u) + 4) ? 2 : 0) | state >> 1 << 2 : 0);
    if (!on || !second) return;
    if (MEM8(pads + 80) | MEM8(pads + 88)) { MEM32(pads + 76) = first; MEM8(pads + 80) = 1; }
    if (MEM8(pads + 88)) MEM32(pads + 84) = state & 1 ? second : input_record(1, 0);
    if (state != had) {
        had = state;
        void_log("[split] player 1: touch%s, player 2: %s", state & 2 ? state & 4 ? " + second pad" : " + first pad" : "",
            !(state & 1) ? "keyboard" : state & 2 && !(state & 4) ? "second pad" : "pad");
    }
    if (rd(0xD5A1C8u) != world) { world = rd(0xD5A1C8u); told[0] = told[1] = 0; }
    for (int i = 0; i < 2; ++i) if (world && gas[i] & ~told[i]) { /* once per race and source: 1 touch, 2 pad, 4 second pad */
        told[i] |= gas[i];
        void_log("[split] gas of player %d from source %u", i + 1, gas[i]);
    }
}
/* The title step without its key: what 0044DE1C does after "press start", once, as soon as the title takes input. */
static void title_step(uint32_t pads)
{
    static uint32_t done;
    uint32_t fe = rd(P_FRONTEND), screen = rd(rd(fe + 0xC) + 148); /* "press start" above it has the input */
    if (!screen || rd(screen) != V_TITLE) { done = 0; return; }
    if (done == screen || !skip_films() || rd(screen + 144) != 2 || atomic_load(&ui_live)) return;
    uint32_t ctx = rd(P_LAYERS), index = ctx ? MEM32(ctx + 0x54) : 0xFFFFFFFFu, open = index < 18 ? rd(ctx + 0xC + 4 * index) : 0;
    if (ui_debug > 0) { static uint32_t seen; if (seen != open) { seen = open; void_log("[intro] title waits, layer %08X id %u", open, open ? rd(open + 4) : 0); } }
    if (!open || rd(open + 4) != 8) return;
    done = screen;
    void_log("[intro] title step passed by the port");
    bind_keyboard(pads);
    uint32_t close[4] = {1, 8, 0, 0}, pad = 0;
    void_call_guest_this(0x00425F20u, ctx, 4, close);
    void_call_guest_this(0x0044DB30u, screen, 1, &pad);
}

/* ---------------------------------------------------------------- once per frame, end of 004D6150 */
void ss_ui_frame(uint32_t pads)
{
    static uint32_t last_layer, last_screen; uint32_t layer, screen, press = 0;
    if (!pads || pads != rd(P_PADS)) return;
    if (ui_debug < 0) { const char *d = getenv("PORT_UI_DEBUG"); ui_debug = d && *d == '1'; }
    split_frame(pads);
    receiver(&layer, &screen);
    uint32_t owner = layer ? layer : screen;
    if (layer != last_layer || screen != last_screen) {
        void_log("[ui] input: layer %08X screen %08X class %08X", layer, screen, rd(owner));
        last_layer = layer; last_screen = screen; goal.active = 0; steps_x = steps_y = 0; finger.down = 0;
    }
    /* "Coming up" films of the season: the game has the switch, the PC data leaves it off. */
    MEM8(0xD62E38u) = 1;
    if (!film_on()) film_skip = 0;
    if (film_skip) press |= UI_A;
    title_step(pads);
    /* The first screen that waits for the player: a 3D screen, or a box that stays (the "loading" boxes go by themselves). */
    static int waits; waits = layer && rd(layer) != L_PRESS_START && rd(layer + 0x58) == 2 ? waits + 1 : 0;
    if (!atomic_load(&ui_live) && owner && (screen ? rd(screen) != V_TITLE && rd(screen + 144) == 2 : waits > 60)) {
        atomic_store(&ui_live, 1); void_log("[ui] first real screen, class %08X", rd(owner));
    }
    if (atomic_load(&ui_live) && owner && !film_on() && !atomic_load(&ui_start_film) && rd(owner) != L_HUD && (MEM32(P_POPUP) != 0xFFFFFFFFu || (screen ? rd(screen + 144) == 2 : rd(layer + 0x58) == 2)))
        atomic_store(&ui_seen, void_perf_now_ns() / 1000000u);
    atomic_store(&ui_capture, key_capture() != 0);
    atomic_store(&ui_start_film, start_film(0) > START_REST + .5f);
    if (atomic_load(&ui_start_film) && MEM8(pads)) start_film(START_REST); /* Enter and A as well */
    if (goal.active && goal.owner != owner) goal.active = 0;
    for (;;) {
        ui_event e; int have = 0;
        pthread_mutex_lock(&ui_lock);
        if (ui_count) { e = ui_queue[ui_head]; ui_head = (ui_head + 1) % 128; --ui_count; have = 1; }
        pthread_mutex_unlock(&ui_lock);
        if (!have) break;
        finger_event(&e, layer, screen, &press);
    }
    if (next_pick.frames && --next_pick.frames) {
        uint32_t accept = 0, menu = screen == next_pick.screen ? screen_menu(screen, &accept) : 0;
        if (menu && menu != next_pick.menu) { next_pick.frames = 0; goal_menu(screen, menu, next_pick.target, accept); }
    }
    if (!press) press = goal_step();
    if (!press) press = swipe_step(owner, screen);
    text_frame(layer, &press);
    if (press && ui_debug > 0) void_log("[ui] press %03X", press);
    uint32_t held = 0, left;
    for (uint32_t pad = 0; pad < 4; ++pad) for (uint32_t i = 0; i < 10; ++i) held |= (uint32_t)(MEM8(pads + pad * 10 + i) != 0) << i;
    left = pp_frame(layer, pg_frame(screen, held | press));
    if (left != (held | press)) { memset(GPTR(pads), 0, 40); press = 0; } /* a page of the port took them */
    if (!press) return;
    /* Some screens (cars) also ask which device is active in this frame: the last one used, as 004D5FC0 enters it. */
    uint32_t used = MEM32(pads + 108);
    if (MEM8(pads + 80) && used == MEM32(pads + 76)) used = input_record(1, 0); /* player 2's car: the pad of player 1 is refused */
    if (!rd(pads + 100)) for (uint32_t i = 76; i <= 100; i += 8) if (!MEM8(pads + i + 4)) MEM32(pads + i) = used;
    for (int i = 0; i < 9; ++i) if (press >> i & 1) for (uint32_t pad = 0; pad < 4; ++pad) MEM8(pads + pad * 10 + (uint32_t)i) = 1;
}

/* ---------------------------------------------------------------- JNI */
static void utf8_copy(char *out, size_t cap, const char *s) /* whole letters only */
{
    size_t n = strlen(s);
    if (n >= cap) { n = cap - 1; while (n && ((unsigned char)s[n] & 0xC0) == 0x80) --n; }
    memcpy(out, s, n); out[n] = 0;
}
#define UI_JNI(type, name) JNIEXPORT type JNICALL Java_org_splitsecond_port_GameActivity_##name
UI_JNI(void, nativeUiTouch)(JNIEnv *env, jclass cls, jint action, jfloat x, jfloat y, jint ms)
{
    int w = 0, h = 0, sw = 0, sh = 0; (void)env; (void)cls;
    void_input_screen_size(&w, &h);
    if (w > 0 && h > 0 && void_android_display_size(&sw, &sh)) { /* bars beside or above the picture, as in nativePointer */
        float scale = fminf((float)sw / (float)w, (float)sh / (float)h), dw = floorf((float)w * scale), dh = floorf((float)h * scale);
        if (dw > 0 && dh > 0) { x = (x * (float)sw - ((float)sw - dw) / 2) / dw; y = (y * (float)sh - ((float)sh - dh) / 2) / dh; }
    }
    ss_ui_touch_event(action, x, y, (uint32_t)ms);
}
UI_JNI(void, nativeUiTouchSize)(JNIEnv *env, jclass cls, jfloat w, jfloat h) { (void)env; (void)cls; ss_ui_touch_size(w, h); }
/* bit 0: a real screen has been shown; bit 1: a menu takes input now; bit 2: the controls screen waits for a key;
 * bit 3: the drive before the start runs; bit 4: the tapped text field is a password; the rest counts taps on a text field */
UI_JNI(jint, nativeUiState)(JNIEnv *env, jclass cls)
{
    (void)env; (void)cls;
    uint64_t seen = atomic_load(&ui_seen);
    return ss_ui_is_live() | (seen && void_perf_now_ns() / 1000000u - seen < 400 ? 2 : 0) | (atomic_load(&ui_capture) ? 4 : 0) |
        (atomic_load(&ui_start_film) ? 8 : 0) | ss_ui_keyboard_request() << 4;
}
/* The pages of the port. table: titles of the three pages, the line about the port's page, then ten strings per row:
 * page, type, position, count, key, section, short name, title, help line, value. */
UI_JNI(void, nativeUiPages)(JNIEnv *env, jclass cls, jobjectArray table)
{
    (void)cls; int n = table ? (*env)->GetArrayLength(env, table) : 0, at = 0;
    if (n < 4) return;
    pthread_mutex_lock(&ui_lock);
    pg_new_count = 0; memset(pg_new, 0, sizeof pg_new);
    for (; at < n; ++at) {
        jstring js = (jstring)(*env)->GetObjectArrayElement(env, table, at); const char *s = js ? (*env)->GetStringUTFChars(env, js, NULL) : NULL;
        if (s) {
            int k = (at - 4) % 10, i = (at - 4) / 10; pg_item *it = at >= 4 && i < 64 ? &pg_new[i] : NULL;
            if (at < 3) utf8_copy(pg_titles_new[at + 1], sizeof pg_titles_new[0], s);
            else if (at == 3) utf8_copy(pg_about_new, sizeof pg_about_new, s);
            else if (it) switch (k) {
            case 0: it->page = atoi(s); break; case 1: it->type = atoi(s); break; case 2: it->pos = atoi(s); break; case 3: it->count = atoi(s); break;
            case 4: utf8_copy(it->key, sizeof it->key, s); break; case 5: utf8_copy(it->section, sizeof it->section, s); break;
            case 6: utf8_copy(it->name, sizeof it->name, s); break; case 7: utf8_copy(it->title, sizeof it->title, s); break;
            case 8: utf8_copy(it->hint, sizeof it->hint, s); break; case 9: utf8_copy(it->value, sizeof it->value, s); pg_new_count = i + 1; break;
            }
            (*env)->ReleaseStringUTFChars(env, js, s);
        }
        if (js) (*env)->DeleteLocalRef(env, js);
    }
    pg_fresh = 1;
    pthread_mutex_unlock(&ui_lock);
}
/* Next event of a page: 0 = none, else op << 28 | row << 16 | value (GamePages). */
UI_JNI(jint, nativeUiPageEvent)(JNIEnv *env, jclass cls)
{
    (void)env; (void)cls; uint32_t e = 0;
    pthread_mutex_lock(&ui_lock);
    if (pg_event_count) { e = pg_events[pg_event_head]; pg_event_head = (pg_event_head + 1) % 32; --pg_event_count; }
    pthread_mutex_unlock(&ui_lock);
    return (jint)e;
}
UI_JNI(jstring, nativeUiText)(JNIEnv *env, jclass cls)
{
    char text[64]; (void)cls;
    ss_ui_text_get(text);
    for (char *p = text; *p; ++p) if (*p < 32 || *p > 126) *p = '_';
    return (*env)->NewStringUTF(env, text);
}
UI_JNI(void, nativeUiTextSet)(JNIEnv *env, jclass cls, jstring text, jboolean accept)
{
    (void)cls;
    const char *s = text ? (*env)->GetStringUTFChars(env, text, NULL) : NULL;
    if (!s) return;
    ss_ui_text_set(s, accept);
    (*env)->ReleaseStringUTFChars(env, text, s);
}
