/* Option gles-shadow: the sun's shadow map (graphics quality 1 and more), a depth texture of 1024 x 3072 with one square strip per
 * distance, one below the other: two of the three at quality 1, all at quality 2. The game clears each strip by itself when its turn
 * comes. A clear of a part of the map makes a tiling GPU load the old depth and stencil of the whole pass into its tiles, four
 * million texels at quality 1, and every one of them is cleared before anything is drawn.
 *   1  the old content is dropped before the first strip's clear
 *   2  the first strip's clear clears the whole map, the other strips' clears are left out
 * Only while every strip that the game still uses is cleared in every pass before it is drawn into: that must have been so for
 * SHADOW_WATCH passes in a row, with the same strips. The strip that quality 1 leaves out holds nothing that anybody wrote.
 * Other strips after that: the content of one may have been lost too early. SHADOW_MISTAKES such passes end the option. */
#define SHADOW_DEFAULT 1
enum { SHADOW_WATCH = 60, SHADOW_MISTAKES = 8 };
static volatile int gles_shadow = -1;
static struct {
    GLuint map;                    /* the texture of the pass at hand, 0: none */
    uint32_t cleared, last;        /* a bit per strip: cleared by the game in this pass, in the pass before */
    uint32_t clean, flags, stencil;     /* option 2: strips that the first clear has cleared for the game, and with what */
    float z;
    int streak, dropped, mistakes;
} shadow_map;

static int shadow_option(void)
{
    if (gles_shadow < 0) {
        const char *text = getenv("SS_GLES_SHADOW"), *gpu = (const char *)glGetString(GL_RENDERER);
        gles_shadow = text && *text ? atoi(text) & 3 : gpu && strstr(gpu, "Mali-G76") ? SHADOW_DEFAULT : 0;
        void_log("[shadow] old content of the shadow map: option %d", gles_shadow);
    }
    return gles_shadow;
}

/* The game does something else than clearing the same strips one after the other: a strip without its old content may be in use. */
static void shadow_other(const char *what)
{
    int lost = shadow_map.dropped && shadow_map.mistakes < SHADOW_MISTAKES;
    if (lost) ++shadow_map.mistakes;
    static int logged;
    if (shadow_map.streak && logged++ < 16) void_log("[shadow] %s: strips cleared %X, in the pass before %X%s", what, shadow_map.cleared, shadow_map.last,
        !lost ? "" : shadow_map.mistakes < SHADOW_MISTAKES ? ", content lost" : ", content lost: option off");
    shadow_map.streak = 0;
}

/* A draw whose targets are bound. */
static void shadow_draw(const d3d_device *d)
{
    if (!shadow_map.map || fb_depth.tex != shadow_map.map || !d->ds) return;
    uint32_t w = d->ds->width, touched = 0;
    for (uint32_t i = 0; i < d->ds->height / w; ++i)
        if (d->st.viewport[1] < (i + 1) * w && d->st.viewport[1] + d->st.viewport[3] > i * w) touched |= 1u << i;
    shadow_map.clean &= ~touched;
    if (touched & ~shadow_map.cleared) shadow_other("a draw into a strip that was not cleared");
}

/* A clear of depth and stencil whose targets are bound and whose values are set, before it: of the columns x to x2 and the rows
 * y to y2. opened: the pass begins with it. 1: nothing is left to do. */
static int shadow_clear(const d3d_surface *z, int opened, GLbitfield mask, uint32_t flags, float value, uint32_t stencil,
    int x, int y, int x2, int y2)
{
    if (!z || z->format != 0x5A544E49u || !z->container || z->multisample || z->width < 512 || z->height % z->width ||
        z->height < 2 * z->width || z->height > 8 * z->width || !shadow_option()) return 0;
    int w = (int)z->width;
    if (x || x2 != w || y % w || y2 != y + w || (flags & 7u) != 6u || !(mask & GL_DEPTH_BUFFER_BIT) || !(mask & GL_STENCIL_BUFFER_BIT)) {
        static int logged;
        if (logged++ < 4) void_log("[shadow] map %ux%u: a clear of %d,%d to %d,%d, flags %X", z->width, z->height, x, y, x2, y2, flags);
        shadow_other("another clear");
        shadow_map.map = 0;
        return 0;
    }
    uint32_t bit = 1u << y / w;
    if (!opened || bit != 1) {
        if (fb_depth.tex != shadow_map.map) return 0;
        shadow_map.cleared |= bit;
        return (shadow_map.clean & bit) && shadow_map.flags == flags && shadow_map.z == value && shadow_map.stencil == stencil;
    }
    if (fb_depth.tex != shadow_map.map) {
        shadow_map.streak = shadow_map.dropped = 0;
        shadow_map.last = 0;
    } else {
        if (shadow_map.cleared == shadow_map.last) shadow_map.streak += shadow_map.streak < SHADOW_WATCH;
        else shadow_other("other strips");
        shadow_map.last = shadow_map.cleared;
    }
    shadow_map.map = fb_depth.tex;
    shadow_map.cleared = 1;
    shadow_map.clean = 0;
    shadow_map.dropped = shadow_map.mistakes < SHADOW_MISTAKES && shadow_map.streak >= SHADOW_WATCH;
    if (!shadow_map.dropped) return 0;
    static int logged;
    if (!(logged & 1 << gles_shadow)) {
        logged |= 1 << gles_shadow;
        void_log("[shadow] map %ux%u, strips %X: the old content is dropped (option %d)", z->width, z->height, shadow_map.last, gles_shadow);
    }
    if (gles_shadow & 1) {
        const GLenum old[2] = { GL_DEPTH_ATTACHMENT, GL_STENCIL_ATTACHMENT };
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 2, old);
    }
    if (!(gles_shadow & 2)) return 0;
    shadow_map.clean = ~1u;
    shadow_map.flags = flags;
    shadow_map.z = value;
    shadow_map.stencil = stencil;
    glDisable(GL_SCISSOR_TEST);
    glClear(mask);
    glEnable(GL_SCISSOR_TEST);
    return 1;
}
