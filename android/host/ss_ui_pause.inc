/* The port's pages in the pause menu (part of ss_ui_touch.c): two more rows under the game's own, and the pages of
 * ss_ui_settings.inc drawn with copies of the pause rows and with the option elements the makers left in this movie. */
#define PA "mc_Main.mc_optionsAll."
#define PI "mc_Main.mc_optionsImages."
static struct { uint32_t layer, root; int sel, last, drawn; int8_t lit[12]; double y0, mid; } pp; /* sel: -1 a row of the game, 0 Controls, 1 Port settings */

static void pp_prompt_help_color(int color)
{
    uint32_t root = movie_root(layer_wrapper(prompt_layer()));
    static const char *paths[] = {"main.bar_mc.help_mc.helpText1_txt.textColor", "main.barskew_mc.help_mc.helpText1_txt.textColor",
        "bar_mc.help_mc.helpText1_txt.textColor", "barskew_mc.help_mc.helpText1_txt.textColor"};
    if (!root) return;
    for (unsigned i = 0; i < sizeof paths / sizeof *paths; ++i) gfx_set_number(root, paths[i], color);
}
static void pp_text(const char *clip, const char *text, int lit)
{
    char field[96];
    for (int k = 0; k < 2; ++k) {
        snprintf(field, sizeof field, PA "%s.mc_resume.%s", clip, k ? "txt_selected" : "txt_deselected");
        if (text) gfx_label(pp.root, field, text);
        gfx_show(pp.root, field, k == lit);
    }
}
static void pp_light(const char *clip, int lit)
{
    char path[96]; snprintf(path, sizeof path, PA "%s.gotoAndPlay", clip);
    gfx_invoke(pp.root, path, 0, lit ? "select" : "deselect", NULL);
    pp_text(clip, NULL, lit);
}
static void pp_at(const char *clip, double x, double y, double w, double h) /* place of a text clip on the 1280 x 720 picture */
{
    char path[96], field[96]; snprintf(path, sizeof path, PA "%s", clip);
    gfx_sub(pp.root, path, "_x", x - gfx_number(pp.root, "mc_Main._x", 0) - gfx_number(pp.root, "mc_Main.mc_optionsAll._x", 0));
    gfx_sub(pp.root, path, "_y", y - gfx_number(pp.root, "mc_Main._y", 0) - gfx_number(pp.root, "mc_Main.mc_optionsAll._y", 0));
    for (int k = 0; k < 2; ++k) {
        snprintf(field, sizeof field, PA "%s.mc_resume.%s", clip, k ? "txt_selected" : "txt_deselected");
        gfx_sub(pp.root, field, "_width", w); gfx_sub(pp.root, field, "_height", h);
    }
}
static int pp_make(uint32_t layer)
{
    static const char *texts[2] = {"ssT", "ssV"};
    pp.root = movie_root(layer_wrapper(layer));
    if (!pp.root) return 0;
    if (gfx_number(pp.root, PA "ssV._x", -9999) > -9000) return 1;
    pp.y0 = gfx_number(pp.root, PA "mc_option0._y", -9999);
    if (pp.y0 < -9000) return 0;
    for (int i = 0; i < 12; ++i) {
        char name[16], path[64]; snprintf(name, sizeof name, i < 8 ? "ssP%d" : "ssO%d", i < 8 ? i : i - 8);
        if (i >= 10) snprintf(name, sizeof name, "%s", texts[i - 10]);
        gfx_copy(pp.root, PA "mc_option0", name, 200 + i);
        snprintf(path, sizeof path, PA "%s", name); gfx_show(pp.root, path, 0);
        if (i < 8) gfx_sub(pp.root, path, "_y", pp.y0 - 30 + 47 * i);
    }
    /* Freeze two row shapes on the fully opaque frame for the prompt movie's original scrolling help line. */
    for (int i = 0; i < 2; ++i) {
        const char *name = i ? "ssH2" : "ssH"; char path[64];
        gfx_copy(pp.root, PA "mc_option0", name, 212 + i);
        snprintf(path, sizeof path, PA "%s.gotoAndStop", name); double frame = 5; gfx_invoke(pp.root, path, 1, NULL, &frame);
        pp_text(name, "", 0); pp_at(name, 373, 570, 1, 1);
        snprintf(path, sizeof path, PA "%s", name);
        gfx_sub(pp.root, path, "_xscale", 285); gfx_sub(pp.root, path, "_alpha", 100); gfx_show(pp.root, path, 0);
    }
    pp.sel = -1; pp.drawn = 0; memset(pp.lit, -1, sizeof pp.lit);
    void_log("[pages] pause rows made, list at %.0f,%.0f, first row %.0f", gfx_number(pp.root, "mc_Main.mc_optionsAll._x", -9999),
        gfx_number(pp.root, "mc_Main.mc_optionsAll._y", -9999), pp.y0);
    return 1;
}
static int pp_line(uint32_t layer, int option) { return (int)rd(layer + 124 + 4 * (uint32_t)option); } /* -1 = not offered in this race */
static int pp_lines(uint32_t layer)
{
    int n = 0;
    for (int i = 0; i < 4; ++i) if (pp_line(layer, i) >= n) n = pp_line(layer, i) + 1;
    return n;
}
static void pp_focus(uint32_t layer, int line) /* a line of the pause menu: the game's rows first, then the two of the port */
{
    int n = pp_lines(layer), old = pp.sel;
    if (old >= 0 && line != n + old) pp_light(old ? "ssO1" : "ssO0", 0);
    if (line >= n) {
        if (old < 0) { char clip[16]; snprintf(clip, sizeof clip, "mc_option%d", pp_line(layer, (int)rd(layer + 116) & 3)); pp_light(clip, 0); }
        if (line != n + old) pp_light(line - n ? "ssO1" : "ssO0", 1);
        pp.sel = line - n; return;
    }
    for (int i = 0; i < 4; ++i) if (pp_line(layer, i) == line) {
        char clip[16];
        if (old < 0) { snprintf(clip, sizeof clip, "mc_option%d", pp_line(layer, (int)rd(layer + 116) & 3)); pp_light(clip, 0); }
        MEM32(layer + 116) = MEM32(layer + 120) = (uint32_t)i;
        snprintf(clip, sizeof clip, "mc_option%d", line); pp_light(clip, 1);
    }
    pp.sel = -1;
}
static void pp_list(uint32_t layer) /* the game's rows and the two of the port under them */
{
    int n = pp_lines(layer); static const int page[2] = {PG_CONTROLS, PG_PORT};
    pp_prompt_help_color(0x666666);
    for (int i = 0; i < 12; ++i) if (i < 8 || i > 9) {
        char path[64]; if (i < 8) snprintf(path, sizeof path, PA "ssP%d", i); else snprintf(path, sizeof path, PA "%s", i == 10 ? "ssT" : "ssV");
        gfx_show(pp.root, path, 0);
    }
    for (int i = 0; i < 4; ++i) { char path[64]; snprintf(path, sizeof path, PA "mc_option%d", i); gfx_show(pp.root, path, i < n); }
    for (int i = 0; i < 2; ++i) {
        char name[8], path[64]; snprintf(name, sizeof name, "ssO%d", i); snprintf(path, sizeof path, PA "%s", name);
        gfx_sub(pp.root, path, "_y", pp.y0 + 59 * (n + i)); gfx_show(pp.root, path, 1);
        pp_text(name, pg_titles[page[i]], pp.sel == i);
    }
    gfx_show(pp.root, "mc_Main.mc_optionsImages", 0);
    gfx_show(pp.root, PA "ssH", 0); gfx_show(pp.root, PA "ssH2", 0);
    if (pg.help[0]) { pg.help[0] = 0; pg_prompts("", 1); pg_help(pg_string(" ")); } /* back from a page */
    memset(pp.lit, -1, sizeof pp.lit); pp.drawn = 1;
}
static void pp_draw(void)
{
    int p = pg.page, f = pg.focus[p];
    gfx_show(pp.root, PA "ssH", 0); gfx_show(pp.root, PA "ssH2", 0);
    for (int i = 0; i < 6; ++i) { char path[64]; snprintf(path, sizeof path, i < 4 ? PA "mc_option%d" : PA "ssO%d", i < 4 ? i : i - 4); gfx_show(pp.root, path, 0); }
    for (int i = 0; i < PG_ROWS; ++i) {
        int k = pg.top[p] + i, more = (i == 0 && k > 0) || (i == PG_ROWS - 1 && k < pg.n - 1);
        char name[8], path[64]; snprintf(name, sizeof name, "ssP%d", i); snprintf(path, sizeof path, PA "%s", name);
        gfx_show(pp.root, path, k < pg.n);
        if (k >= pg.n) continue;
        pp_text(name, pg_items[pg.list[k]].name, k == f);
        gfx_sub(pp.root, path, "_alpha", more && k != f ? 40 : 100);
        if (pp.lit[i] != (k == f)) { pp_light(name, k == f); pp.lit[i] = (int8_t)(k == f); }
    }
    if (!pg.n) return;
    const pg_item *it = &pg_items[pg.list[f]];
    /* The right side: two bars, the option's name and its value. The slider of this movie has lost its pictures, so a
     * value stands between two arrows; off/on is the pair the makers left here, outside the picture. */
    char value[192]; int turns = it->type == IT_VALUE && it->count > 1;
    snprintf(value, sizeof value, turns ? "<   %s   >" : "%s", it->type == IT_BOOL ? " " : pg_value(it));
    for (int i = 0; i < 2; ++i) {
        const char *clip = i ? PA "ssV" : PA "ssT", *name = clip + sizeof PA - 1; char field[96];
        pp_text(name, i ? value : it->title, 1);
        snprintf(field, sizeof field, "%s.mc_resume.txt_selected.textWidth", clip);
        /* The bar (98 units left of the clip's origin, 285 right of it) grows with a long line; the letters keep their
         * width until the bar reaches the edge of the picture. */
        double wide = gfx_number(pp.root, field, 0), bar = (wide + 48) / 383, fit = 1;
        if (bar < 1) bar = 1;
        if (bar > 1.85) { bar = 1.85; fit = (383 * bar - 48) / wide; }
        pp_at(name, 522 + 98 * bar, i ? 309 : 250, 1400, 40);
        gfx_sub(pp.root, clip, "_xscale", 100 * bar);
        snprintf(field, sizeof field, "%s.mc_resume", clip);
        gfx_sub(pp.root, field, "_xscale", 100 * fit / bar);
        gfx_sub(pp.root, field, "_x", ((383 * bar - wide * fit) / 2 - 98 * bar - 2 * fit) / bar);
        gfx_show(pp.root, clip, 1);
        if (i) pp.mid = 522 + 383 * bar / 2;
    }
    gfx_set_number(pp.root, "mc_Main.mc_optionsImages._x", 620 - 169 - gfx_number(pp.root, "mc_Main._x", 0));
    gfx_set_number(pp.root, "mc_Main.mc_optionsImages._y", 309 - 19 - gfx_number(pp.root, "mc_Main._y", 0));
    gfx_show(pp.root, "mc_Main.mc_optionsImages", it->type == IT_BOOL);
    gfx_show(pp.root, PI "mc_vibration", 1); gfx_set_number(pp.root, PI "mc_vibration._alpha", 100);
    if (it->type == IT_BOOL) {
        gfx_frame(pp.root, PI "mc_vibration.mc_onOption", it->pos ? "selected" : "deselected");
        gfx_frame(pp.root, PI "mc_vibration.mc_offOption", it->pos ? "deselected" : "selected");
    }
    pg_prompts("", it->type == IT_ACTION);
    if (strcmp(pg.help, it->hint) || !pg.help[0]) pg_help(pg_string(it->hint[0] ? it->hint : " "));
    snprintf(pg.help, sizeof pg.help, "%s", it->hint);
    int show_help = p == PG_PORT && it->hint[0] != 0;
    pp_prompt_help_color(show_help ? 0xFFFFFF : 0x666666);
    gfx_show(pp.root, PA "ssH", show_help); gfx_show(pp.root, PA "ssH2", show_help);
}
static uint32_t pp_frame(uint32_t layer, uint32_t mask)
{
    static uint32_t seen;
    if (!layer || rd(layer) != L_PAUSE) { if (seen) { seen = 0; pp_prompt_help_color(0x666666); if (pg.view) { pg.view = 0; pg.page = PG_NONE; } } return mask; }
    if (seen != layer) { seen = layer; pg.page = PG_NONE; pg.screen = 0; pg.made = 0; }
    pg.view = 1; pp.layer = layer;
    if (!pp_make(layer)) return mask;
    if (rd(layer + 0x58) != 2) return mask;
    if (pg.page) { if (pg.dirty) { pg_layout(); pp_draw(); pp.drawn = 0; } return mask ? pg_buttons(mask) : 0; }
    if (!pp.drawn || pg.dirty) { pg.dirty = 0; pp_list(layer); }
    int cur = (int)rd(layer + 116), n = pp_lines(layer), up = (mask & UI_UP) != 0;
    if (cur < 0 || cur > 3 || !n) return mask;
    if (pp.sel < 0) {
        int line = pp_line(layer, cur);
        if (!(mask & UI_DOWN && line == n - 1) && !(up && line == 0)) return mask;
        pg_sound(up ? "Menu/Menu/Menu_up" : "Menu/Menu/Menu_down");
        pp_focus(layer, up ? n + 1 : n);
        return 0;
    }
    if (mask & (UI_UP | UI_DOWN)) {
        int to = pp.sel + (up ? -1 : 1);
        pg_sound(up ? "Menu/Menu/Menu_up" : "Menu/Menu/Menu_down");
        pp_focus(layer, to < 0 ? n - 1 : to > 1 ? 0 : n + to);
        return 0;
    }
    if (mask & UI_A) { pg_sound("Menu/Menu/PromptSelect"); pg.from_menu = 0; pg_open(pp.sel ? PG_PORT : PG_CONTROLS); return 0; }
    return mask;
}
static int pp_pick(uint32_t layer, float nx, float ny, ui_map *map, int *target)
{
    double x, y; int best = 9, n = pg.page ? pg.n - pg.top[pg.page] : 2;
    *target = -1;
    if (!pp.root || !map_flat(layer_wrapper(layer), map)) return PT_NONE;
    for (int i = 0; i < n && i < PG_ROWS; ++i) {
        char clip[64]; snprintf(clip, sizeof clip, pg.page ? PA "ssP%d.mc_resume" : PA "ssO%d.mc_resume", i);
        int ring = clip_ring(map, clip, nx, ny, 3);
        if (ring >= 0 && ring < best) { best = ring; *target = i; }
    }
    if (*target >= 0) { if (!pg.page) return PT_ENTRY; *target += pg.top[pg.page]; return PT_ROW; }
    if (!pg.page || !pg.n || !map_point(map, nx, ny, &x, &y) || x < 510) return PT_NONE;
    const pg_item *it = &pg_items[pg.list[pg.focus[pg.page]]];
    if (it->type == IT_ACTION) return PT_OPEN;
    if (it->type == IT_BOOL) return x < 710 ? PT_BACK : PT_ON;
    if (it->count < 2) return PT_NONE;
    return x < pp.mid ? PT_BACK : PT_ON;
}
