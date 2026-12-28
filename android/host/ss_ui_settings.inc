/* Pages of the port inside the game's options screen: "Controls", "Port settings", "Extras" (part of ss_ui_touch.c).
 *
 * The page is drawn with the game's own clips: copies (duplicateMovieClip) of a list row, of the value field, the slider
 * and the off/on pair, in the two movies of the options screen. The copies are switched on and off, the originals only
 * hidden, so the game's own sections stay as they are. Rows, texts and values come from Java (GamePages, the table in
 * port.json) as strings; the page answers with events (step, position, open), which Java applies, stores and answers
 * with a new table. While a page is open it takes the ten button bytes, so touch, pad and keyboard use one path. */
enum { PG_NONE, PG_CONTROLS, PG_PORT, PG_EXTRAS, PG_COUNT };
enum { IT_BOOL, IT_VALUE, IT_ACTION };
enum { OP_STEP = 1, OP_SET, OP_OPEN, OP_SHOW };
typedef struct { int page, type, pos, count; char key[40], section[16], name[96], title[160], hint[480], value[160]; } pg_item;
static pg_item pg_new[64], pg_items[64];
static int pg_new_count, pg_fresh, pg_count;
static char pg_titles_new[PG_COUNT][64], pg_titles[PG_COUNT][64], pg_about_new[480], pg_about[480];
static uint32_t pg_events[32]; static unsigned pg_event_head, pg_event_count; /* op << 28 | item << 16 | value */
static struct {
    int page, want, from_menu, dirty, made, list_drawn, open, was_open, view; /* view 1: the pause menu (ss_ui_pause.inc) */
    int focus[PG_COUNT], top[PG_COUNT], list[64], n;
    uint32_t screen, poster, board; char help[480]; char header[64];
} pg;
static uint32_t pg_mem, pg_mem_at;
#define PG_ROWS 8
#define PG_ENTRY 2 /* the V-sync section: nothing on Android tears, so its place in the list belongs to the port */

static uint32_t pg_string(const char *s) /* text for the game: it may keep the pointer for some frames */
{
    if (!pg_mem) pg_mem = void_galloc(8192);
    if (!pg_mem) return 0;
    uint32_t at = pg_mem + pg_mem_at * 512; pg_mem_at = (pg_mem_at + 1) % 16;
    snprintf((char *)GPTR(at), 512, "%s", s);
    return at;
}
static void pg_event(int op, int item, int value)
{
    uint32_t e = (uint32_t)op << 28 | (uint32_t)(item & 0xFFF) << 16 | (uint32_t)(value & 0xFFFF);
    pthread_mutex_lock(&ui_lock);
    unsigned last = (pg_event_head + pg_event_count - 1) % 32;
    if (op == OP_SET && pg_event_count && pg_events[last] >> 16 == e >> 16) pg_events[last] = e;
    else if (pg_event_count < 32) pg_events[(pg_event_head + pg_event_count++) % 32] = e;
    pthread_mutex_unlock(&ui_lock);
}
static void pg_sound(const char *name)
{
    uint32_t text = pg_string(name), args[5] = {pg_mem + 8192 - 16, text, 0, 1, 0};
    if (!text) return;
    void_call_guest(0x007837E0u, 5, args, 0);
    void_call_guest_this(0x0078FC70u, args[0], 0, NULL);
}

