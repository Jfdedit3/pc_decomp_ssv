/* Included by d3d9_gl.c. The round lamps of the lighting pass, pixel shader 10F322AF. */
#define BLACK_LAMPS_DEFAULT 1

/* Option gles-black-lamps = 1: a round lamp that is switched off is not drawn. The game sends it with the colour 0, 0, 0, at times a
 * dozen in one frame; around the camera each of them reads the G-buffer of the whole picture and adds nothing to it. */
static volatile int gles_black_lamps = -1;
static int lamp_black(const d3d_device *d)
{
    const uint32_t *r = d->st.rs;
    const float *colour = d->st.ps_f[96];
    if (!d->st.ps || !(pass_kind((d3d_shader *)d->st.ps) & PASS_LAMP) || colour[0] != 0 || colour[1] != 0 || colour[2] != 0) return 0;
    if (gles_black_lamps < 0) {
        const char *text = getenv("SS_GLES_BLACK_LAMPS");
        gles_black_lamps = text && *text ? atoi(text) != 0 : BLACK_LAMPS_DEFAULT;
        void_log("[lamps] black lamps: option %d", gles_black_lamps);
    }
    /* added to the colour alone; neither depth, stencil nor an open query is to learn of it */
    return gles_black_lamps && !r[28] && r[27] && r[19] == 2 && r[20] == 2 && r[171] == 1 && !(r[168] & 8u) && !(r[7] && r[14]) && !r[52] && !d->rt[1] &&
        !d3d_gl_query_open && !tracing((d3d_device *)d);
}