/* ------------------------------------------------ movie helpers */
static void gfx_invoke(uint32_t root, const char *path, int n, const char *text, const double *num)
{   /* up to one string, then numbers */
    if (!gfx_path(path)) return;
    memset(GPTR(UI_ARGS), 0, 96); int k = 0;
    if (text) { snprintf((char *)GPTR(UI_STR), 600, "%s", text); MEM32(UI_ARGS) = 4; MEM32(UI_ARGS + 8) = UI_STR; k = 1; }
    for (int i = 0; i < n; ++i, ++k) { MEM32(UI_ARGS + 16 * (uint32_t)k) = 3; memcpy(GPTR(UI_ARGS + 16 * (uint32_t)k + 8), &num[i], 8); }
    uint32_t args[4] = {UI_PATH, UI_RET, UI_ARGS, (uint32_t)k};
    void_call_guest_this(MEM32(MEM32(root) + 0x48), root, 4, args);
}
static void gfx_set_number(uint32_t root, const char *path, double v)
{
    if (!gfx_path(path)) return;
    memset(GPTR(UI_ARGS), 0, 16); MEM32(UI_ARGS) = 3; memcpy(GPTR(UI_ARGS + 8), &v, 8);
    uint32_t args[3] = {UI_PATH, UI_ARGS, 1};
    void_call_guest_this(MEM32(MEM32(root) + 0x2C), root, 3, args);
}
static void gfx_show_path(uint32_t root, const char *path, int on)
{
    if (!gfx_path(path)) return;
    memset(GPTR(UI_ARGS), 0, 16); MEM32(UI_ARGS) = 2; MEM8(UI_ARGS + 8) = (uint8_t)(on != 0);
    uint32_t args[3] = {UI_PATH, UI_ARGS, 1};
    void_call_guest_this(MEM32(MEM32(root) + 0x2C), root, 3, args);
}
static void gfx_show(uint32_t root, const char *clip, int on)
{
    char path[128]; snprintf(path, sizeof path, "%s._visible", clip); gfx_show_path(root, path, on);
}
static void gfx_sub(uint32_t root, const char *clip, const char *what, double v)
{
    char path[160]; snprintf(path, sizeof path, "%s.%s", clip, what); gfx_set_number(root, path, v);
}
static void gfx_frame(uint32_t root, const char *clip, const char *frame)
{
    char path[160]; snprintf(path, sizeof path, "%s.gotoAndStop", clip); gfx_invoke(root, path, 0, frame, NULL);
}
static void gfx_copy(uint32_t root, const char *clip, const char *name, double depth)
{
    char path[160]; snprintf(path, sizeof path, "%s.duplicateMovieClip", clip); gfx_invoke(root, path, 1, name, &depth);
}
static void gfx_label(uint32_t root, const char *field, const char *text)
{
    char path[200]; snprintf(path, sizeof path, "%s.textAutoSize", field); gfx_set_text(root, path, "shrink");
    snprintf(path, sizeof path, "%s.text", field); gfx_set_text(root, path, text);
}

/* ------------------------------------------------ the copies */
#define OM "mc_optionsMain."
static const char *pg_own_rows[7] = {"mc_resolutionOptions", "mc_qualityOptions", "mc_videoOptions", "mc_splitScreenAnim",
    "mc_audioTitle", "mc_audioMusicTitle", "mc_vibrationTitle"};
static const char *pg_board_clips[] = {OM "ssTitle", OM "ssValue", OM "ssSlider", OM "ssOn", OM "ssOff", OM "ssPad"};
static uint32_t movie_of(uint32_t model)
{
    uint32_t zero = 0;
    return model ? movie_root(void_call_guest_this(0x0045B100u, model, 1, &zero)) : 0;
}
/* A copy of the value field: scale, size and place of its text on the 1024 x 512 board (the clip stands at 52.7, 42.6). */
static void pg_place(const char *clip, double scale, double w, double h, double x, double y)
{
    char field[64]; snprintf(field, sizeof field, "%s.txt_brightness", clip);
    gfx_frame(pg.board, clip, "deselected");
    gfx_sub(pg.board, clip, "_xscale", scale * 100); gfx_sub(pg.board, clip, "_yscale", scale * 100);
    gfx_sub(pg.board, field, "_x", 0); gfx_sub(pg.board, field, "_y", 0);
    gfx_sub(pg.board, field, "_width", w / scale); gfx_sub(pg.board, field, "_height", h / scale);
    gfx_sub(pg.board, clip, "_x", x - 52.7); gfx_sub(pg.board, clip, "_y", y - 42.6);
}
static int pg_make(uint32_t screen)
{
    pg.poster = movie_of(rd(screen + 484)); pg.board = movie_of(rd(screen + 488));
    if (!pg.poster || !pg.board) return 0;
    if (gfx_number(pg.poster, "ssRow7._y", -9999) > -9000 && gfx_number(pg.board, OM "ssPad._x", -9999) > -9000) return 1;
    double y = gfx_number(pg.poster, "mc_vsyncOption._y", -9999);
    if (y < -9000 || gfx_number(pg.board, "mc_optionsMain._visible", -1) < 0) return 0;
    for (int i = 0; i < PG_ROWS; ++i) {
        char name[16]; snprintf(name, sizeof name, "ssRow%d", i);
        gfx_copy(pg.poster, "mc_vsyncOption", name, 100 + i);
        gfx_sub(pg.poster, name, "_y", y - 81 + 39.8 * i);
        gfx_show(pg.poster, name, 0);
    }
    /* the port's row stands last in the list; the game's own rows after V-sync move up by one */
    gfx_show(pg.poster, "mc_vsyncOption", 0);
    for (int i = 2; i < 7; ++i) {
        char path[64]; snprintf(path, sizeof path, "%s._y", pg_own_rows[i]);
        gfx_set_number(pg.poster, path, gfx_number(pg.poster, path, 0) - 40);
    }
    gfx_text(pg.poster, "txt_trackName.text", pg.header, sizeof pg.header);
    gfx_frame(pg.board, "mc_optionsMain", "vibration");
    gfx_copy(pg.board, OM "mc_vibrationImg", "ssPad", 100);
    gfx_copy(pg.board, OM "mc_onOption", "ssOn", 104);
    gfx_copy(pg.board, OM "MC_offOption", "ssOff", 105);
    gfx_frame(pg.board, "mc_optionsMain", "resolution");
    gfx_copy(pg.board, OM "mc_resolutionOption", "ssTitle", 101);
    gfx_copy(pg.board, OM "mc_resolutionOption", "ssValue", 102);
    gfx_copy(pg.board, OM "mc_Slider", "ssSlider", 103);
    /* title above the picture, value between picture and slider, off/on in the slider's line */
    pg_place(OM "ssTitle", 1.36, 860, 56, 82, 36); pg_place(OM "ssValue", 1.2, 860, 48, 82, 324);
    gfx_sub(pg.board, OM "ssPad", "_xscale", 78); gfx_sub(pg.board, OM "ssPad", "_yscale", 78);
    gfx_sub(pg.board, OM "ssPad", "_x", 323 - 52.7); gfx_sub(pg.board, OM "ssPad", "_y", 6 - 42.6);
    gfx_sub(pg.board, OM "ssOn", "_y", gfx_number(pg.board, OM "ssOn._y", 0) + 311); gfx_sub(pg.board, OM "ssOff", "_y", gfx_number(pg.board, OM "ssOff._y", 0) + 311);
    void_log("[pages] copies made: value %.0f,%.0f slider %.0f,%.0f on %.0f,%.0f pad %.0f,%.0f",
        gfx_number(pg.board, OM "ssValue._x", -9999), gfx_number(pg.board, OM "ssValue._y", -9999), gfx_number(pg.board, OM "ssSlider._x", -9999),
        gfx_number(pg.board, OM "ssSlider._y", -9999), gfx_number(pg.board, OM "ssOn._x", -9999), gfx_number(pg.board, OM "ssOn._y", -9999),
        gfx_number(pg.board, OM "ssPad._x", -9999), gfx_number(pg.board, OM "ssPad._y", -9999));
    for (unsigned i = 0; i < sizeof pg_board_clips / sizeof *pg_board_clips; ++i) { gfx_sub(pg.board, pg_board_clips[i], "_alpha", 100); gfx_show(pg.board, pg_board_clips[i], 0); }
    pg.made = pg.dirty = 1; pg.list_drawn = -1;
    return 1;
}

/* ------------------------------------------------ drawing */
static uint32_t prompt_bar(void) { uint32_t l = prompt_layer(); return l ? l - 4 : 0; }

/* Prompt_PC, both front end and race. In the settled movie the solid part of
 * the strip starts at 86 + 26 and is 1061.95 units wide. The text lives in
 * help_mc at x=665. Its authored -563.05 puts the first glyph over the fade.
 * Work in movie units so the plate, mask and type share the same projection.
 *
 * 004DAC80 measures helpText1_txt, 004DB700 updates its scroll from the
 * layer at bar+4. 004DAD08 and 004DB830 read the same resting position
 * (bar+3dc, layer+3d8). Keep the wrap distance and moving text intact. */
static void prompt_help_layout(void)
{
    const uint32_t field = 0xD10840u;
    const float inset = 8, start = 86 + 26 + inset - 665, available = 1061.95f - 2 * inset;
    uint32_t bar = prompt_bar();
    if (!bar || bar > GUEST_USER_TOP - 0x6dbu) return;
    uint32_t phase = rd(bar + 0x3f8);
    if (phase != 1 && phase != 2) return;
    uint32_t root = movie_root(rd(bar + 0x6c));
    if (!root || rd(field + 0xc) != root || !void_vm_readable(bar + 0x6da, 1) ||
        !MEM8(bar + 0x6da) || !void_vm_writable(bar + 0x3dc, 0x15)) return;
    float width = rf(bar + 0x3e8), left = rf(bar + 0x3dc);
    if (!(width > 0) || !isfinite(width) || rf(bar + 0x3e0) != 1150.0f ||
        !(left >= -665 && left <= start)) return;
    /* 004DAD3A compares the measured width with the whole wrap distance,
     * including the fades. Lines that only fit with the fades need to scroll. */
    if (width > available && !MEM8(bar + 0x3f0)) MEM8(bar + 0x3f0) = 1;
    if (left == start && rf(bar + 0x3e4) == start && rf(field + 0x14) == start) return;
    MEMF(bar + 0x3dc) = start; /* 004DAD08, on text changes */
    MEMF(bar + 0x3e4) = start; /* 004DB8C5, first scrolling position */
    uint32_t x;
    memcpy(&x, &start, sizeof x);
    void_call_guest_this(0x004DA260u, field, 1, &x); /* also synchronises the movie's cached _x */
}

static void pg_prompts(const char *title, int select)
{
    uint32_t bar = prompt_bar(), text = pg_string(select ? "TEXT_SELECT;TEXT_BACK;;;;" : ";TEXT_BACK;;;;"), mask = select ? 3 : 2, root = movie_root(layer_wrapper(prompt_layer()));
    if (!bar || !text) return;
    void_call_guest_this(0x004DAE40u, bar, 1, &text);
    void_call_guest_this(0x004D9CF0u, bar, 1, &mask);
    if (root) gfx_invoke(root, "main.SetTitleText", 0, title, NULL); /* 004D9E40 would look the name up as a text id */
}
static void pg_help(uint32_t text)
{
    uint32_t bar = prompt_bar(), sink = rd(0xD5A1E0u), args[3] = {0, 0xBAA3B0u /* PB_RepeatHelpText */, text};
    if (!bar || !sink) return;
    void_call_guest_this(0x004DAC10u, bar, 0, NULL);
    void_call_guest_this(MEM32(MEM32(sink) + 4), sink, 3, args);
}
/* The sound wave and the bar under the slider have no names of their own; the player numbers such clips. */
static void pg_unnamed(int wave, int bar)
{
    for (int i = 0, found = 0; i < 600 && found < 2; ++i) {
        char path[64], clip[48]; snprintf(clip, sizeof clip, OM "instance%d", i); snprintf(path, sizeof path, "%s._width", clip);
        double w = gfx_number(pg.board, path, -1); if (w < 400 || w > 700) continue;
        snprintf(path, sizeof path, "%s._height", clip);
        double h = gfx_number(pg.board, path, -1); if (h < 10 || h > 350 || (h > 80 && h < 150)) continue;
        gfx_show(pg.board, clip, h > 150 ? wave : bar); ++found;
        if (ui_debug > 0) void_log("[pages] unnamed clip %s, %.0f x %.0f", clip, w, h);
    }
}
static void pg_hide_board(void) { for (unsigned i = 0; i < sizeof pg_board_clips / sizeof *pg_board_clips; ++i) gfx_show(pg.board, pg_board_clips[i], 0); }
/* The text of a value; the resolution is the size of the picture: "1936 x 864 (80 %)", "AUTOMATIC (2424 x 1080)". */
static const char *pg_value(const pg_item *it)
{
    extern void ss_scene_chosen(int *w, int *h);
    static char text[128];
    if (strcmp(it->key, "render_scale")) return it->value;
    int w, h, n = (int)strcspn(it->value, "("); ss_scene_chosen(&w, &h);
    while (n > 0 && it->value[n - 1] == ' ') --n;
    if (it->value[0] >= '0' && it->value[0] <= '9') snprintf(text, sizeof text, "%d x %d (%.*s)", w, h, n, it->value);
    else snprintf(text, sizeof text, "%.*s (%d x %d)", n, it->value, w, h);
    return text;
}
static void pg_board(const char *title, const pg_item *it)
{
    const char *frame = "music"; int wave = 0, pad = 0;
    if (it && !strcmp(it->key, "graphics_quality")) frame = "gfxquality";
    else if (it && !strcmp(it->section, "picture")) frame = "resolution";
    else if (it && !strcmp(it->section, "sound")) wave = 1;
    else if (it && !strcmp(it->section, "controls")) pad = 1;
    int slider = it && it->type == IT_VALUE && it->count > 1;
    gfx_frame(pg.board, "mc_optionsMain", frame);
    if (!strcmp(frame, "music")) { pg_unnamed(wave, slider); gfx_set_text(pg.board, OM "txt_splitscreen.text", ""); }
    else if (!strcmp(frame, "resolution")) { gfx_set_text(pg.board, OM "txt_brightnessBody.text", ""); gfx_set_text(pg.board, OM "mc_resolutionOption.txt_brightness.text", ""); }
    else gfx_set_text(pg.board, OM "mc_quality.txt_brightness.text", "");
    gfx_show(pg.board, OM "mc_Slider", 0);
    gfx_show(pg.board, OM "ssPad", pad);
    gfx_sub(pg.board, OM "ssTitle", "_y", (strcmp(frame, "gfxquality") ? 36 : 20) - 42.6); /* those four pictures reach higher */
    gfx_show(pg.board, OM "ssTitle", 1); gfx_label(pg.board, OM "ssTitle.txt_brightness", title); gfx_set_number(pg.board, OM "ssTitle.txt_brightness.textColor", 0xFFFFFF);
    int type = it ? it->type : IT_ACTION;
    gfx_show(pg.board, OM "ssValue", type != IT_BOOL);
    gfx_label(pg.board, OM "ssValue.txt_brightness", it ? pg_value(it) : "");
    gfx_show(pg.board, OM "ssSlider", slider);
    if (slider) gfx_set_number(pg.board, OM "ssSlider.mc_Marker._x", -10 + 348.0 * it->pos / (it->count - 1));
    gfx_show(pg.board, OM "ssOn", type == IT_BOOL); gfx_show(pg.board, OM "ssOff", type == IT_BOOL);
    if (type == IT_BOOL) { gfx_frame(pg.board, OM "ssOn", it->pos ? "selected" : "deselected"); gfx_frame(pg.board, OM "ssOff", it->pos ? "deselected" : "selected"); }
}
static void pg_row(int i, const char *text, int selected, int more)
{
    char name[16], field[48]; snprintf(name, sizeof name, "ssRow%d", i);
    gfx_show(pg.poster, name, text != NULL);
    if (!text) return;
    gfx_frame(pg.poster, name, selected ? "selected" : "deselected");
    snprintf(field, sizeof field, "%s.txt_vsyncTitle", name); gfx_label(pg.poster, field, text);
    gfx_sub(pg.poster, name, "_alpha", more && !selected ? 40 : 100); /* a dim row at an end: the list goes on */
}
/* Two sections of the game's own list show and change a row of the option table: the port decides both (the quality
 * tier is pinned at the start, d3d9_device.c). They are not repeated on the page "Port settings". */
static int pg_taken(int section)
{
    static const char *const keys[2] = {"render_scale", "graphics_quality"};
    if (section == 0 || section == 1) for (int i = 0; i < pg_count; ++i) if (!strcmp(pg_items[i].key, keys[section])) return i;
    return -1;
}
static int pg_item_now(void) /* the option on the board: the focused row of a page or the section of the list */
{
    if (pg.page) return pg.n ? pg.list[pg.focus[pg.page] < pg.n ? pg.focus[pg.page] : 0] : -1;
    return pg.screen ? pg_taken((int)rd(pg.screen + 416)) : -1;
}
/* The rows of the open page and the eight of them that are on the screen, with one more in sight beyond the focus. */
static void pg_layout(void)
{
    int p = pg.page, *f = &pg.focus[p], *top = &pg.top[p];
    pg.dirty = 0; pg.list_drawn = -1; pg.n = 0;
    for (int i = 0; i < pg_count; ++i) if (pg_items[i].page == p && !(pg.view ? !strcmp(pg_items[i].key, "game_keys") : i == pg_taken(0) || i == pg_taken(1))) pg.list[pg.n++] = i;
    if (*f >= pg.n) *f = pg.n - 1;
    if (*f < 0) *f = 0;
    if (*top > *f - (*f > 0)) *top = *f - (*f > 0);
    if (*top < *f + (*f < pg.n - 1) - PG_ROWS + 1) *top = *f + (*f < pg.n - 1) - PG_ROWS + 1;
    if (*top > pg.n - PG_ROWS) *top = pg.n - PG_ROWS;
    if (*top < 0) *top = 0;
}
static void pg_draw(void)
{
    pg_layout();
    int p = pg.page, *f = &pg.focus[p], *top = &pg.top[p];
    for (int i = 0; i < 7; ++i) gfx_show(pg.poster, pg_own_rows[i], 0);
    gfx_label(pg.poster, "txt_trackName", pg_titles[p]);
    for (int i = 0; i < PG_ROWS; ++i) {
        int k = *top + i;
        pg_row(i, k < pg.n ? pg_items[pg.list[k]].name : NULL, k == *f, (i == 0 && *top > 0) || (i == PG_ROWS - 1 && k < pg.n - 1));
    }
    if (!pg.n) return;
    const pg_item *it = &pg_items[pg.list[*f]];
    pg_board(it->title, it);
    pg_prompts(pg_titles[p], it->type == IT_ACTION);
    if (strcmp(pg.help, it->hint) || !pg.help[0]) pg_help(pg_string(it->hint[0] ? it->hint : " ")); /* an empty text would leave the last one */
    snprintf(pg.help, sizeof pg.help, "%s", it->hint);
}
/* The game's own list with the port's row at the end. */
static void pg_draw_list(uint32_t screen)
{
    int section = (int)rd(screen + 416), taken = pg_taken(section);
    if (pg.list_drawn == section && !(taken >= 0 && pg.dirty)) return;
    int before = pg.list_drawn; pg.list_drawn = section; pg.dirty = 0;
    if (before < 0) {
        for (int i = 0; i < 7; ++i) gfx_show(pg.poster, pg_own_rows[i], 1);
        for (int i = 0; i < PG_ROWS - 1; ++i) pg_row(i, NULL, 0, 0);
        gfx_label(pg.poster, "txt_trackName", pg.header);
    }
    pg_row(PG_ROWS - 1, pg_titles[PG_PORT], section == PG_ENTRY, 0);
    if (section == PG_ENTRY) { gfx_invoke(pg.poster, "SetActive", 0, "vsync", NULL); pg_board(pg_titles[PG_PORT], NULL); pg_prompts(pg.header, 1); pg_help(pg_string(pg_about)); return; }
    if (before != section && (before < 0 || before == PG_ENTRY || pg_taken(before) >= 0)) {
        pg_hide_board(); gfx_show(pg.board, OM "mc_Slider", 1);
        void_call_guest_this(0x00471490u, screen, 0, NULL);
        void_call_guest_this(0x00456DA0u, screen, 0, NULL);
    }
    if (taken < 0) return;
    pg_board(pg_items[taken].title, &pg_items[taken]);
    if (before != section) pg_help(pg_string(pg_items[taken].hint));
}

/* ------------------------------------------------ input */
static void pg_step(int item, int dir);
static void pg_open(int page)
{
    pg.page = page; pg.dirty = 1; pg.help[0] = 0; pg_event(OP_SHOW, page, 0);
    void_log("[pages] open %d", page);
}
static void pg_list_focus(uint32_t screen, int section)
{
    int now = (int)rd(screen + 416), pad = MEM8(screen + 508) != 0;
    if (section == now || section < 0 || section > 7 || (section == 7 && !pad)) return;
    MEM32(screen + 420) = (uint32_t)now; MEM32(screen + 416) = (uint32_t)section;
    if (section != PG_ENTRY) {
        void_call_guest_this(0x00471490u, screen, 0, NULL);
        uint32_t id = (uint32_t)section;
        pg_help(void_call_guest_this(0x0041B160u, 0xD62D90u, 1, &id));
    }
}
static void pg_leave(void)
{
    pg_sound("Menu/Menu/PromptBack");
    if (pg.page == PG_EXTRAS) { pg.page = PG_PORT; pg.dirty = 1; return; }
    if (!pg.from_menu) { pg.page = PG_NONE; pg.list_drawn = -1; pg.dirty = 1; return; }
    void_call_guest_this(0x00451AD0u, rd(P_FRONTEND), 0, NULL); /* the page stays until the screen is gone */
}
static void pg_activate(int item)
{
    const pg_item *it = &pg_items[item];
    if (it->type != IT_ACTION) { pg_sound("Menu/Menu/PromptSelect"); pg_event(OP_STEP, item, 1); return; }
    pg_sound("Menu/Menu/PromptSelect");
    if (!strcmp(it->key, "extras")) pg_open(PG_EXTRAS);
    else if (!strcmp(it->key, "game_keys")) {
        uint32_t args[2] = {56, 0}; pg.want = pg.page;
        void_call_guest_this(0x00451CC0u, rd(P_FRONTEND), 2, args);
    } else pg_event(OP_OPEN, item, 0);
}
static void pg_step(int item, int dir)
{
    const pg_item *it = &pg_items[item];
    if (it->type == IT_ACTION) return;
    if (it->type == IT_BOOL && it->pos == (dir > 0)) return; /* left is off, right is on, as in the game */
    pg_sound("FrontEndMenu/Menu/Volume_slider");
    pg_event(OP_STEP, item, dir > 0);
}
static void pg_focus(int row)
{
    if (row < 0 || row >= pg.n || row == pg.focus[pg.page]) return;
    pg_sound(row > pg.focus[pg.page] ? "Menu/Menu/Menu_down" : "Menu/Menu/Menu_up");
    pg.focus[pg.page] = row; pg.dirty = 1;
}
/* A swipe stops at the ends of the list, a key goes round. */
static int pg_at_end(int forward) { return pg.page && pg.n && pg.focus[pg.page] == (forward ? pg.n - 1 : 0); }
static int pg_screen(uint32_t screen) { return screen && rd(screen) == V_OPTIONS && pg.made && pg.screen == screen; }
static int pg_active(uint32_t screen) { return pg.page && pg_screen(screen); }

static uint32_t pg_buttons(uint32_t mask)
{
    if (mask & (UI_B | 512)) { pg_leave(); return 0; }
    if (!pg.n) return 0;
    int f = pg.focus[pg.page], item = pg.list[f < pg.n ? f : 0];
    if (mask & UI_UP) pg_focus(f ? f - 1 : pg.n - 1);
    else if (mask & UI_DOWN) pg_focus(f < pg.n - 1 ? f + 1 : 0);
    else if (mask & UI_LEFT) pg_step(item, -1);
    else if (mask & UI_RIGHT) pg_step(item, 1);
    else if (mask & (UI_A | UI_START)) pg_activate(item);
    return 0;
}

/* Once per frame, after touch: `mask` = the buttons of this frame. Returns those the game may still see. */
static uint32_t pg_frame(uint32_t receiver_screen, uint32_t mask)
{
    prompt_help_layout();
    static const int8_t order[8] = {0, 1, 3, 4, 5, 6, 7, PG_ENTRY};
    uint32_t screens = rd(P_FRONTEND), now = rd(rd(screens + 0xC) + 148), next = rd(rd(screens + 0x10) + 148);
    uint32_t screen = now && rd(now) == V_OPTIONS ? now : next && rd(next) == V_OPTIONS ? next : 0;
    pthread_mutex_lock(&ui_lock);
    if (pg_fresh) {
        memcpy(pg_items, pg_new, sizeof pg_items); pg_count = pg_new_count; pg_fresh = 0; pg.dirty = 1;
        memcpy(pg_titles, pg_titles_new, sizeof pg_titles); memcpy(pg_about, pg_about_new, sizeof pg_about);
    }
    pthread_mutex_unlock(&ui_lock);
    if (!pg_count || pg.view) return mask;
    /* The card "Controls" of the main menu opens the port's page; the game's key list is one row in it. */
    if (receiver_screen && rd(receiver_screen) == V_MAIN && rd(receiver_screen + 144) == 2 && mask & (UI_A | UI_START)) {
        uint32_t accept = 0, menu = screen_menu(receiver_screen, &accept), args[2] = {30, 0};
        if (menu && menu_last(menu) == 7) {
            pg.want = PG_CONTROLS; pg_sound("Menu/Menu/PromptSelect");
            void_call_guest_this(0x00451CC0u, screens, 2, args);
            return 0;
        }
    }
    if (screen != pg.screen) {
        pg.screen = screen; pg.made = pg.open = pg.was_open = 0; pg.page = PG_NONE;
        if (screen) { pg.page = pg.want; pg.from_menu = pg.want == PG_CONTROLS; pg.want = 0; pg.list_drawn = -1; if (pg.page) pg_open(pg.page); }
    }
    if (!screen || !pg_make(screen)) return mask;
    int open = receiver_screen == screen && rd(screen + 144) == 2;
    if (open && !pg.open) { pg.list_drawn = -1; pg.dirty = pg.was_open = 1; pg.help[0] = 0; } /* the screen writes its own title when it is there */
    pg.open = open;
    /* Not while the screen goes: prompts written then start the prompt bar again, and the game waits 10 s for its end. */
    if (open || !pg.was_open) { if (!pg.page) pg_draw_list(screen); else if (pg.dirty) pg_draw(); }
    if (!open || !mask) return mask;
    if (!pg.page) {
        int section = (int)rd(screen + 416), at = 0, count = 8;
        if (mask & (UI_UP | UI_DOWN)) {
            for (int i = 0; i < 8; ++i) if (order[i] == section) at = i;
            int to = at;
            do to = (to + (mask & UI_UP ? count - 1 : 1)) % count; while (order[to] == 7 && !MEM8(screen + 508));
            pg_sound(mask & UI_UP ? "Menu/Menu/Menu_up" : "Menu/Menu/Menu_down");
            pg_list_focus(screen, order[to]); pg_draw_list(screen);
            return 0;
        }
        int taken = pg_taken(section);
        if (taken >= 0 && mask & (UI_LEFT | UI_RIGHT)) { pg_step(taken, mask & UI_RIGHT ? 1 : -1); return 0; }
        if (section != PG_ENTRY || mask & (UI_B | 512)) return mask;
        if (mask & (UI_A | UI_START)) { pg_sound("Menu/Menu/PromptSelect"); pg.from_menu = 0; pg_open(PG_PORT); }
        return 0;
    }
    return pg_buttons(mask);
}

/* ------------------------------------------------ touch */
enum { PT_NONE, PT_ROW, PT_SLIDER, PT_BACK, PT_ON, PT_OPEN, PT_ENTRY };
static int pg_pick(uint32_t screen, float nx, float ny, ui_map *map, int *row)
{
    ui_map poster, board; int have = options_boards(screen, &poster, &board), ring_best = 9; double x, y;
    *row = -1;
    if (pg.page && have & 1) for (int i = 0; i < PG_ROWS && pg.top[pg.page] + i < pg.n; ++i) {
        char clip[16]; snprintf(clip, sizeof clip, "ssRow%d", i);
        int ring = clip_ring(&poster, clip, nx, ny, 3);
        if (ring >= 0 && ring < ring_best) { ring_best = ring; *row = pg.top[pg.page] + i; }
    }
    if (*row >= 0) return PT_ROW;
    int item = pg_item_now();
    if (!(have & 2) || item < 0 || !map_point(&board, nx, ny, &x, &y) || x < 0 || x > 1024 || y < 0 || y > 540) return PT_NONE;
    const pg_item *it = &pg_items[item];
    if (it->type == IT_ACTION) return PT_OPEN;
    if (it->type == IT_VALUE && it->count > 1 && clip_ring(&board, OM "ssSlider", nx, ny, 5) >= 0) { *map = board; return PT_SLIDER; }
    return x < 512 ? PT_BACK : PT_ON;
}
static void pg_slide(const ui_map *map, float nx, float ny)
{
    int item = pg_item_now(); if (item < 0) return;
    pg_item *it = &pg_items[item]; float v = slider_value(map, nx, ny);
    if (it->type != IT_VALUE || it->count < 2 || v < 0) return;
    int to = (int)lrintf(v * (float)(it->count - 1));
    if (to == it->pos) return;
    it->pos = to; pg_event(OP_SET, item, to); pg_sound("FrontEndMenu/Menu/Volume_slider");
    gfx_set_number(pg.board, OM "ssSlider.mc_Marker._x", -10 + 348.0 * to / (it->count - 1));
}
static int pg_opens(const pg_item *it) /* a tap on the row opens something at once; what acts at once waits for a tap on the board */
{
    return it->type == IT_ACTION && strcmp(it->key, "restart") && strcmp(it->key, "tilt_calibrate");
}
static void pg_tap(int kind, int row)
{
    int item = pg_item_now(); if (item < 0) return;
    switch (kind) {
    case PT_ROW: pg_focus(row); if (row < pg.n && pg_opens(&pg_items[pg.list[row]])) pg_activate(pg.list[row]); break;
    case PT_BACK: pg_step(item, -1); break;
    case PT_ON: pg_step(item, 1); break;
    case PT_OPEN: pg_activate(item); break;
    }
}
