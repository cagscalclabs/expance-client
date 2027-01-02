#include "render.h"
#include "assets.h"
#include "game.h"
#include "input.h"
#include "net.h"
#include "proto.h"
#include "shipyard.h"
#include "splash_art.h"
#include "sprites.h"
#include "util.h"
#ifdef EXPANCE_VERIFY_REDRAW
#include <debug.h>
#endif

#include <math.h>
#include <stddef.h>
#include <string.h>

#include <graphx.h>

#define STR_(x) #x
#define XSTR(x) STR_(x)

/* ---- palette -------------------------------------------------------- */
enum {
    C_SPACE = 0,
    C_WHITE,
    C_DIM,
    C_GREY,
    C_YELLOW,
    C_ORANGE,
    C_RED,
    C_GREEN,
    C_CYAN,
    C_BLUE,
    C_PURPLE,
    C_PANEL,
    C_DKRED,
    C_DKGREEN,
    C_BROWN,
    C_PINK,
    C_DKBLUE,
    C_DKCYAN,
    C_LTBLUE,
    C_DKPURPLE,
    C_COUNT,
    C_TRANSPARENT = 255,
};

static const uint8_t palette_rgb[C_COUNT][3] = {
    {0, 0, 10},      /* SPACE */
    {255, 255, 255}, /* WHITE */
    {70, 74, 96},    /* DIM */
    {150, 156, 176}, /* GREY */
    {255, 224, 72},  /* YELLOW */
    {255, 140, 24},  /* ORANGE */
    {240, 48, 48},   /* RED */
    {72, 224, 104},  /* GREEN */
    {96, 208, 255},  /* CYAN */
    {48, 96, 220},   /* BLUE */
    {150, 72, 220},  /* PURPLE */
    {12, 20, 48},    /* PANEL */
    {110, 16, 24},   /* DKRED */
    {24, 96, 48},    /* DKGREEN */
    {140, 96, 56},   /* BROWN */
    {230, 96, 200},  /* PINK */
    {16, 36, 88},    /* DKBLUE */
    {24, 96, 128},   /* DKCYAN */
    {150, 200, 255}, /* LTBLUE */
    {60, 24, 96},    /* DKPURPLE */
};

/* VIEW_W x VIEW_H (proto.h) is the server-rendered viewport; HUD below. */
#define VIEW_CX  (VIEW_W / 2)
#define VIEW_CY  (VIEW_H / 2)
#define HUD_Y    VIEW_H

/* ---- starfield ------------------------------------------------------ */
#define NSTARS 56
typedef struct {
    uint16_t x;
    uint8_t  y;
    uint8_t  layer; /* 0 far .. 2 near */
} star_t;

static star_t stars[NSTARS];
static uint16_t stars_seed;
static bool stars_valid;


static void stars_build(uint16_t seed)
{
    rng16_t r;
    uint8_t i;
    rng16_seed(&r, seed);
    for (i = 0; i < NSTARS; i++) {
        stars[i].x = (uint16_t)(rng16_next(&r) % 320u);
        stars[i].y = (uint8_t)(rng16_next(&r) % VIEW_H);
        stars[i].layer = (uint8_t)(rng16_next(&r) % 3u);
    }
    stars_seed = seed;
    stars_valid = true;
}

static void draw_starfield(uint16_t seed, int16_t cx, int16_t cy, uint8_t h)
{
    static const uint8_t layer_color[3] = {C_DIM, C_GREY, C_WHITE};
    uint8_t i;

    if (!stars_valid || seed != stars_seed)
        stars_build(seed);
    for (i = 0; i < NSTARS; i++) {
        const star_t *s = &stars[i];
        /* Parallax: far layers scroll slower than the 1:8 world scale. */
        uint8_t shift = (uint8_t)(6 - s->layer);
        int24_t x = ((int24_t)s->x - (cx >> shift)) % 320;
        int24_t y = ((int24_t)s->y - (cy >> shift)) % (int24_t)h;
        if (x < 0) x += 320;
        if (y < 0) y += h;
        gfx_SetColor(layer_color[s->layer]);
        gfx_SetPixel((uint24_t)x, (uint8_t)y);
        if (s->layer == 2 && (i & 3) == 0 && x < 319)
            gfx_SetPixel((uint24_t)x + 1, (uint8_t)y);
    }
}

/* ---- tiles -----------------------------------------------------------
 * The flight view is tracked in 16 x 16 tiles (20 columns x 12 rows, one
 * bit per tile). Each buffer remembers the VIEW ops it last drew and a hash
 * of the overlays drawn over them; a play frame only clears and redraws the
 * tiles where those differ (see render_play). */
#define DT_SHIFT 4
#define DT_ROWS  (VIEW_H >> DT_SHIFT)          /* 12 */
#define DT_ALL   ((1u << (VIEW_W >> DT_SHIFT)) - 1u)   /* 20 columns */
typedef unsigned int tmask_t[DT_ROWS];         /* bit c = tile column c */
static unsigned int *mark;                     /* dirty() records here, or NULL */
static bool measuring;                         /* overlays: hash + mark, no drawing */
static unsigned ovl_h;                         /* overlay hash being built */
static uint8_t draw_buf;                       /* which buffer is being drawn (0/1) */

/* per buffer: the VIEW ops last drawn there and the overlays over them */
/* frame_begin invalidates both flight buffers before the map or
 * shipyard borrows their storage. Both other users invalidate the chart. */
#define SY_STAT_MAX 8
typedef struct {
    int x, y;
    unsigned radius;
    float distance;
    bool visible, have_distance;
} chart_body_t;

static union {
    uint8_t ops[2][VIEW_BUF];
    char items[SY_STAT_MAX][20];
    struct {
        int32_t x, y, z;
        uint8_t zoom;
        float scale;
        chart_body_t bodies[PROTO_MAX_BODIES];
    } chart;
} cache;
static uint16_t vc_len[2];
static uint8_t  vc_count[2];
static bool     vc_valid[2];
static struct { uint16_t w, h; } vc_size[2][SPRITE_SLOTS];     /* the sprites' as drawn there; w 0: not drawn */
static unsigned ovl_hash[2];
static tmask_t  ovl_tiles[2];

/* One more byte into a 24-bit hash: h x 257 + b. (Rotate and xor let small
 * changes of two neighbours cancel out: a blip on the radar stayed put.) */
#define MIX(h, b) ((h) += ((h) << 8) + (unsigned)(b))

/* The tile columns from that of x0 to that of x1 (0..VIEW_W - 1), as bits; the
 * tile row of y. Hundreds of times a frame: no shifts by a variable, which the
 * eZ80 does a bit at a time in a library call. */
#define DT_COL(x) ((uint8_t)((unsigned)((x) << (8 - DT_SHIFT)) >> 8))
#define DT_ROW(y) ((uint8_t)((uint8_t)(y) >> DT_SHIFT))
static const unsigned int upto_col[21] = {
    0, 0x1, 0x3, 0x7, 0xF, 0x1F, 0x3F, 0x7F, 0xFF, 0x1FF, 0x3FF, 0x7FF, 0xFFF, 0x1FFF,
    0x3FFF, 0x7FFF, 0xFFFF, 0x1FFFF, 0x3FFFF, 0x7FFFF, 0xFFFFF };
static inline unsigned int tile_cols(int x0, int x1)
{
    return upto_col[DT_COL(x1) + 1] & ~upto_col[DT_COL(x0)];
}

/* Mark the box (x0, y0)-(x1, y1), inclusive, in the mask m. */
static void tiles_add(unsigned int *m, int x0, int y0, int x1, int y1)
{
    unsigned int bits;
    uint8_t r, last;
    if (x1 < 0 || y1 < 0 || x0 >= VIEW_W || y0 >= VIEW_H || x1 < x0 || y1 < y0)
        return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= VIEW_W) x1 = VIEW_W - 1;
    if (y1 >= VIEW_H) y1 = VIEW_H - 1;
    bits = tile_cols(x0, x1);
    last = DT_ROW(y1);
    for (r = DT_ROW(y0), m += r; r <= last; r++)
        *m++ |= bits;
}

/* Overlay drawing in a play frame: only what touches these tiles is drawn
 * (the rest is already on screen, unchanged), or everything if NULL. What
 * is drawn joins the set, so a later overlay it overlaps is drawn again on
 * top of it. */
static unsigned int *only;

/* True if the box touches a marked tile of m. */
static bool tiles_hit(const unsigned int *m, int x0, int y0, int x1, int y1)
{
    unsigned int bits;
    uint8_t r, last;
    if (x1 < 0 || y1 < 0 || x0 >= VIEW_W || y0 >= VIEW_H)
        return y0 >= VIEW_H;              /* below the view: not tracked, draw */
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= VIEW_W) x1 = VIEW_W - 1;
    if (y1 >= VIEW_H) y1 = VIEW_H - 1;
    bits = tile_cols(x0, x1);
    last = DT_ROW(y1);
    for (r = DT_ROW(y0), m += r; r <= last; r++)
        if (*m++ & bits)
            return true;
    return false;
}

/* Overlays: record the box while measuring; when drawing, false if it can
 * be skipped. */
static bool dirty(int x0, int y0, int x1, int y1)
{
    if (mark)
        tiles_add(mark, x0, y0, x1, y1);
    if (!only)
        return true;
    if (!tiles_hit(only, x0, y0, x1, y1))
        return false;
    tiles_add(only, x0, y0, x1, y1);
    return true;
}

/* ---- the light of what shines nearby (VIEW's glow) -------------------
 * The view's background colour, and those of the halo round the source, a
 * sprite the server draws in them (PROTOCOL.md). They are palette entries no
 * other sprite uses, set every frame: a change of light repaints nothing. */
static const uint8_t glow_index[GLOW_RINGS + 1] = {33, 61, 75, 89, 117, 131, 145, 173, 187, 201};
static const uint8_t glow_weight[GLOW_RINGS] = {234, 191, 152, 116, 84, 56, 33, 15, 3};     /* /256, innermost first */
static bool glow_on, glow_drawn[2];          /* now; what each buffer holds */

/* A palette value for a dim colour. The screen has 32 steps of red and blue
 * and 64 of green: simply cut to those, one ring comes out greenish and the
 * next reddish. So the brightest part is put on a step first, the others are
 * scaled with it, and all are rounded, green to its finer step (bit 15). */
static uint16_t glow_1555(const uint8_t *rgb)
{
    uint8_t top = rgb[0], k, c[3];
    unsigned int step;
    if (rgb[1] > top) top = rgb[1];
    if (rgb[2] > top) top = rgb[2];
    step = (top + 4u) & ~7u;
    if (step > 248u)
        step = 248u;
    for (k = 0; k < 3; k++)
        c[k] = top ? (uint8_t)((rgb[k] * step + top / 2) / top) : 0;
    c[1] = (uint8_t)((c[1] + 2u) >> 2);
    return (uint16_t)(((c[1] & 1u) << 15) | (((c[0] + 4u) >> 3) << 10) |
                      ((unsigned)(c[1] >> 1) << 5) | ((c[2] + 4u) >> 3));
}

static void glow_palette(void)
{
    const glow_t *g = &world.view_glow;
    uint8_t i, k, c[3];
    if (!glow_on)
        return;
    gfx_palette[glow_index[0]] = glow_1555(g->ambient);
    for (i = 0; i < GLOW_RINGS; i++) {
        for (k = 0; k < 3; k++)
            c[k] = (uint8_t)(g->ambient[k] +
                             ((g->core[k] - g->ambient[k]) * (int)glow_weight[i]) / 256);
        gfx_palette[glow_index[i + 1]] = glow_1555(c);
    }
}

/* Clear the whole view to its background. */
static void clear_view(void)
{
    gfx_SetColor(glow_on ? glow_index[0] : C_SPACE);
    gfx_FillRectangle_NoClip(0, 0, VIEW_W, HUD_Y);
}

/* Fill the marked tiles with the background. */
static void clear_tiles(const unsigned int *m)
{
    uint8_t r, c, c0;
    gfx_SetColor(glow_on ? glow_index[0] : C_SPACE);
    for (r = 0; r < DT_ROWS; r++) {
        unsigned int b = m[r];
        if (b == DT_ALL) {
            gfx_FillRectangle_NoClip(0, (uint8_t)(r << DT_SHIFT), VIEW_W, 1u << DT_SHIFT);
            continue;
        }
        for (c = 0; b; ) {
            while (!(b & 1u)) {
                b >>= 1;
                c++;
            }
            c0 = c;
            while (b & 1u) {
                b >>= 1;
                c++;
            }
            gfx_FillRectangle_NoClip((unsigned)c0 << DT_SHIFT, (uint8_t)(r << DT_SHIFT),
                                     (unsigned)(c - c0) << DT_SHIFT, 1u << DT_SHIFT);
        }
    }
}

/* ---- text helpers --------------------------------------------------- */

/* A full screen can take 100 ms or more to draw. Serviced once a frame, lwIP
 * then falls behind what the server sends, and every answer comes later than
 * the last. So pump again in the middle of a slow frame (a pump costs ms: not
 * in a quick one). It only fills the RX ring: what is being drawn stays. */
#define KEEP_UP_MS 70u
static void keep_up(void)
{
    static uint8_t skip;
    if (++skip & 3)
        return;                      /* (asking the time is a division in lwIP) */
    if (net_pump_due(KEEP_UP_MS)) {
        net_pump();
        input_sample();
    }
}

void text_blit(const char *s, uint8_t *dst, uint8_t color, const uint8_t *font);  /* text_blit.s */
static const uint8_t *font;
static uint8_t text_size = 1;

static void text_scale(uint8_t n)
{
    text_size = n;
    gfx_SetTextScale(n, n);
}

static void text_width(const char *s, int x, int y, uint8_t color, int width)
{
    if (measuring) {
        const char *q;
        MIX(ovl_h, (unsigned)x);
        MIX(ovl_h, (unsigned)y);
        MIX(ovl_h, color);
        for (q = s; *q; q++)
            MIX(ovl_h, (uint8_t)*q);
        dirty(x, y, x + width, y + 15);
        return;
    }
    if (only && !dirty(x, y, x + width, y + 15))
        return;
    if (text_size == 1) {
        text_blit(s, &gfx_vbuffer[y][x], color, font);
    } else {
        gfx_SetTextFGColor(color);
        gfx_PrintStringXY(s, x, y);
    }
    keep_up();
}

static void text(const char *s, int x, int y, uint8_t color)
{
    text_width(s, x, y, color, measuring || only ? (int)gfx_GetStringWidth(s) : 0);
}

static void text_center(const char *s, int y, uint8_t color)
{
    text(s, (int)(160 - gfx_GetStringWidth(s) / 2), y, color);
}

/* Centered text word-wrapped to the 40-column screen width; returns the
 * number of rows drawn. Text is drawn unclipped (graphx default), so a
 * string wider than the screen would start at a negative x and smear across
 * rows; server-supplied text (REJECT reason, up to PROTO_TEXT_MAX chars)
 * must go through here. */
#define TEXT_COLS 40
static uint8_t text_center_wrap(const char *s, int y, uint8_t color, uint8_t max_rows)
{
    char line[TEXT_COLS + 1];
    size_t len = strlen(s);
    uint8_t rows = 0;

    while (len && rows < max_rows) {
        size_t n = len > TEXT_COLS ? TEXT_COLS : len;
        if (len > TEXT_COLS) {
            size_t cut = n;
            while (cut > TEXT_COLS / 2 && s[cut] != ' ')
                cut--;
            if (s[cut] == ' ')
                n = cut;
        }
        memcpy(line, s, n);
        line[n] = '\0';
        text_center(line, y + rows * 10, color);
        rows++;
        s += n;
        len -= n;
        while (len && *s == ' ') {
            s++;
            len--;
        }
    }
    return rows;
}

/* Left-aligned text word-wrapped to cols columns (8 px font). */
static uint8_t text_wrap(const char *s, int x, int y, uint8_t cols, uint8_t color,
                         uint8_t max_rows)
{
    char line[TEXT_COLS + 1];
    size_t len = strlen(s);
    uint8_t rows = 0;

    if (cols > TEXT_COLS)
        cols = TEXT_COLS;
    while (len && rows < max_rows) {
        size_t n = len > cols ? cols : len;
        if (len > cols) {
            size_t cut = n;
            while (cut > cols / 2 && s[cut] != ' ')
                cut--;
            if (s[cut] == ' ')
                n = cut;
        }
        memcpy(line, s, n);
        line[n] = '\0';
        text(line, x, y + rows * 10, color);
        rows++;
        s += n;
        len -= n;
        while (len && *s == ' ') {
            s++;
            len--;
        }
    }
    return rows;
}

/* The flight HUD (y >= HUD_Y) is redrawn only where what it shows changes:
 * each of the two screen buffers remembers what is there (HUD_SIG_*, 0:
 * something else) and the signature of each part. Any other screen
 * invalidates both. */
enum { HP_SHIP, HP_WEAPONS, HP_SPEED, HP_ENERGY, HP_STATUS, HP_N };
static uint8_t  hud_sig[2];
static unsigned hud_part[2][HP_N];
static uint32_t radar_sig[2];
#define RADAR_X 287
#define RADAR_Y (HUD_Y + 24)
#define RADAR_R 21
static void frame_begin(void)
{
    text_scale(1);
    gfx_FillScreen(C_SPACE);
    hud_sig[0] = hud_sig[1] = 0;
    radar_sig[0] = radar_sig[1] = 0;
    vc_valid[0] = vc_valid[1] = false;
}

/* The title screen's art borrows palette slots SPLASH_PAL_FIRST.. (part of
 * the art palette); the first other screen shown puts them back. */
static uint16_t splash_saved[SPLASH_PAL_COUNT];
static bool splash_pal_on, splash_frame;

static void splash_palette(bool on)
{
    uint8_t i;
    if (on == splash_pal_on)
        return;
    for (i = 0; i < SPLASH_PAL_COUNT; i++) {
        uint16_t *c = &gfx_palette[SPLASH_PAL_FIRST + i];
        if (on) {
            splash_saved[i] = *c;
            *c = gfx_RGBTo1555(splash_pal[i][0], splash_pal[i][1], splash_pal[i][2]);
        } else {
            *c = splash_saved[i];
        }
    }
    splash_pal_on = on;
}

static void frame_end(void)
{
    gfx_SwapDraw();
    draw_buf ^= 1;
    if (!splash_frame)
        splash_palette(false);
    splash_frame = false;
}

/* The panel's blue, shifted: entries of the art palette the server leaves to
 * the client (1.41). */
#define C_TINT_OK   47
#define C_TINT_DMG  103
#define C_TINT_HOT  159
#define C_TINT_DEAD 215

static void tint_palette(void)
{
    gfx_palette[C_TINT_OK] = gfx_RGBTo1555(10, 44, 52);
    gfx_palette[C_TINT_DMG] = gfx_RGBTo1555(66, 40, 36);
    gfx_palette[C_TINT_HOT] = gfx_RGBTo1555(64, 60, 32);
    gfx_palette[C_TINT_DEAD] = gfx_RGBTo1555(60, 12, 36);
}

void render_init(void)
{
    uint8_t i;
    _Static_assert(C_COUNT == 20, "sprite palette starts at 20");
    gfx_Begin();
    unsigned k;
    for (i = 0; i < C_COUNT; i++)
        gfx_palette[i] = gfx_RGBTo1555(palette_rgb[i][0], palette_rgb[i][1],
                                       palette_rgb[i][2]);
    /* sprite colours (PROTOCOL.md VIEW): a 6x6x6 cube, then 20 greys */
    for (k = 0; k < 216; k++)
        gfx_palette[C_COUNT + k] = gfx_RGBTo1555((uint8_t)(51 * (k / 36)),
                                                 (uint8_t)(51 * (k / 6 % 6)),
                                                 (uint8_t)(51 * (k % 6)));
    for (k = 0; k < 20; k++)
        gfx_palette[236 + k] = gfx_RGBTo1555((uint8_t)(12 + 12 * k), (uint8_t)(12 + 12 * k),
                                             (uint8_t)(12 + 12 * k));
    tint_palette();
    gfx_SetDrawBuffer();
    gfx_SetTextBGColor(C_TRANSPARENT);
    gfx_SetTextTransparentColor(C_TRANSPARENT);
    gfx_SetMonospaceFont(8);
    font = gfx_SetCharData(0, NULL);
    gfx_FillScreen(C_SPACE);
    gfx_SwapDraw();
}

void render_end(void)
{
    gfx_End();
}

/* ---- vector shapes -------------------------------------------------- */

/* Local coordinates, nose along +x. */
static const int8_t shape_dart[] = {11, 0, -7, -7, -3, 0, -7, 7};
static const int8_t shape_vex[] = {9, -2, 2, -9, -7, -6, -3, 0, -7, 6, 2, 9, 9, 2, 3, 0};
static const int8_t shape_hauler[] = {8, -3, 8, 3, 4, 5, -8, 5, -8, -5, 4, -5};

static int16_t pts_x[8], pts_y[8];

static uint8_t transform(const int8_t *shape, uint8_t n, int sx, int sy, uint8_t h)
{
    int16_t c = icos8(h), s = isin8(h);
    uint8_t i;
    for (i = 0; i < n; i++) {
        int16_t lx = shape[i * 2], ly = shape[i * 2 + 1];
        pts_x[i] = (int16_t)(sx + ((lx * c - ly * s) >> 7));
        pts_y[i] = (int16_t)(sy + ((lx * s + ly * c) >> 7));
    }
    return n;
}

static void outline(uint8_t n, uint8_t color)
{
    uint8_t i;
    gfx_SetColor(color);
    for (i = 0; i < n; i++) {
        uint8_t j = (uint8_t)((i + 1) % n);
        gfx_Line(pts_x[i], pts_y[i], pts_x[j], pts_y[j]);
    }
}

/* Triangle fan from point 0 (fine for the star-shaped hulls used here). */
static void fill_fan(uint8_t n, uint8_t color)
{
    uint8_t i;
    gfx_SetColor(color);
    for (i = 1; i + 1 < n; i++)
        gfx_FillTriangle(pts_x[0], pts_y[0], pts_x[i], pts_y[i],
                         pts_x[i + 1], pts_y[i + 1]);
}

static void draw_ship(uint8_t kind, int x, int y, uint8_t heading, bool self,
                      bool thrust, uint32_t now)
{
    uint8_t n;
    switch (kind) {
    case 1: /* player dart */
        if (thrust && (now & 64)) {
            /* engine plume behind the dart */
            int16_t c = icos8(heading), s = isin8(heading);
            gfx_SetColor(C_ORANGE);
            gfx_FillCircle(x - ((c * 7) >> 7), y - ((s * 7) >> 7), 2);
        }
        n = transform(shape_dart, 4, x, y, heading);
        fill_fan(n, self ? C_DKCYAN : C_DKGREEN);
        outline(n, self ? C_CYAN : C_GREEN);
        break;
    case 2: /* Vex */
        n = transform(shape_vex, 8, x, y, heading);
        outline(n, C_RED);
        gfx_SetColor(C_DKRED);
        gfx_FillCircle(x, y, 2);
        gfx_SetColor((now & 256) ? C_ORANGE : C_RED);
        gfx_SetPixel((uint24_t)x, (uint8_t)y);
        break;
    default:
        n = transform(shape_hauler, 6, x, y, heading);
        fill_fan(n, C_BROWN);
        outline(n, C_GREY);
        break;
    }
}

/* ---- log helpers ---------------------------------------------------- */

static uint8_t channel_color(uint8_t ch)
{
    switch (ch) {
    case CHAN_MISSION: return C_YELLOW;
    case CHAN_HAIL:    return C_GREEN;
    case CHAN_ALERT:   return C_ORANGE;
    case LOG_DMG_IN:   return C_RED;
    case LOG_DMG_OUT:  return C_LTBLUE;
    case LOG_CHAT:
    case LOG_CHAT_WEB:
    case LOG_CHAT_OWN: return C_PINK;
    default:           return C_WHITE;
    }
}

/* a chat line's "CALLSIGN:" */
static uint8_t chat_name_color(uint8_t ch)
{
    return ch == LOG_CHAT_WEB ? C_GREEN : ch == LOG_CHAT_OWN ? C_LTBLUE : C_CYAN;
}

/* Faded text over the view: dark grey is lost where space itself is lit. */
#define VIEW_DIM (glow_on ? C_GREY : C_DIM)

/* One log line; a chat line's sender in its own colour when bright. */
static void log_line(const log_line_t *l, int x, int y, bool bright)
{
    char name[PROTO_NAME_MAX + 2];
    uint8_t n = l->name_len;
    text(l->text, x + 1, y + 1, C_SPACE);        /* a shadow: readable over a planet */
    if (!bright || !n || n > PROTO_NAME_MAX + 1) {
        text(l->text, x, y, bright ? channel_color(l->channel) : VIEW_DIM);
        return;
    }
    memcpy(name, l->text, n);
    name[n] = '\0';
    text(name, x, y, chat_name_color(l->channel));
    text(l->text + n, x + 8 * n, y, channel_color(l->channel));
}

static uint8_t newest_msg_first_line(void)
{
    uint8_t i = 0;
    while (i + 1 < LOG_LINES && game_log_line(i + 1)->text[0] &&
           game_log_line(i + 1)->msg == world.log_msg)
        i++;
    return i;
}

/* ---- server-rendered view (VIEW) ------------------------------------ */

#define rd16 proto_i16
#define RADAR_RANGE_M 12000UL       /* CONTACTS radar plot scale (63 = this far) */

/* Distance in metres as "850m", "2.45km", "1234km". */
static char *fmt_range(char *p, uint32_t m)
{
    if (m < 1000u) {
        p = fmt_u32(p, m);
        *p++ = 'm';
    } else if (m < 100000u) {
        uint32_t ten_m = m / 10u;
        p = fmt_u32(p, ten_m / 100u);
        *p++ = '.';
        p = fmt_uint(p, (unsigned)(ten_m % 100u), 2);
        *p++ = 'k';
        *p++ = 'm';
    } else {
        p = fmt_u32(p, m / 1000u);
        *p++ = 'k';
        *p++ = 'm';
    }
    return p;
}

/* "87%", or "ERR" where the reading fails (void space). */
static char *fmt_hull(char *p, uint8_t hull)
{
    if (hull == READ_ERR) {
        memcpy(p, "ERR", 3);
        return p + 3;
    }
    p = fmt_uint(p, hull, 1);
    *p++ = '%';
    return p;
}

/* Target label under the bracket / beside the arrow (an overlay). */
static void target_label(int x, int y)
{
    char buf[24];
    char *p = buf;
    int w;

    if (!world.st.target_id)
        return;
    p = fmt_range(p, world.st.target_range);
    memcpy(p, "  hull ", 7);
    p = fmt_hull(p + 7, world.st.target_hull);
    *p = '\0';
    w = (int)gfx_GetStringWidth(buf);
    if (x - w / 2 < 0) x = w / 2;
    if (x + w / 2 > VIEW_W) x = VIEW_W - w / 2;
    if (y > VIEW_H - 20) y = VIEW_H - 20;      /* clear of the credits line */
    text(buf, x - w / 2, y, C_RED);
}

/* The corners of a target box (its label: target_label). */
static void draw_bracket(int x, int y, uint8_t h, uint8_t color)
{
    int k = h / 3 < 3 ? 3 : h / 3;
    gfx_SetColor(color);
    gfx_HorizLine(x - h, y - h, k);
    gfx_VertLine(x - h, y - h, k);
    gfx_HorizLine(x + h - k + 1, y - h, k);
    gfx_VertLine(x + h, y - h, k);
    gfx_HorizLine(x - h, y + h, k);
    gfx_VertLine(x - h, y + h - k + 1, k);
    gfx_HorizLine(x + h - k + 1, y + h, k);
    gfx_VertLine(x + h, y + h - k + 1, k);
}

static void draw_arrow(uint8_t angle, uint8_t color, bool label)
{
    int16_t c = icos8(angle), s = isin8(angle);
    int x = VIEW_CX + ((c * 138) >> 7), y = VIEW_CY + ((s * 78) >> 7);
    int tx = x + ((c * 9) >> 7), ty = y + ((s * 9) >> 7);
    int lx = x - ((s * 5) >> 7), ly = y + ((c * 5) >> 7);
    int rx = x + ((s * 5) >> 7), ry = y - ((c * 5) >> 7);
    if (measuring) {
        MIX(ovl_h, angle);
        MIX(ovl_h, color);
        dirty(x - 12, y - 12, x + 12, y + 12);
    } else if (dirty(x - 12, y - 12, x + 12, y + 12)) {
        gfx_SetColor(color);
        gfx_FillTriangle(tx, ty, lx, ly, rx, ry);
    }
    if (label)
        target_label(x - ((c * 18) >> 7), y - ((s * 18) >> 7) - 4);
}

static void draw_cross(int x, int y, uint8_t s, uint8_t color)
{
    gfx_SetColor(color);
    gfx_HorizLine(x - s, y, s - 2);
    gfx_HorizLine(x + 3, y, s - 2);
    gfx_VertLine(x, y - s, s - 2);
    gfx_VertLine(x, y + 3, s - 2);
    gfx_SetPixel((uint24_t)x, (uint8_t)y);
}

/* A VIEW's markers: the target's (red or green), and the arrows of the
 * missions and of the other locked ships. */
#define MARKS_MAX (2 + EXTRA_MAX)
typedef struct {
    int      target;             /* offset of its bracket or arrow, or -1 */
    uint8_t  n;
    uint16_t arrow[MARKS_MAX];
} marks_t;

/* Offsets of the ops in a stored VIEW, the arrows left out (they are drawn
 * with the overlays, on top). m->target gets the offset of the target's
 * marker: its label is an overlay either way, being wider than the marker
 * and changing without it. */
static uint8_t view_offsets(const uint8_t *v, uint16_t len, uint8_t count,
                            uint16_t *offs, marks_t *m)
{
    uint16_t pos = 0;
    uint8_t n = 0;
    m->target = -1;
    m->n = 0;
    while (count-- && pos < len) {
        uint8_t sz = proto_op_size(v[pos]);
        if (!sz || pos + 1u + sz > len)
            break;
        if (v[pos] == OP_ARROW || v[pos] == OP_BRACKET) {
            if (v[pos + 1] == C_RED || v[pos + 1] == C_GREEN)
                m->target = (int)pos;
            else if (v[pos] == OP_ARROW && m->n < MARKS_MAX)
                m->arrow[m->n++] = pos;
        }
        if (v[pos] != OP_ARROW)
            offs[n++] = pos;
        pos = (uint16_t)(pos + 1u + sz);
    }
    return n;
}

/* The box an op draws in (inclusive, clamped as the draw clamps), false if
 * it draws nothing. */
static bool op_rect(const uint8_t *p, int *x0, int *y0, int *x1, int *y1)
{
    int x = rd16(p + 2), y = rd16(p + 4), e;
    switch (p[0]) {
    case OP_LINE: {
        int xb = rd16(p + 6), yb = rd16(p + 8);
        *x0 = x < xb ? x : xb;
        *x1 = x < xb ? xb : x;
        *y0 = y < yb ? y : yb;
        *y1 = y < yb ? yb : y;
        return true;
    }
    case OP_DOT:
        e = p[6] < 1 ? 1 : p[6] > 4 ? 4 : p[6];
        *x0 = x;
        *y0 = y;
        *x1 = x + e - 1;
        *y1 = y + e - 1;
        return true;
    case OP_DISC:
    case OP_RING: {
        uint16_t r = (uint16_t)rd16(p + 6);
        if (r > VIEW_R_MAX) r = VIEW_R_MAX;
        if (!r) r = 1;
        e = (int)r;
        break;
    }
    case OP_BRACKET:
        e = p[6] < 3 ? 3 : p[6] > 80 ? 80 : p[6];
        break;
    case OP_CROSS:
        e = p[6] < 4 ? 4 : p[6] > 16 ? 16 : p[6];
        break;
    case OP_SPRITE: {
        int w, h;
        if (!sprites_size(p[1], &w, &h))
            return false;
        *x0 = x;
        *y0 = y;
        *x1 = x + w - 1;
        *y1 = y + h - 1;
        return true;
    }
    default:
        return false;
    }
    *x0 = x - e;
    *y0 = y - e;
    *x1 = x + e;
    *y1 = y + e;
    return true;
}

static void op_tiles(unsigned int *m, const uint8_t *p)
{
    int x0, y0, x1, y1;
    if (op_rect(p, &x0, &y0, &x1, &y1))
        tiles_add(m, x0, y0, x1, y1);
}

/* The same for an op as it was drawn in buffer b: a sprite may have been
 * another size there. */
static void op_tiles_drawn(unsigned int *m, const uint8_t *p, uint8_t b)
{
    if (p[0] == OP_SPRITE) {
        int x = rd16(p + 2), y = rd16(p + 4);
        if (vc_size[b][p[1]].w)
            tiles_add(m, x, y, x + vc_size[b][p[1]].w - 1, y + vc_size[b][p[1]].h - 1);
        return;
    }
    op_tiles(m, p);
}

/* Does op `is` look as `was` does in buffer b? */
static bool op_same(const uint8_t *was, const uint8_t *is, uint8_t b)
{
    return was[0] == is[0] && was[2] == is[2] && was[4] == is[4] &&      /* (in a turn all moved) */
           !memcmp(was + 1, is + 1, proto_op_size(was[0])) &&
           (was[0] != OP_SPRITE || !SPRITE_CHANGED(b, was[1]));
}

/* Buffer b now shows every sprite as it is. */
static void sprites_drawn(uint8_t b)
{
    uint8_t i;
    int w, h;
    for (i = 0; i < SPRITE_SLOTS; i++) {
        if (!SPRITE_CHANGED(b, i))
            continue;
        if (!sprites_size(i, &w, &h))
            w = h = 0;
        vc_size[b][i].w = (uint16_t)w;
        vc_size[b][i].h = (uint16_t)h;
    }
    memset(sprites_changed[b], 0, SPRITE_MASK);
}

/* gfx_Circle minds the screen's edges, not the clip region's: one across the
 * view's lower edge would go on into the HUD. */
static void draw_ring(int x, int y, int r, uint8_t color)
{
    int a = 0, b = r, e = 1 - r;
    uint8_t i;
    if (y + r < VIEW_H) {
        gfx_Circle(x, y, r);
        return;
    }
    while (a <= b) {
        for (i = 0; i < 8; i++) {
            int dx = i & 1 ? a : b, dy = i & 1 ? b : a;
            int px = i & 2 ? x - dx : x + dx, py = i & 4 ? y - dy : y + dy;
            if (px >= 0 && px < VIEW_W && py >= 0 && py < VIEW_H)
                gfx_vbuffer[py][px] = color;
        }
        if (e < 0) {
            e += 2 * a + 3;
        } else {
            e += 2 * (a - b) + 5;
            b--;
        }
        a++;
    }
}

/* Draw one op. The bytes were validated on receipt (ops, lengths, colours,
 * texture tags); coordinates are clamped here and every draw goes through
 * clipped routines. */
static void draw_op(sprite_batch_t *batch, const uint8_t *p)
{
    uint8_t color = p[1];
    int x = rd16(p + 2), y = rd16(p + 4);
    switch (p[0]) {
    case OP_LINE:
        gfx_SetColor(color);
        gfx_Line(x, y, rd16(p + 6), rd16(p + 8));
        break;
    case OP_DOT: {
        uint8_t sz = p[6] < 1 ? 1 : p[6] > 4 ? 4 : p[6];
        gfx_SetColor(color);
        gfx_FillRectangle(x, y, sz, sz);
        break;
    }
    case OP_DISC:
    case OP_RING: {
        uint16_t r = (uint16_t)rd16(p + 6);
        if (r > VIEW_R_MAX) r = VIEW_R_MAX;
        if (!r) r = 1;
        gfx_SetColor(color);
        if (p[0] == OP_DISC)
            gfx_FillCircle(x, y, r);
        else
            draw_ring(x, y, r, color);
        break;
    }
    case OP_BRACKET:
        draw_bracket(x, y, p[6] < 3 ? 3 : p[6] > 80 ? 80 : p[6], color);
        break;
    case OP_CROSS:
        draw_cross(x, y, p[6] < 4 ? 4 : p[6] > 16 ? 16 : p[6], color);
        break;
    case OP_SPRITE: {
        /* p[1] is the slot here, not a colour */
        PROBE_T0();
        sprites_draw(batch, p[1], x, y);
        PROBE_LAP(PR_SPR);
        break;
    }
    default:
        break;
    }
}

/* Draw the flagged ops of the stored VIEW, last primitive first
 * (PROTOCOL.md). */
static void draw_view(const uint16_t *offs, uint8_t n, const uint8_t *flag)
{
    uint8_t i, k = 0;
    sprite_batch_t batch = {0};
    for (i = n; i-- > 0;) {
        if (!flag[i])
            continue;
        if ((++k & 7) == 0 && net_pump_due(KEEP_UP_MS)) {
            /* A frame full of large faces: 200+ ms. lwIP can move the OS's RAM
             * variables while it is serviced (its swap block, its log), and the
             * sprite pool is one: let go of it, the next sprite finds it again. */
            sprites_end_draw(&batch);
            net_pump();
            input_sample();
        }
        draw_op(&batch, &world.view[offs[i]]);
    }
    sprites_end_draw(&batch);
}

/* Star streaks in warp. Their length follows the factor actually flown
 * (warp_now, x10, so a brownout shortens them): dashes at warp 1, most of
 * the way across the view at warp 9. */
static void draw_warp_streaks(uint32_t now)
{
    uint8_t i, w = world.st.warp_now > 10 ? world.st.warp_now : 10;
    uint8_t phase = (uint8_t)(now >> 3);
    for (i = 0; i < 28; i++) {
        uint8_t a = (uint8_t)(i * 37 + 11);
        uint8_t d = (uint8_t)((phase + i * 23) & 127);
        int16_t c = icos8(a), s = isin8(a);
        int x0 = VIEW_CX + ((c * d) >> 7), y0 = VIEW_CY + ((s * d) >> 7);
        int len = 2 + d * w / 64;
        gfx_SetColor(d > 80 ? C_WHITE : C_LTBLUE);
        gfx_Line(x0, y0, x0 + ((c * len) >> 7), y0 + ((s * len) >> 7));
    }
}

/* First-person canopy struts. */
static void draw_cockpit(void)
{
    /* drawn all at once: if any corner is drawn, every corner joins the
     * redraw set (dirty() adds only the boxes it is asked about) */
    unsigned int *keep = only;
    bool hit;
    only = NULL;
    dirty(0, 0, 36, 36);
    dirty(VIEW_W - 37, 0, VIEW_W - 1, 36);
    dirty(0, VIEW_H - 40, 44, VIEW_H - 1);
    dirty(VIEW_W - 45, VIEW_H - 40, VIEW_W - 1, VIEW_H - 1);
    only = keep;
    if (measuring) {
        MIX(ovl_h, 0xC0);
        return;
    }
    hit = !only || tiles_hit(only, 0, 0, 36, 36) ||
          tiles_hit(only, VIEW_W - 37, 0, VIEW_W - 1, 36) ||
          tiles_hit(only, 0, VIEW_H - 40, 44, VIEW_H - 1) ||
          tiles_hit(only, VIEW_W - 45, VIEW_H - 40, VIEW_W - 1, VIEW_H - 1);
    if (!hit)
        return;
    if (only) {
        tiles_add(only, 0, 0, 36, 36);
        tiles_add(only, VIEW_W - 37, 0, VIEW_W - 1, 36);
        tiles_add(only, 0, VIEW_H - 40, 44, VIEW_H - 1);
        tiles_add(only, VIEW_W - 45, VIEW_H - 40, VIEW_W - 1, VIEW_H - 1);
    }
    gfx_SetColor(C_DKCYAN);
    gfx_Line(0, 36, 36, 0);
    gfx_Line(VIEW_W - 1, 36, VIEW_W - 37, 0);
    gfx_Line(0, VIEW_H - 40, 44, VIEW_H - 1);
    gfx_Line(VIEW_W - 1, VIEW_H - 40, VIEW_W - 45, VIEW_H - 1);
    gfx_SetColor(C_PANEL);
    gfx_FillTriangle(0, VIEW_H - 1, 0, VIEW_H - 40, 44, VIEW_H - 1);
    gfx_FillTriangle(VIEW_W - 1, VIEW_H - 1, VIEW_W - 1, VIEW_H - 40, VIEW_W - 45,
                     VIEW_H - 1);
}

/* ---- HUD ------------------------------------------------------------ */

static void bar(int x, int y, uint8_t w, uint8_t value, uint8_t color)
{
    uint8_t fill = (uint8_t)((value * (unsigned)(w - 2)) / 100u);
    gfx_SetColor(C_DIM);
    gfx_Rectangle(x, y, w, 7);
    gfx_SetColor(color);
    if (fill)
        gfx_FillRectangle(x + 1, y + 1, fill, 5);
}

static uint8_t structure_color(uint8_t s)
{
    return s == 0 ? C_DIM : s > 66 ? C_DKGREEN : s > 33 ? C_YELLOW : C_RED;
}

static uint8_t heat_color(uint8_t heat, uint32_t now)
{
    if (heat > 100)
        return (now & 128) ? C_RED : C_YELLOW;
    return heat > 60 ? C_ORANGE : C_GREY;
}

/* One section box of the damage diagram. */
static void sect_box(uint8_t s, int x, int y, uint8_t w, uint8_t h, uint32_t now)
{
    const wire_section_t *sec = &world.st.sec[s];
    uint8_t fill = world.hit_flash[s] && (world.hit_flash[s] & 2) ? C_WHITE
                   : structure_color(sec->structure);
    gfx_SetColor(fill);
    gfx_FillRectangle(x + 1, y + 1, w - 2, h - 2);
    if (sec->structure == 0) { /* breached */
        gfx_SetColor(C_RED);
        gfx_Line(x, y, x + w - 1, y + h - 1);
        gfx_Line(x + w - 1, y, x, y + h - 1);
    }
    gfx_SetColor(heat_color(sec->heat, now));
    gfx_Rectangle(x, y, w, h);
    if (sec->armor == 0 && sec->structure) { /* armor stripped: inner mark */
        gfx_SetColor(C_ORANGE);
        gfx_HorizLine(x + 2, y + h / 2, w - 4);
    }
}

/* Cross-shaped section diagram, nose up:
 *          [F]
 *      [P][D/V][S]
 *          [A]                                            */
static void draw_sections(int x, int y, uint32_t now)
{
    sect_box(SEC_FORE, x + 14, y, 14, 10, now);
    sect_box(SEC_PORT, x, y + 11, 14, 12, now);
    sect_box(SEC_DORSAL, x + 14, y + 11, 14, 6, now);
    sect_box(SEC_VENTRAL, x + 14, y + 17, 14, 6, now);
    sect_box(SEC_STBD, x + 28, y + 11, 14, 12, now);
    sect_box(SEC_AFT, x + 14, y + 24, 14, 10, now);
}

/* The shield round the diagram: a band RING_T thick with cut corners. Each
 * piece is the facet covering that section: fore the top, port and
 * starboard the sides, aft the bottom, dorsal the upper corners, ventral
 * the lower. One emitter colours it all. */
#define RING_W   54
#define RING_H   44
#define RING_T   4
#define RING_CUT 12

/* Its colour (edge: the bright outer line): electric blue, yellow, orange,
 * red; down: a dim line only; over 100 % (it heats its section): cyan and white. */
static uint8_t shield_color(uint8_t s, uint8_t *edge)
{
    uint8_t c = s > 100 ? C_CYAN : s > 66 ? C_BLUE : s > 40 ? C_YELLOW : s > 20 ? C_ORANGE : s ? C_RED : C_PANEL;
    *edge = c == C_CYAN ? C_WHITE : c == C_BLUE ? C_CYAN : s ? c : C_DIM;
    return c;
}

static void draw_shield(int x, int y)
{
    const uint8_t *sh = world.st.shield;
    uint8_t c, e, i, k;
    if (sh[SEC_FORE] == SHIELDS_NONE)
        return;
    for (k = 0; k < 2; k++) {
        /* fore / aft */
        int ly = k ? y + RING_H - 1 : y;
        c = shield_color(sh[k ? SEC_AFT : SEC_FORE], &e);
        gfx_SetColor(c);
        gfx_FillRectangle(x + RING_CUT, k ? ly - RING_T + 1 : ly, RING_W - 2 * RING_CUT, RING_T);
        gfx_SetColor(e);
        gfx_HorizLine(x + RING_CUT, ly, RING_W - 2 * RING_CUT);
        /* port / starboard */
        c = shield_color(sh[k ? SEC_STBD : SEC_PORT], &e);
        gfx_SetColor(c);
        gfx_FillRectangle(k ? x + RING_W - RING_T : x, y + RING_CUT, RING_T, RING_H - 2 * RING_CUT);
        gfx_SetColor(e);
        gfx_VertLine(k ? x + RING_W - 1 : x, y + RING_CUT, RING_H - 2 * RING_CUT);
        /* dorsal / ventral: a corner each side, row by row inward */
        c = shield_color(sh[k ? SEC_VENTRAL : SEC_DORSAL], &e);
        for (i = 0; i < RING_CUT; i++) {
            uint8_t in = (uint8_t)(RING_CUT - 1 - i), w = i < 5 ? (uint8_t)(i + 1) : 6;
            int ry = k ? ly - i : ly + i;
            if (in + w > RING_T + 2 && i >= RING_CUT - 2)
                w = (uint8_t)(RING_T + 2 - in);
            gfx_SetColor(c);
            gfx_HorizLine(x + in, ry, w);
            gfx_HorizLine(x + RING_W - in - w, ry, w);
            gfx_SetColor(e);
            gfx_SetPixel(x + in, ry);
            gfx_SetPixel(x + RING_W - 1 - in, ry);
        }
    }
}

/* ---- weapons: a box for each type, all alike: a bar with a part for each
 * weapon of it in the colour of its state, the icon, how far the first to be
 * ready has recharged, and a cross showing which sections hold them (with
 * magazine pips flanking each launcher section). The box is tinted for the best
 * state among them. Icons are a nibble a pixel (0: clear). */
static const uint8_t icon_color[] = {0, C_WHITE, C_GREY, C_YELLOW, C_ORANGE, C_RED, C_GREEN, C_CYAN, C_PINK, C_LTBLUE, C_DIM, C_BLUE, C_PURPLE};
static const struct { uint8_t part, px[32]; } icons[] = {
    {5, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x55, 0x05, 0x50, 0x55,
      0x11, 0x01, 0x10, 0x11, 0x55, 0x05, 0x50, 0x55, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},   /* Pulse laser */
    {16, {0x00, 0x00, 0x51, 0x00, 0x05, 0x10, 0x00, 0x00, 0x00, 0x00, 0x05, 0x10, 0x00, 0x51, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x51, 0x51, 0x00, 0x00, 0x00, 0x00, 0x05, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00}},   /* Burst laser */
    {17, {0x50, 0x00, 0x00, 0x00, 0x35, 0x00, 0x00, 0x00, 0x15, 0x55, 0x55, 0x55, 0x11, 0x11, 0x11, 0x11,
      0x15, 0x55, 0x55, 0x55, 0x35, 0x00, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},   /* Beam laser */
    {22, {0x00, 0x04, 0x44, 0x40, 0x00, 0x44, 0x33, 0x44, 0x04, 0x43, 0x11, 0x34, 0x44, 0x43, 0x11, 0x34,
      0x04, 0x43, 0x33, 0x34, 0x40, 0x44, 0x44, 0x40, 0x04, 0x00, 0x44, 0x00, 0x00, 0x00, 0x00, 0x00}},   /* Plasma cannon */
    {23, {0x00, 0x06, 0x60, 0x00, 0x06, 0x60, 0x06, 0x60, 0x60, 0x01, 0x10, 0x06, 0x06, 0x61, 0x16, 0x60,
      0x60, 0x01, 0x10, 0x06, 0x06, 0x60, 0x06, 0x60, 0x00, 0x06, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00}},   /* Disruptor bank */
    {26, {0x30, 0x03, 0x30, 0x03, 0x03, 0x00, 0x00, 0x30, 0x00, 0x33, 0x33, 0x00, 0x30, 0x31, 0x13, 0x03,
      0x30, 0x31, 0x13, 0x03, 0x00, 0x33, 0x33, 0x00, 0x03, 0x00, 0x00, 0x30, 0x30, 0x03, 0x30, 0x03}},   /* Solar pulse */
    {31, {0x00, 0x00, 0xCC, 0xC0, 0x00, 0x0C, 0xCC, 0x00, 0x00, 0xCC, 0x90, 0x00, 0x0C, 0x11, 0x11, 0xC0,
      0x00, 0x01, 0x9C, 0x00, 0x00, 0x1C, 0xC0, 0x00, 0x01, 0xC0, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x00}},   /* Arc cannon */
    {6, {0x00, 0x01, 0x10, 0x00, 0x00, 0x11, 0x11, 0x00, 0x00, 0x22, 0x22, 0x00, 0x00, 0x25, 0x52, 0x00,
      0x00, 0x22, 0x22, 0x00, 0x02, 0x22, 0x22, 0x20, 0x02, 0x04, 0x40, 0x20, 0x00, 0x03, 0x30, 0x00}},   /* Rocket pod */
    {18, {0x00, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x22, 0x00, 0x00, 0x00, 0x02, 0x22, 0x22, 0x90,
      0x41, 0x11, 0x11, 0x99, 0x02, 0x22, 0x22, 0x90, 0x22, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00}},   /* Torpedo tube */
    {19, {0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x10, 0x01, 0x01, 0x00, 0x10, 0x01, 0x02, 0x00, 0x20, 0x02,
      0x02, 0x00, 0x20, 0x02, 0x04, 0x00, 0x40, 0x04, 0x03, 0x00, 0x30, 0x03, 0x00, 0x00, 0x00, 0x00}},   /* Dart rack */
};

enum { MI_Z80, MI_EZ80, MI_DEFENSE, MI_SHARE, MI_FACE, MI_LOCKS, MI_PD, MI_CLOAK,
       MI_DOCKED, MI_ORBIT, MI_COURSE, MI_HEAT, MI_GRAV, MI_COLLIDE, MI_POWER };
static const uint8_t mode_icons[][50] = {
    {0x44, 0x44, 0x44, 0x44, 0x40, 0x44, 0x44, 0x44, 0x44, 0x40,
     0x00, 0x00, 0x00, 0x44, 0x40, 0x00, 0x00, 0x04, 0x44, 0x00,
     0x00, 0x00, 0x44, 0x40, 0x00, 0x00, 0x04, 0x44, 0x00, 0x00,
     0x00, 0x44, 0x40, 0x00, 0x00, 0x04, 0x44, 0x00, 0x00, 0x00,
     0x44, 0x44, 0x44, 0x44, 0x40, 0x44, 0x44, 0x44, 0x44, 0x40},   /* ATK Z80 */
    {0x00, 0x00, 0x04, 0x44, 0x44, 0x00, 0x00, 0x04, 0x44, 0x44,
     0x00, 0x00, 0x00, 0x00, 0x44, 0x04, 0x40, 0x00, 0x04, 0x40,
     0x40, 0x04, 0x00, 0x44, 0x00, 0x44, 0x44, 0x00, 0x44, 0x00,
     0x40, 0x00, 0x04, 0x40, 0x00, 0x04, 0x40, 0x04, 0x40, 0x00,
     0x00, 0x00, 0x04, 0x44, 0x44, 0x00, 0x00, 0x04, 0x44, 0x44},   /* ATK eZ80: the same Z behind a small e */
    {0x77, 0x77, 0x77, 0x77, 0x77, 0x70, 0x00, 0x00, 0x00, 0x07,
     0x70, 0xBB, 0xBB, 0xBB, 0x07, 0x70, 0xB1, 0x1B, 0xBB, 0x07,
     0x70, 0xB1, 0xBB, 0xBB, 0x07, 0x70, 0xBB, 0xBB, 0xBB, 0x07,
     0x07, 0x0B, 0xBB, 0xB0, 0x70, 0x07, 0x00, 0xBB, 0x00, 0x70,
     0x00, 0x70, 0x00, 0x07, 0x00, 0x00, 0x07, 0x77, 0x70, 0x00},   /* DEFENSE: a shield */
    {0x00, 0x99, 0x99, 0x99, 0x00, 0x09, 0x99, 0x99, 0x99, 0x90,
     0x99, 0x90, 0x00, 0x09, 0x99, 0x99, 0x00, 0x00, 0x00, 0x99,
     0x99, 0x00, 0x00, 0x00, 0x99, 0x99, 0x00, 0x00, 0x00, 0x99,
     0x99, 0x00, 0x00, 0x00, 0x99, 0x99, 0x90, 0x00, 0x09, 0x99,
     0x09, 0x99, 0x99, 0x99, 0x90, 0x00, 0x99, 0x99, 0x99, 0x00},   /* charge shared: an even ring */
    {0x00, 0x77, 0x77, 0x77, 0x00, 0x07, 0x77, 0x77, 0x77, 0x70,
     0x77, 0x70, 0x00, 0x07, 0x77, 0x77, 0x00, 0x00, 0x00, 0x77,
     0x00, 0x00, 0x00, 0x00, 0x00, 0xAA, 0x00, 0x00, 0x00, 0xAA,
     0xAA, 0x00, 0x00, 0x00, 0xAA, 0xAA, 0xA0, 0x00, 0x0A, 0xAA,
     0x0A, 0xAA, 0xAA, 0xAA, 0xA0, 0x00, 0xAA, 0xAA, 0xAA, 0x00},   /* charge kept toward the locked ships */
    {0x44, 0x00, 0x00, 0x04, 0x40, 0x40, 0x00, 0x00, 0x00, 0x40,
     0x40, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00,
     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
     0x40, 0x00, 0x00, 0x00, 0x40, 0x40, 0x00, 0x00, 0x00, 0x40,
     0x44, 0x00, 0x00, 0x04, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00},   /* ships locked: brackets, 9 wide, round their number */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x22, 0x40,
     0x00, 0x00, 0x02, 0x22, 0x23, 0x00, 0x00, 0x00, 0x24, 0x00,
     0x00, 0x00, 0x31, 0x10, 0x00, 0x00, 0x05, 0x31, 0x13, 0x00,
     0x00, 0x50, 0x00, 0x30, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00,
     0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},   /* point defense: a laser on a round */
    {0x00, 0x07, 0x77, 0x70, 0x00, 0x07, 0x77, 0x77, 0x77, 0x70,
     0x07, 0x77, 0x77, 0x77, 0x70, 0x77, 0x00, 0x77, 0x00, 0x77,
     0x77, 0x00, 0x77, 0x00, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77,
     0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77,
     0x77, 0x07, 0x77, 0x70, 0x77, 0x70, 0x00, 0x77, 0x00, 0x07},   /* cloak: a ghost */
    {0x00, 0x07, 0x77, 0x70, 0x00, 0x00, 0x07, 0x00, 0x70, 0x00,
     0x00, 0x07, 0x77, 0x70, 0x00, 0x07, 0x77, 0x77, 0x77, 0x70,
     0x00, 0x00, 0x77, 0x00, 0x00, 0x00, 0x00, 0x77, 0x00, 0x00,
     0x70, 0x00, 0x77, 0x00, 0x07, 0x77, 0x00, 0x77, 0x00, 0x77,
     0x07, 0x77, 0x77, 0x77, 0x70, 0x00, 0x07, 0x77, 0x70, 0x00},   /* docked: an anchor */
    {0x00, 0x00, 0x00, 0x77, 0x70, 0x00, 0x09, 0x99, 0x00, 0x07,
     0x09, 0x99, 0x99, 0x90, 0x07, 0x09, 0x99, 0x99, 0x97, 0x07,
     0x99, 0x99, 0x99, 0x77, 0x00, 0x99, 0x99, 0x97, 0x79, 0x00,
     0x09, 0x97, 0x79, 0x99, 0x00, 0x07, 0x79, 0x99, 0x99, 0x00,
     0x70, 0x09, 0x99, 0x00, 0x00, 0x77, 0x77, 0x00, 0x00, 0x00},   /* in orbit: a planet and a path */
    {0x00, 0x00, 0x00, 0x00, 0x66, 0x00, 0x00, 0x00, 0x66, 0x66,
     0x00, 0x00, 0x66, 0x66, 0x60, 0x00, 0x66, 0x66, 0x66, 0x60,
     0x66, 0x66, 0x66, 0x66, 0x00, 0x00, 0x06, 0x66, 0x66, 0x00,
     0x00, 0x00, 0x66, 0x66, 0x00, 0x00, 0x00, 0x66, 0x60, 0x00,
     0x00, 0x00, 0x06, 0x60, 0x00, 0x00, 0x00, 0x06, 0x60, 0x00},   /* on a course */
    {0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x55, 0x00, 0x00,
     0x00, 0x05, 0x55, 0x00, 0x00, 0x00, 0x55, 0x45, 0x50, 0x00,
     0x05, 0x54, 0x45, 0x55, 0x50, 0x05, 0x44, 0x44, 0x45, 0x50,
     0x55, 0x44, 0x34, 0x44, 0x55, 0x54, 0x43, 0x33, 0x44, 0x45,
     0x54, 0x43, 0x11, 0x34, 0x45, 0x05, 0x54, 0x33, 0x45, 0x50},   /* overheated: a flame */
    {0x00, 0x00, 0x44, 0x00, 0x00, 0x00, 0x00, 0x44, 0x00, 0x00,
     0x00, 0x00, 0x44, 0x00, 0x00, 0x04, 0x44, 0x44, 0x44, 0x40,
     0x00, 0x44, 0x44, 0x44, 0x00, 0x00, 0x04, 0x44, 0x40, 0x00,
     0x00, 0x00, 0x44, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
     0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44},   /* gravity: a pull to the ground */
    {0x00, 0x00, 0x55, 0x00, 0x00, 0x00, 0x05, 0x55, 0x50, 0x00,
     0x00, 0x05, 0x00, 0x50, 0x00, 0x00, 0x55, 0x00, 0x55, 0x00,
     0x00, 0x55, 0x00, 0x55, 0x00, 0x05, 0x55, 0x00, 0x55, 0x50,
     0x05, 0x55, 0x00, 0x55, 0x50, 0x55, 0x55, 0x55, 0x55, 0x55,
     0x55, 0x55, 0x00, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55},   /* a collision ahead: a warning sign */
    {0x00, 0x00, 0x00, 0x33, 0x30, 0x00, 0x00, 0x03, 0x33, 0x00,
     0x00, 0x00, 0x33, 0x30, 0x00, 0x00, 0x03, 0x33, 0x00, 0x00,
     0x00, 0x33, 0x33, 0x33, 0x30, 0x03, 0x33, 0x33, 0x33, 0x00,
     0x00, 0x00, 0x33, 0x30, 0x00, 0x00, 0x03, 0x30, 0x00, 0x00,
     0x00, 0x33, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00},   /* short of power: a bolt */
};

/* 3 x 7, a row a byte. */
static const uint8_t digits[10][7] = {
    {7, 5, 5, 5, 5, 5, 7},
    {2, 6, 2, 2, 2, 2, 7},
    {7, 1, 1, 7, 4, 4, 7},
    {7, 1, 1, 7, 1, 1, 7},
    {5, 5, 5, 7, 1, 1, 1},
    {7, 4, 4, 7, 1, 1, 7},
    {7, 4, 4, 7, 5, 5, 7},
    {7, 1, 1, 2, 2, 2, 2},
    {7, 5, 5, 7, 5, 5, 7},
    {7, 5, 5, 7, 1, 1, 7},
};

#define WPN_H     37
#define WPN_Y     (HUD_Y + 5)
#define MID_L     146                       /* between the status icons and the speed bar */
#define MID_R     246
#define MID_X     ((MID_L + MID_R) / 2)

/* rows of w / 2 bytes. color: C_TRANSPARENT, or all of it in that one. */
static void icon_blit(const uint8_t *p, uint8_t w, uint8_t rows, int x, int y, uint8_t color)
{
    uint8_t *d = &gfx_vbuffer[y][x];
    uint8_t k;
    for (; rows; rows--, d += 320 - w)
        for (k = w / 2; k; k--, p++, d += 2) {
            if (*p >> 4)
                d[0] = color != C_TRANSPARENT ? color : icon_color[*p >> 4];
            if (*p & 15)
                d[1] = color != C_TRANSPARENT ? color : icon_color[*p & 15];
        }
}

static void small_digit(uint8_t v, int x, int y, uint8_t color)
{
    uint8_t *d = &gfx_vbuffer[y][x];
    uint8_t r, k, bits;
    for (r = 0; r < 7; r++, d += 320)
        for (k = 0, bits = digits[v][r]; k < 3; k++, bits <<= 1)
            if (bits & 4)
                d[k] = color;
}

/* Magazine pips around a section square (cx, py) of the weapon cross. */
static void draw_mag_pips(int cx, int py, uint8_t sec, unsigned m)
{
    static const int8_t fdx[4] = {-3, 2, -5, 4};
    static const int8_t edx[4] = {-4, 3, -4, 3};
    static const int8_t sdx[2][4] = {{0, 0, 2, 2}, {1, 1, -1, -1}};
    static const int8_t xdx[2][4] = {{1, 1, 0, 0}, {0, 0, 1, 1}};
    static const int8_t sdy[4] = {-2, 3, -2, 3};
    static const int8_t xdy[4] = {-2, 3, -1, 2};
    uint8_t k;

    if (!m)
        return;
    if (sec != SEC_PORT && sec != SEC_STBD) {
        if (m <= 4) {
            gfx_SetColor(C_WHITE);
            for (k = 0; (unsigned)k < m; k++)
                gfx_VertLine(cx + fdx[k], py, 2);
            return;
        }
        gfx_SetColor(C_WHITE);
        for (k = 0; k < 4; k++)
            gfx_SetPixel((uint24_t)(cx + fdx[k]), (uint8_t)py);
        gfx_SetColor(C_CYAN);
        for (k = 0; (unsigned)k + 4u < m && k < 4; k++)
            gfx_SetPixel((uint24_t)(cx + fdx[k]), (uint8_t)(py + 1));
        for (k = 0; (unsigned)k + 8u < m && k < 4; k++) {
            gfx_SetColor(k < 2 ? C_WHITE : C_CYAN);
            gfx_SetPixel((uint24_t)(cx + edx[k]), (uint8_t)(py + (k < 2 ? 0 : 1)));
        }
    } else {
        uint8_t side = sec == SEC_STBD;
        int bx = cx + (side ? 3 : -5);
        gfx_SetColor(C_WHITE);
        for (k = 0; (unsigned)k < m && k < 4; k++)
            gfx_SetPixel((uint24_t)(bx + sdx[side][k]), (uint8_t)(py + sdy[k]));
        gfx_SetColor(C_CYAN);
        for (k = 0; (unsigned)k + 4u < m && k < 4; k++)
            gfx_SetPixel((uint24_t)(bx + xdx[side][k]), (uint8_t)(py + xdy[k]));
    }
}

/* The weapons of one type, but for those switched off. */
static void draw_weapon(uint8_t part, int x, uint8_t width, bool sel)
{
    /* by state (WS_*): the box, its edge, a weapon's part of the bar, and how
     * good a state it is (0 best) */
    static const uint8_t back[] = {C_TINT_OK, C_TINT_DMG, C_TINT_DEAD, C_TINT_HOT, C_SPACE, C_DKPURPLE};
    static const uint8_t edge[] = {C_DKGREEN, C_ORANGE, C_DKRED, C_YELLOW, C_DIM, C_PURPLE};
    static const uint8_t lamp[] = {C_GREEN, C_ORANGE, C_RED, C_YELLOW, C_GREY, C_PURPLE};
    static const uint8_t rank[] = {0, 1, 5, 2, 4, 3};
    static const int8_t sx[NSECT] = {-1, -1, -5, 3, -1, -1};
    static const uint8_t sy[NSECT] = {20, 32, 26, 26, 23, 29};
    const wire_weapon_t *w, *end = &world.st.weapons[world.st.nweapons];
    uint8_t best = WS_OFFLINE, n = 0, ready = 0, lw, gap, i;
    uint8_t sec_best[NSECT];
    unsigned sec_mag[NSECT];
    uint8_t in = width - 4;                 /* the bars' width */
    int lx, cx = x + width / 2, ix = cx - 4;

    memset(sec_best, WS_OFF, sizeof sec_best);
    memset(sec_mag, 0, sizeof sec_mag);
    for (w = world.st.weapons; w < end; w++)
        if (w->part == part && w->state != WS_OFF) {
            n++;
            if (rank[w->state] < rank[best])
                best = w->state;
            if (w->section < NSECT) {
                if (rank[w->state] < rank[sec_best[w->section]])
                    sec_best[w->section] = w->state;
                if (w->ammo != 255 && w->state != WS_OFFLINE)
                    sec_mag[w->section] += w->ammo;
            }
        }
    gfx_SetColor(back[best]);
    gfx_FillRectangle(x, WPN_Y, width, WPN_H);
    gfx_SetColor(edge[best]);
    gfx_Rectangle(x, WPN_Y, width, WPN_H);
    if (sel) {
        gfx_SetColor(C_WHITE);
        gfx_Rectangle(x, WPN_Y, width, WPN_H);
        gfx_HorizLine(x + 2, WPN_Y - 1, width - 4);
        gfx_HorizLine(x + 2, WPN_Y + WPN_H, width - 4);
        gfx_SetColor(edge[best]);
        gfx_Rectangle(x + 1, WPN_Y + 1, width - 2, WPN_H - 2);
    }
    gap = n * 2 <= in + 1;
    lw = gap ? (uint8_t)((in + 1) / n - 1) : 1;
    lx = x + 2 + (in - (n * (lw + gap) - gap)) / 2;
    for (w = world.st.weapons; w < end; w++) {
        if (w->part != part || w->state == WS_OFF)
            continue;
        gfx_SetColor(lamp[w->state]);
        gfx_FillRectangle(lx, WPN_Y + 2, lw, 3);
        lx += lw + gap;
        if (best != WS_OFFLINE && w->state == WS_OFFLINE)
            continue;                       /* what it holds can't be fired */
        if (w->ready > ready)
            ready = w->ready;
    }
    for (i = 0; i < sizeof icons / sizeof icons[0]; i++)
        if (icons[i].part == part)
            icon_blit(icons[i].px, 8, 8, ix, WPN_Y + 7, best == WS_OFFLINE ? C_GREY : C_TRANSPARENT);
    gfx_SetColor(C_SPACE);
    gfx_FillRectangle(x + 2, WPN_Y + 16, in, 2);
    if (best == WS_OFFLINE) {
        gfx_SetColor(C_RED);
        gfx_Line(ix + 5, WPN_Y + 7, ix + 7, WPN_Y + 9);
        gfx_Line(ix + 7, WPN_Y + 7, ix + 5, WPN_Y + 9);
    } else {
        i = (uint8_t)(ready * (unsigned)in / 100u);
        gfx_SetColor(i == in ? C_GREEN : C_YELLOW);
        if (i)
            gfx_FillRectangle(x + 2, WPN_Y + 16, i, 2);
    }
    for (i = 0; i < NSECT; i++) {
        gfx_SetColor(sec_best[i] == WS_OFF ? C_DIM : lamp[sec_best[i]]);
        gfx_FillRectangle(cx + sx[i], WPN_Y + sy[i], 2, 2);
        if (sec_best[i] != WS_OFF)
            draw_mag_pips(cx, WPN_Y + sy[i], i, sec_mag[i]);
    }
}

#define WPN_FIT   6                         /* types side by side; of more, WPN_SOME and arrows */
#define WPN_SOME  5

/* A small arrowhead: more types that way. */
static void more_weapons(int x, bool right)
{
    uint8_t i;
    gfx_SetColor(C_GREY);
    for (i = 0; i < 3; i++)
        gfx_VertLine(right ? x + 2 - i : x + i, WPN_Y + WPN_H / 2 - i, 2 * i + 1);
}

/* A box for each type with a weapon switched on. */
static void draw_weapons(void)
{
    const msg_status_t *st = &world.st;
    uint8_t sel_part = st->weapon_sel < st->nweapons ? st->weapons[st->weapon_sel].part : 0;
    uint8_t parts[MAX_WEAPONS], n = 0, first = 0, shown, i, j, width;
    int x;

    for (i = 0; i < st->nweapons; i++) {
        if (st->weapons[i].state == WS_OFF)
            continue;
        for (j = 0; j < n && parts[j] != st->weapons[i].part; j++)
            ;
        if (j == n)
            parts[n++] = st->weapons[i].part;
    }
    if (!n) {
        if (st->nweapons)
            text("Weapons off", MID_X - 44, HUD_Y + 20, C_DIM);
        else
            text("Unarmed", MID_X - 28, HUD_Y + 20, C_DIM);
        return;
    }
    shown = n > WPN_FIT ? WPN_SOME : n;
    for (i = shown; i < n; i++)             /* the selected one is always among them */
        if (parts[i] == sel_part)
            first = i - shown + 1;
    width = n < 6 ? 18 : n == WPN_FIT ? 14 : 16;
    x = MID_X - (shown * (width + 2) - 2) / 2;
    if (first)
        more_weapons(MID_L + 1, false);
    if (first + shown < n)
        more_weapons(MID_R - 3, true);
    for (i = first; i < first + shown; i++, x += width + 2)
        draw_weapon(parts[i], x, width, parts[i] == sel_part);
}

/* The color of the box round a locked ship: the target's white, the others'
 * (multi-target) orange; 0: not locked. */
static uint8_t lock_color(uint16_t id)
{
    uint8_t i;
    if (!id)
        return 0;
    if (id == world.st.target_id)
        return C_WHITE;
    for (i = 0; i < EXTRA_MAX; i++)
        if (id == world.st.extra[i])
            return C_ORANGE;
    return 0;
}

/* Three more colours for the kinds of ship on the charts. They borrow entries
 * of the glow, which only the flight view uses and sets every frame. */
#define C_PILOT   145     /* a pilot */
#define C_FRIEND  173     /* an ally: a lighter green */
#define C_FOE     201     /* a pilot who attacked you: not an enemy's red */

static void contact_palette(void)
{
    gfx_palette[C_PILOT] = gfx_RGBTo1555(200, 160, 255);
    gfx_palette[C_FRIEND] = gfx_RGBTo1555(176, 255, 168);
    gfx_palette[C_FOE] = gfx_RGBTo1555(255, 128, 128);
}

/* Radar: forward is up, rx right; elevation drawn as a stem. */
static void draw_radar(int cx, int cy, uint8_t r)
{
    uint8_t i;
    /* nothing outside the box a radar-only redraw clears (the target's mark) */
    gfx_SetClipRegion(cx - r - 1, cy - r - 1, cx + r + 2, cy + r + 2);
    gfx_SetColor(C_DKBLUE);
    gfx_FillCircle(cx, cy, r);
    gfx_SetColor(C_DKCYAN);
    gfx_Circle(cx, cy, r);
    gfx_Circle(cx, cy, r / 2);
    gfx_SetColor(C_DIM);
    gfx_HorizLine(cx - r + 1, cy, 2 * r - 1);
    gfx_VertLine(cx, cy - r + 1, 2 * r - 1);
    for (i = 0; i < world.ncontacts; i++) {
        const uint8_t *c = &world.contacts[i * CONTACT_BYTES];
        uint16_t id = (uint16_t)(c[0] | (c[1] << 8));
        uint8_t kind = c[2];
        int8_t rx = (int8_t)c[3], ry = (int8_t)c[4], rz = (int8_t)c[5];
        int px = cx + (rx * (int)r) / 64, py = cy - (ry * (int)r) / 64;
        int stem = -(rz * (int)r) / 128;
        /* stay inside the radar's box (a radar-only redraw clears just that) */
        if (py + stem < cy - (int)r) stem = cy - (int)r - py;
        if (py + stem > cy + (int)r) stem = cy + (int)r - py;
        uint8_t col = kind == CK_HOSTILE || kind == CK_FOE ? C_RED : kind == CK_ROCKET ? C_ORANGE
                    : kind == CK_STATION || kind == CK_STARBASE ? C_CYAN
                    : kind == CK_CACHE ? C_YELLOW : kind == CK_NEUTRAL ? C_GREY
                    : kind == CK_PLAYER ? C_PURPLE : C_GREEN;
        if (proto_u32(c + 6) > RADAR_RANGE_M && kind != CK_STATION) {
            /* beyond the radar: a pixel on the rim, which way to look */
            gfx_SetColor(col);
            gfx_SetPixel((uint24_t)px, (uint8_t)py);
            continue;
        }
        if (stem) {
            gfx_SetColor(C_GREY);
            gfx_Line(px, py, px, py + stem);
        }
        gfx_SetColor(col);
        gfx_FillRectangle(px - 1, py + stem - 1, kind == CK_ROCKET ? 2 : 3,
                          kind == CK_ROCKET ? 2 : 3);
        col = lock_color(id);
        if (col) {
            gfx_SetColor(col);
            gfx_Rectangle(px - 3, py + stem - 3, 7, 7);
        }
    }
    gfx_SetColor(C_CYAN);
    gfx_SetPixel((uint24_t)cx, (uint8_t)cy);
    gfx_SetClipRegion(0, 0, 320, 240);
}

static uint8_t extra_locks(void)
{
    uint8_t i, n = 0;
    for (i = 0; i < EXTRA_MAX; i++)
        if (world.st.extra[i])
            n++;
    return n;
}

/* HUD, 48 px under the view:
 *   (shield   ) |^| mode shields locks p.def. cloak  [===][= =][===]  |^|
 *   ( [damage]) |b|                                  [ic ][ic ][ic ]  |s|  radar
 *   ( diagram ) |a|                                  [  4][   ][  1]  |p|
 *   (         ) |t| course   heat   gravity   power  [ 20][   ][  6] >|d|
 *               |_|                                                   |_|      */
#define GAUGE_W  10
#define GAUGE_B  (HUD_Y + 41)                /* the bars' bottom row */
#define BATT_X   68
#define BATT_H   34                          /* (its cap on top: 3 more) */
#define SPEED_X  250
#define SPEED_H  37
#define MODE_X   81
#define MODE_Y   (HUD_Y + 8)
#define MODE_W   62

/* The status icons: a place each, in two rows, empty while there is nothing to
 * tell. The top row, for a fight: the combat mode (grey until engaged), where
 * the shields' charge goes, how many ships are locked, point defense, the cloak
 * (yellow until it hides). Below, the flight: docked, in orbit or on a course,
 * heat, gravity or a collision ahead, power.
 * draw false: only their hash, for hud_signature(). */
static unsigned status_icons(const msg_status_t *st, uint32_t now, bool draw)
{
    enum { NONE = 0xFF };
    uint8_t icon[9], color[9], i, n = 0;
    uint8_t m = (uint8_t)((st->flags2 & STF2_MODE) >> STF2_MODE_SHIFT);
    bool lit = (now & 256) != 0;
    unsigned h = 0x5A17u;

    memset(icon, NONE, sizeof icon);
    memset(color, C_TRANSPARENT, sizeof color);
    if (m < 3) {
        icon[0] = MI_Z80 + m;
        if (!(st->flags2 & STF2_ENGAGED))
            color[0] = C_GREY;
    }
    if (st->shield[0] != SHIELDS_NONE)
        icon[1] = st->orders & ORDER_FACE ? MI_FACE : MI_SHARE;
    if (st->multi) {
        icon[2] = MI_LOCKS;
        n = (uint8_t)((st->target_id != 0) + extra_locks());
        color[2] = n ? C_ORANGE : C_GREY;
    }
    if (st->orders & ORDER_PD)
        icon[3] = MI_PD;
    if (st->flags2 & (STF2_CLOAKED | STF2_CLOAK_WAIT)) {
        icon[4] = MI_CLOAK;
        if (!(st->flags2 & STF2_CLOAKED))
            color[4] = C_YELLOW;
    }
    if (st->flags & (STF_DOCKED | STF_ORBIT | STF_COURSE))
        icon[5] = st->flags & STF_DOCKED ? MI_DOCKED : st->flags & STF_ORBIT ? MI_ORBIT : MI_COURSE;
    if (st->flags & STF_OVERHEAT) {
        icon[6] = MI_HEAT;
        if (lit)
            color[6] = C_RED;
    }
    if (st->flags2 & STF2_COLLIDE) {
        icon[7] = MI_COLLIDE;
        if (lit)
            color[7] = C_ORANGE;
    } else if (st->grav >= GRAV_YELLOW) {
        icon[7] = MI_GRAV;
        color[7] = st->grav < GRAV_RED ? C_YELLOW : lit ? C_RED : C_ORANGE;
    }
    if (st->flags2 & STF2_BLACKOUT) {
        icon[8] = MI_POWER;
        color[8] = lit ? C_RED : C_DKRED;
    } else if (st->flags & STF_BROWNOUT) {
        icon[8] = MI_POWER;
        color[8] = lit ? C_YELLOW : C_ORANGE;
    }
    for (i = 0; i < 9; i++) {
        int x = MODE_X + (i < 5 ? 13 * i : 52 * (i - 5) / 3), y = MODE_Y + (i < 5 ? 0 : 20);
        MIX(h, icon[i]);
        MIX(h, color[i]);
        if (!draw || icon[i] == NONE)
            continue;
        icon_blit(mode_icons[icon[i]], 10, 10, x, y, color[i]);
        if (i == 2)
            small_digit(n, x + 3, y + 1, color[2]);
    }
    MIX(h, n);
    return h;
}

/* A bar that fills upward: its frame, h rows high, and fill rows of it. */
static void gauge(int x, uint8_t h, uint8_t fill, uint8_t edge, uint8_t color)
{
    gfx_SetColor(C_SPACE);
    gfx_FillRectangle(x + 1, GAUGE_B - h + 2, GAUGE_W - 2, h - 2);
    gfx_SetColor(edge);
    gfx_Rectangle(x, GAUGE_B - h + 1, GAUGE_W, h);
    if (fill) {
        gfx_SetColor(color);
        gfx_FillRectangle(x + 2, GAUGE_B - 1 - fill, GAUGE_W - 4, fill);
    }
}

/* Where v m/s is on the server's ladder of set speeds, in eighths of a step:
 * on a straight scale a fight's speeds would not show beside a drive's best. */
static uint8_t speed_steps(uint32_t v)
{
    static const uint32_t ladder[] = {          /* up to 0.1c, then steps of 0.05c */
        0, 10, 25, 50, 100, 150, 200, 300, 500, 1000, 2000, 5000, 10000, 20000, 50000,
        100000, 200000, 500000, 1000000, 2997925, 5995849, 14989623, 29979246};
    enum { LAST = sizeof ladder / sizeof ladder[0] - 1 };
    uint8_t i;
    if (v >= ladder[LAST]) {
        v = (v - ladder[LAST]) / 1873703u;      /* an eighth of 0.05c */
        return v > 255 - LAST * 8 ? 255 : (uint8_t)(LAST * 8 + v);
    }
    for (i = 1; v >= ladder[i]; i++)
        ;
    return (uint8_t)((i - 1) * 8 + (v - ladder[i - 1]) * 8 / (ladder[i] - ladder[i - 1]));
}

/* v of max, in rows of the speed bar. */
static uint8_t speed_rows(uint8_t v, uint8_t max)
{
    if (!max)
        return 0;
    return v >= max ? SPEED_H - 4 : (uint8_t)(v * (unsigned)(SPEED_H - 4) / max);
}

#define DOCK_SPEED 30                        /* m/s: the most a station takes */

/* The speed, of the most the drive gives: sublight, or the warp factor. The
 * mark beside it is the speed it is set to. Worked out once for both buffers. */
static void draw_speed(const msg_status_t *st)
{
    static uint32_t speed, set_speed, max_speed;
    static uint8_t warp_now, warp_set, warp_max, now, set;
    static bool known;
    uint8_t warp = st->flags & STF_WARPING ? st->warp_now : 0, edge, color;
    int y;

    if (!known || speed != st->speed || set_speed != st->set_speed || max_speed != st->max_speed ||
        warp_now != warp || warp_set != st->warp_set || warp_max != st->warp_max) {
        known = true;
        speed = st->speed;
        set_speed = st->set_speed;
        max_speed = st->max_speed;
        warp_now = warp;
        warp_set = st->warp_set;
        warp_max = st->warp_max;
        if (warp) {
            now = speed_rows(warp, warp_max);
            set = speed_rows(warp_set, warp_max);
        } else {
            uint8_t top = speed_steps(max_speed);
            now = speed_rows(speed_steps(speed), top);
            set = speed_rows(speed_steps(set_speed), top);
        }
    }
    edge = warp ? C_BLUE : speed <= DOCK_SPEED ? C_CYAN : C_GREY;
    color = warp ? C_LTBLUE : speed <= DOCK_SPEED ? C_CYAN : C_GREEN;
    gauge(SPEED_X, SPEED_H, now, edge, color);
    y = GAUGE_B - 1 - (set ? set : 1);
    gfx_SetColor(C_WHITE);
    gfx_HorizLine(SPEED_X - 3, y, 3);
    gfx_VertLine(SPEED_X - 3, y - 1, 3);
}

/* One part of it, over C_PANEL. */
static void draw_hud_part(uint8_t part, uint32_t now)
{
    const msg_status_t *st = &world.st;

    switch (part) {
    case HP_SHIP:
        draw_shield(8, HUD_Y + 3);
        draw_sections(14, HUD_Y + 8, now);
        break;
    case HP_WEAPONS:
        draw_weapons();
        break;
    case HP_SPEED:
        draw_speed(st);
        break;
    case HP_ENERGY:                      /* the capacitor: a battery */
        gfx_SetColor(C_GREY);
        gfx_FillRectangle(BATT_X + 3, GAUGE_B - BATT_H - 2, GAUGE_W - 6, 3);
        gauge(BATT_X, BATT_H, (uint8_t)(st->capacitor * (unsigned)(BATT_H - 4) / 100u), C_GREY,
              st->capacitor < 20 ? C_RED : C_YELLOW);
        break;
    default:
        status_icons(st, now, true);
        break;
    }
}

static void draw_hud(uint32_t now)
{
    uint8_t i;
    gfx_SetColor(C_PANEL);
    gfx_FillRectangle(0, HUD_Y, 320, 240 - HUD_Y);
    gfx_SetColor(C_DKCYAN);
    gfx_HorizLine(0, HUD_Y, 320);
    for (i = 0; i < HP_N; i++)
        draw_hud_part(i, now);
    draw_radar(RADAR_X, RADAR_Y, RADAR_R);
}

/* The parts of the HUD in buffer b that show something else by now. */
static void update_hud(uint8_t b, const unsigned *sig, uint32_t now)
{
    static const struct { uint8_t x, y, w, h; } box[HP_N] = {
        {4, 1, 62, 47}, {MID_L, 4, MID_R - MID_L + 1, 39}, {SPEED_X - 3, 5, GAUGE_W + 3, 37},
        {BATT_X, 5, GAUGE_W, 37}, {MODE_X, 8, MODE_W, 30} };
    uint8_t i;
    for (i = 0; i < HP_N; i++) {
        if (hud_part[b][i] == sig[i])
            continue;
        gfx_SetColor(C_PANEL);
        gfx_FillRectangle_NoClip(box[i].x, HUD_Y + box[i].y, box[i].w, box[i].h);
        draw_hud_part(i, now);
    }
}

static void draw_overlays(uint32_t now)
{
    static char label[35]; /* 10 digits + 17 literal + 3,3 + NUL */
    static uint32_t credits;
    static uint8_t sx, sy;
    static int width;
    uint8_t i;
    bool chatting = world.chat_open;
    uint8_t shown = chatting ? LOG_LINES : LOG_SHOWN;
    bool fresh = chatting || (uint32_t)(now - world.log_ms) < 8000u;

    /* message log, top-left: newest message bright, older lines dim; with
     * the chat window open, more of it, kept up, and every chat line bright;
     * with the console open, the lines it is scrolled to instead */
    if (world.hist_open) {
        for (i = 0; i < HIST_SHOWN; i++) {
            uint8_t age = world.hist_at + HIST_SHOWN - 1 - i;
            if (age < world.hist_n)
                log_line(game_hist_line(age), 2, 2 + i * 9, true);
        }
        shown = 0;
    }
    for (i = 0; i < shown; i++) {
        const log_line_t *l = game_log_line(shown - 1 - i);
        if (!l->text[0])
            continue;
        if (!chatting && (uint32_t)(now - world.log_ms) > 12000u)
            break;
        log_line(l, 2, 2 + i * 9, fresh && (l->msg == world.log_msg ||
                                            (chatting && LOG_IS_CHAT(l->channel))));
    }

    /* sector + credits, bottom-right of the view */
    if (!label[0] || credits != world.credits || sx != world.sx || sy != world.sy) {
        char *p;
        credits = world.credits;
        sx = world.sx;
        sy = world.sy;
        p = fmt_u32(label, credits);
        memcpy(p, " credits  Sector ", 17);
        p = fmt_uint(p + 17, sx, 1);
        *p++ = ',';
        p = fmt_uint(p, sy, 1);
        *p = '\0';
        width = (int)gfx_GetStringWidth(label);
    }
    text_width(label, VIEW_W - 2 - width, VIEW_H - 10,
               (uint32_t)(now - world.credit_flash_ms) < 3000u && world.credit_flash_ms
                   ? C_YELLOW : glow_on ? C_WHITE : C_DIM, width);   /* (a shadow took 8 ms) */

    /* the reactor's gas, bottom-left: % of the tank */
    if (world.st.gas != GAS_NONE) {
        static char gas[10] = "Gas ";
        static uint8_t shown_pct = 255;
        uint8_t pct = world.st.gas & (uint8_t)~GAS_INTAKE;
        if (pct != shown_pct) {
            char *p = fmt_uint(gas + 4, pct, 1);
            shown_pct = pct;
            *p++ = '%';
            *p = '\0';
        }
        text(gas, 2, VIEW_H - 10, world.st.gas & GAS_INTAKE ? C_GREEN : pct <= 10 ? C_RED :
             pct <= 25 ? C_ORANGE : glow_on ? C_WHITE : C_DIM);
    }

    if (world.hist_open)
        return;                      /* the rest would be drawn across the lines */
    if (world.hint.text[0] && !(world.st.flags & STF_DESTROYED))
        text(world.hint.text, 2, VIEW_H - 20, world.hint.color);
#if defined(EXPANCE_PROBE) && !defined(DEBUG)   /* no console on hardware */
    text(probe_text[0], 2, VIEW_H - 28, C_YELLOW);
    text(probe_text[1], 2, VIEW_H - 19, C_YELLOW);
#endif
    if (world.st.flags & STF_DESTROYED) {
        text_scale(2);
        text_center("SHIP LOST", 70, (now & 512) ? C_RED : C_ORANGE);
        text_scale(1);
        text_center("Awaiting a new commission...", 96, C_GREY);
    } else if (world.st.flags2 & STF2_BLACKOUT) {
        text_scale(2);
        text_center("POWER FAILURE", 52, (now & 512) ? C_RED : C_ORANGE);
        text_scale(1);
        text_center("Systems back at 25% charge - [trace] shed load", 72, C_GREY);
    } else if (world.st.flags & STF_BROWNOUT) {
        if (now & 512)
            text_center("Low power - [trace] to shed load", 62, C_ORANGE);
    } else if (world.st.flags & STF_DOCKED) {
        text_center("Docked - [y=] station", 60, C_CYAN);
    }
    if (world.alert_ms && (uint32_t)(now - world.alert_ms) < 6000u && (now & 768)) {
        text_center(world.alert_text[0], 40, C_RED);     /* (under the log's lines) */
        if (world.alert_text[1][0])
            text_center(world.alert_text[1], 50, C_RED);
        else if (world.alert_text[0][0] == 'A')          /* "ALERT: ... turned hostile" */
            text_center("[graph] tactical", 50, C_GREY);
    }
}

/* ---- chat window (over the HUD while [ln] is open) ------------------ */
#define HUD_SIG_HUD  1u
#define HUD_SIG_CHAT 2u                  /* hud_sig while the chat window is up */
#define HUD_SIG_HIST 4u                  /* ... or the console */
#define CHAT_Y       HUD_Y
#define CHAT_BOX_Y   (CHAT_Y + 14)
#define CHAT_BOX_H   17
#define CHAT_TEXT_X  22
#define CHAT_NOTE_MS 2500u
static uint32_t chat_sig[2];

static const char *const chat_modes[] = {"ABC", "abc", "123", "123"};

/* Filled box with a 1-pixel edge and its corners rounded off to bg. */
static void round_box(int x, int y, int w, int h, uint8_t fill, uint8_t edge, uint8_t bg)
{
    gfx_SetColor(fill);
    gfx_FillRectangle_NoClip(x, (uint8_t)y, w, (uint8_t)h);
    gfx_SetColor(edge);
    gfx_Rectangle_NoClip(x, (uint8_t)y, w, (uint8_t)h);
    gfx_SetColor(bg);
    gfx_SetPixel(x, (uint8_t)y);
    gfx_SetPixel(x + w - 1, (uint8_t)y);
    gfx_SetPixel(x, (uint8_t)(y + h - 1));
    gfx_SetPixel(x + w - 1, (uint8_t)(y + h - 1));
}

/* "key word   key word ..." centred on row y: keys cyan, words grey. */
static void chat_keys(const char *const *pairs, uint8_t n, int y)
{
    uint8_t i;
    int w = 0, x;
    for (i = 0; i < n; i++)
        w += 8 * (int)(strlen(pairs[i]) + (i & 1 ? (i + 1 < n ? 3 : 0) : 1));
    x = (320 - w) / 2;
    for (i = 0; i < n; i++) {
        text(pairs[i], x, y, i & 1 ? C_GREY : C_CYAN);
        x += 8 * (int)(strlen(pairs[i]) + (i & 1 ? 3 : 1));
    }
}

static bool chat_note_fresh(uint32_t now)
{
    return world.chat_note && (uint32_t)(now - world.chat_note_ms) < CHAT_NOTE_MS;
}

/* What the chat window shows, hashed (the caret blinks twice a second). */
static uint32_t chat_signature(uint32_t now)
{
    unsigned h = 0x6C1Du;
    const char *p;
    MIX(h, world.chat_len);
    MIX(h, world.chat_mode);
    MIX(h, (unsigned)((now >> 9) & 1u));
    MIX(h, chat_note_fresh(now) ? (unsigned)(uintptr_t)world.chat_note : 0u);
    for (p = world.chat_text; *p; p++)
        MIX(h, (uint8_t)*p);
    return (uint32_t)(h & 0xFFFFFFu) | 1u;
}

static void draw_chat_panel(uint32_t now)
{
    static const char *const keys[] = {"enter", "send", "alpha", "mode", "clear", "close"};
    static const char *const syms[] = {"sto", "!", "x2", "?", "x-1", "'", "enter", "send"};
    char buf[8], *p;
    const char *shown = world.chat_text;
    uint8_t len = world.chat_len, mode = world.chat_mode & 3u;
    int x;

    gfx_SetClipRegion(0, 0, 320, 240);
    gfx_SetColor(C_PANEL);
    gfx_FillRectangle_NoClip(0, CHAT_Y, 320, 240 - CHAT_Y);
    gfx_SetColor(C_DKCYAN);                      /* the window's top edge, and its tab */
    gfx_HorizLine_NoClip(0, CHAT_Y, 320);
    gfx_FillRectangle_NoClip(0, CHAT_Y, 44, 11);
    text("CHAT", 6, CHAT_Y + 2, C_WHITE);
    text("all pilots + web", 52, CHAT_Y + 2, C_DIM);

    /* the mode, a pill, and how much of the line is used */
    round_box(222, CHAT_Y + 1, 31, 11, C_DKBLUE, C_CYAN, C_PANEL);
    text(chat_modes[mode], 226, CHAT_Y + 3, C_CYAN);
    p = fmt_uint(buf, len, 1);
    *p++ = '/';
    p = fmt_uint(p, CHAT_MAX, 1);
    *p = '\0';
    text(buf, 316 - 8 * (int)(p - buf), CHAT_Y + 3,
         len >= CHAT_MAX ? C_RED : len >= CHAT_MAX - 8 ? C_ORANGE : C_GREY);

    /* the line: a prompt, the newest part that fits, a blinking caret */
    round_box(3, CHAT_BOX_Y, 314, CHAT_BOX_H, C_SPACE, C_CYAN, C_PANEL);
    text(">", 10, CHAT_BOX_Y + 5, C_GREEN);
    x = CHAT_TEXT_X;
    if (len > 35) {                              /* scrolled: the start is off to the left */
        shown += len - 35;
        text("<", CHAT_TEXT_X - 2, CHAT_BOX_Y + 5, C_DIM);
        x += 6;
        shown++;
    }
    if (len)
        text(shown, x, CHAT_BOX_Y + 5, C_WHITE);
    else
        text("Say something...", x + 4, CHAT_BOX_Y + 5, C_DIM);
    if (!((now >> 9) & 1u)) {
        gfx_SetColor(C_CYAN);
        gfx_FillRectangle_NoClip(x + 8 * (int)strlen(shown) + (len ? 1 : 0), CHAT_BOX_Y + 4, 2, 10);
    }

    /* the keys, or what just happened */
    if (chat_note_fresh(now))
        text_center(world.chat_note, CHAT_Y + 37, C_ORANGE);
    else if (mode == TEXT_SYMBOLS)
        chat_keys(syms, 8, CHAT_Y + 37);
    else
        chat_keys(keys, 6, CHAT_Y + 37);
}

/* ---- console (the same window, while [log] is open) ------------------ */
static uint32_t hist_signature(void)
{
    return ((uint32_t)world.hist_n << 8 | world.hist_at) + 1u;
}

static void draw_hist_panel(void)
{
    static const char *const keys[] = {"up/down", "line", "< >", "page", "clear", "close"};
    char buf[16], *p = buf;
    uint8_t most = world.hist_n > HIST_SHOWN ? world.hist_n - HIST_SHOWN : 0;

    gfx_SetClipRegion(0, 0, 320, 240);
    gfx_SetColor(C_PANEL);
    gfx_FillRectangle_NoClip(0, CHAT_Y, 320, 240 - CHAT_Y);
    gfx_SetColor(C_DKCYAN);
    gfx_HorizLine_NoClip(0, CHAT_Y, 320);
    gfx_FillRectangle_NoClip(0, CHAT_Y, 36, 11);
    text("LOG", 6, CHAT_Y + 2, C_WHITE);
    text("chat, alerts, messages", 44, CHAT_Y + 2, C_DIM);
    p = fmt_uint(p, world.hist_n, 1);
    memcpy(p, " lines", 7);
    text(buf, 316 - 8 * (int)strlen(buf), CHAT_Y + 3, C_GREY);

    /* where the lines shown are among all of them: oldest left, newest right */
    round_box(3, CHAT_BOX_Y, 314, CHAT_BOX_H, C_SPACE, C_CYAN, C_PANEL);
    {
        unsigned n = world.hist_n ? world.hist_n : 1;
        unsigned w = most ? 306u * HIST_SHOWN / n : 306u;
        unsigned x = most ? (306u - w) * (unsigned)(most - world.hist_at) / most : 0;
        gfx_SetColor(world.hist_at ? C_DKCYAN : C_CYAN);
        gfx_FillRectangle_NoClip(7 + x, CHAT_BOX_Y + 5, w, 7);
    }
    chat_keys(keys, 6, CHAT_Y + 37);
}

#define HUD_MIX(b) MIX(h, b)

/* What the radar shows, hashed: the contacts and the locked ships. */
static uint32_t radar_signature(void)
{
    unsigned h = 0x2C5Fu;
    const uint8_t *p;
    unsigned n;
    HUD_MIX(world.ncontacts);
    HUD_MIX(world.st.target_id & 0xFF);
    HUD_MIX(world.st.target_id >> 8);
    for (n = 0; n < EXTRA_MAX; n++) {
        HUD_MIX(world.st.extra[n] & 0xFF);
        HUD_MIX(world.st.extra[n] >> 8);
    }
    for (p = world.contacts, n = (unsigned)world.ncontacts * CONTACT_BYTES; n--; p++)
        HUD_MIX(*p);
    return (uint32_t)(h & 0xFFFFFFu) | 1u;
}
#undef HUD_MIX

/* What each part of the flight HUD shows, hashed: the status fields it
 * draws, hit highlights and, only while something blinks, the blink phase. */
static void hud_signature(unsigned *sig, uint32_t now)
{
    const msg_status_t *st = &world.st;
    unsigned h = 0x5A17u;
    const uint8_t *p;
    unsigned n;
    uint8_t i, blink = 0;

#define HUD_MIX(b) MIX(h, b)
#define HUD_MIX_FROM(a, z) \
    for (p = (const uint8_t *)&st->a, n = (unsigned)(offsetof(msg_status_t, z) - offsetof(msg_status_t, a)); n--; p++) \
        HUD_MIX(*p)
    HUD_MIX_FROM(sec, weapon_sel);              /* the sections, the shield's facets */
    for (i = 0; i < NSECT; i++) {
        HUD_MIX(world.hit_flash[i]);
        if (st->sec[i].heat > 100)
            blink = (now & 128) ? 1 : 2;        /* heat_color() */
    }
    HUD_MIX(blink);
    sig[HP_SHIP] = h;
    h = 0x5A17u;
    HUD_MIX_FROM(weapon_sel, target_id);
    sig[HP_WEAPONS] = h;
    sig[HP_STATUS] = status_icons(st, now, false);
    h = 0x5A17u;
    HUD_MIX_FROM(speed, capacitor);
    HUD_MIX(st->flags & STF_WARPING);
    sig[HP_SPEED] = h;
    h = 0x5A17u;
    HUD_MIX(st->capacitor);
    sig[HP_ENERGY] = h;
#undef HUD_MIX_FROM
#undef HUD_MIX
}

/* The overlays over the view, after the VIEW ops: the target's arrow and
 * label, the cockpit struts and the text. Measuring (no drawing) builds ovl_h and the
 * tiles they cover. */
static void play_overlays(const marks_t *m, uint32_t now)
{
    uint8_t i;
    for (i = 0; i < m->n; i++) {
        const uint8_t *p = &world.view[m->arrow[i]];
        draw_arrow(p[2], p[1], false);
    }
    if (m->target >= 0) {
        const uint8_t *p = &world.view[m->target];
        int x0, y0, x1, y1;
        if (p[0] == OP_ARROW)
            draw_arrow(p[2], p[1], true);
        else if (op_rect(p, &x0, &y0, &x1, &y1) &&
                 x1 >= 0 && y1 >= 0 && x0 < VIEW_W && y0 < VIEW_H)
            target_label((x0 + x1) / 2, y1 + 3);
    }
    if (!(world.st.flags & STF_THIRD))
        draw_cockpit();
    gfx_SetClipRegion(0, 0, 320, 240);
    draw_overlays(now);
}

void render_play(uint32_t now)
{
    static uint16_t offs[MAX_PRIMS];
    /* The diff finishes reading old offsets before tile closure begins. */
    static union {
        uint16_t old_offs[MAX_PRIMS];
        unsigned int box_bits[MAX_PRIMS];
    } scratch;
    uint16_t *old_offs = scratch.old_offs;
    unsigned int *box_bits = scratch.box_bits;
    static uint8_t flag[MAX_PRIMS], box_r0[MAX_PRIMS], box_r1[MAX_PRIMS];
    static tmask_t stale, ovl_new;
    bool warping = (world.st.flags & STF_WARPING) || (world.view_flags & VIEWF_WARP);
    uint8_t b = draw_buf, n, no, i, j, pass;
    marks_t marks, old_marks;
    bool full, grew, same_view = false;
    PROBE_T0();
#ifdef EXPANCE_PROBE
    uint32_t tk = probe_ticks(), tk1;
#define TK(i) do { tk1 = probe_ticks(); probe_tk[i] += tk1 - tk; probe_n[i]++; tk = tk1; } while (0)
#else
#define TK(i) do { } while (0)
#endif

    bool window = world.chat_open || world.hist_open;     /* over the HUD */
    uint8_t sig = world.chat_open ? HUD_SIG_CHAT : window ? HUD_SIG_HIST : HUD_SIG_HUD;
    uint32_t rsig = window ? 0 : radar_signature();
    bool hud_ok = sig == hud_sig[b];
    bool radar_ok = hud_ok && (window || rsig == radar_sig[b]);

    world.chart_valid = false;
    text_scale(1);
    glow_on = (world.view_flags & VIEWF_GLOW) != 0;
    glow_palette();
    n = view_offsets(world.view, world.view_len, world.view_count, offs, &marks);
    TK(PT_SIGS);

    /* Warp streaks invalidate the buffer every frame, so there is no
     * overlay history to measure or save during warp. */
    if (!warping) {
        memset(ovl_new, 0, sizeof ovl_new);
        measuring = true;
        mark = ovl_new;
        ovl_h = 0x3B1Du;
        gfx_SetClipRegion(0, 0, VIEW_W, VIEW_H);
        play_overlays(&marks, now);
        measuring = false;
        mark = NULL;
    }
    TK(PT_MEASURE);

    same_view = !world.view_turn || (vc_len[b] == world.view_len && vc_count[b] == world.view_count &&
                                     !memcmp(cache.ops[b], world.view, world.view_len));
    /* (in a turn every star has moved: finding out what has not costs more
     * than it saves) */
    full = !hud_ok || warping || !vc_valid[b] ||
           glow_on != glow_drawn[b] || !same_view;
    if (full)
        same_view = false;               /* (this buffer is to remember it) */
#ifdef EXPANCE_VERIFY_REDRAW
    if (full) {
        static uint16_t nfull;
        if ((++nfull & 15) == 1)
            dbg_printf("full redraw #%u: hud_ok=%u warp=%u valid=%u\n", nfull,
                       hud_ok, warping, vc_valid[b]);
    }
#endif
    if (full) {
        memset(flag, 1, n);
    } else {
        /* the tiles this buffer has wrong: changed overlays, and ops that
         * are new, gone or changed (walked in step: an inserted or dropped
         * op costs only its own box) */
        if ((ovl_h & 0xFFFFFFu) != ovl_hash[b]) {
            for (i = 0; i < DT_ROWS; i++)
                stale[i] = ovl_tiles[b][i] | ovl_new[i];
        } else {
            memset(stale, 0, sizeof stale);
        }
        same_view = vc_len[b] == world.view_len && vc_count[b] == world.view_count &&
                    !memcmp(cache.ops[b], world.view, world.view_len);
        for (i = 0; same_view && i < SPRITE_MASK; i++)
            if (sprites_changed[b][i])
                same_view = false;
        if (same_view)
            no = j = n;                          /* same VIEW: nothing to diff */
        else
            no = view_offsets(cache.ops[b], vc_len[b], vc_count[b], old_offs, &old_marks), j = 0;
        i = j;
        while (i < no && j < n) {
            const uint8_t *o = &cache.ops[b][old_offs[i]], *w = &world.view[offs[j]];
            if (op_same(o, w, b)) {
                i++;
                j++;
            } else if (i + 1 < no && op_same(&cache.ops[b][old_offs[i + 1]], w, b)) {
                op_tiles_drawn(stale, o, b);                        /* dropped */
                i++;
            } else if (j + 1 < n && op_same(o, &world.view[offs[j + 1]], b)) {
                op_tiles(stale, w);                         /* inserted */
                j++;
            } else {
                op_tiles_drawn(stale, o, b);
                op_tiles(stale, w);
                i++;
                j++;
            }
        }
        for (; i < no; i++)
            op_tiles_drawn(stale, &cache.ops[b][old_offs[i]], b);
        for (; j < n; j++)
            op_tiles(stale, &world.view[offs[j]]);

        TK(PT_DIFF);
        /* every op touching a stale tile is redrawn whole, so its whole box
         * goes stale too (what it overlaps must be redrawn over it) */
        memset(flag, 0, n);
        grew = false;
        for (i = 0; i < DT_ROWS; i++)
            if (stale[i]) {
                grew = true;
                break;
            }
        for (j = 0; grew && j < n; j++) {
            int x0, y0, x1, y1;
            box_bits[j] = 0;
            if (!op_rect(&world.view[offs[j]], &x0, &y0, &x1, &y1) ||
                x1 < 0 || y1 < 0 || x0 >= VIEW_W || y0 >= VIEW_H)
                continue;                        /* draws nothing: never drawn */
            if (x0 < 0) x0 = 0;
            if (y0 < 0) y0 = 0;
            if (x1 >= VIEW_W) x1 = VIEW_W - 1;
            if (y1 >= VIEW_H) y1 = VIEW_H - 1;
            box_bits[j] = tile_cols(x0, x1);
            box_r0[j] = DT_ROW(y0);
            box_r1[j] = DT_ROW(y1);
        }
        for (pass = 0; grew && pass < 8; pass++) {
            grew = false;
            for (j = 0; j < n; j++) {
                unsigned int bits = box_bits[j];
                uint8_t r;
                if (flag[j] || !bits)
                    continue;
                for (r = box_r0[j]; r <= box_r1[j]; r++)
                    if (stale[r] & bits)
                        break;
                if (r > box_r1[j])
                    continue;
                flag[j] = 1;
                /* Only newly marked tiles can affect an earlier op.
                 * Preserve the original eighth-pass full redraw cutoff. */
                for (r = box_r0[j]; r <= box_r1[j]; r++) {
                    unsigned int before = stale[r];
                    stale[r] |= bits;
                    if (before != stale[r] || pass == 7)
                        grew = true;
                }
            }
        }
        TK(PT_CLOSURE);
        if (grew) {                              /* did not settle: redo it all */
            memset(stale, 0xFF, sizeof stale);
            memset(flag, 1, n);
        }
    }

    if (!hud_ok) {
        gfx_SetColor(C_SPACE);
        gfx_FillRectangle_NoClip(0, HUD_Y, 320, 240 - HUD_Y);
    }
    if (full) {
        clear_view();
        glow_drawn[b] = glow_on;
    } else {
        for (i = 0; i < DT_ROWS; i++)
            stale[i] &= DT_ALL;
        clear_tiles(stale);
    }
    TK(PT_CLEAR);
    PROBE_LAP(PR_FILL);
    gfx_SetClipRegion(0, 0, VIEW_W, VIEW_H);
    draw_view(offs, n, flag);
    PROBE_LAP(PR_VIEW);
    if (warping)
        draw_warp_streaks(now);
    TK(PT_CLEAR);
    if (!full)
        only = stale;                    /* unchanged overlays elsewhere: on screen */
    play_overlays(&marks, now);
    only = NULL;
    TK(PT_OVL);

#ifdef EXPANCE_VERIFY_REDRAW
    /* test builds: the partial frame must equal a full redraw, tile by tile */
    if (!full) {
        /* one tile row per frame, rotating (VRAM reads are slow; a wrong
         * pixel stays wrong until something redraws it) */
        static uint16_t th[VIEW_W >> DT_SHIFT];
        static uint32_t checked, bad;
        uint8_t r = (uint8_t)(checked % DT_ROWS), c, y;
        unsigned nbad = 0;
        for (pass = 0; pass < 2; pass++) {
            for (c = 0; c < (VIEW_W >> DT_SHIFT); c++) {
                    unsigned sa = 0, sb = 0;          /* Fletcher-style */
                    uint16_t h;
                    for (y = 0; y < 16; y++) {
                        const uint8_t *q = &gfx_vbuffer[(r << 4) + y][c << 4];
                        const uint8_t *e = q + 16;
                        while (q < e) {
                            sa += *q++;
                            sb += sa;
                        }
                    }
                    h = (uint16_t)(sb ^ (sa << 8));
                    if (!pass)
                        th[c] = h;
                    else if (th[c] != h) {
                        if (!nbad)
                            dbg_printf("REDRAW MISMATCH tile %u,%u", c, r);
                        nbad++;
                    }
                }
            if (!pass) {                         /* now the full redraw */
                clear_view();
                memset(flag, 1, n);
                gfx_SetClipRegion(0, 0, VIEW_W, VIEW_H);
                draw_view(offs, n, flag);
                play_overlays(&marks, now);
            }
        }
        checked++;
        if (nbad) {
            bad++;
            dbg_printf(" (+%u more)\n", nbad - 1);
        }
        if (checked == 1 || !(checked & 15))
            dbg_printf("redraw verify: %lu partial frames, %lu mismatched\n",
                       (unsigned long)checked, (unsigned long)bad);
    }
#endif
    /* what this buffer now holds */
    vc_valid[b] = !warping;
    sprites_drawn(b);
    if (!warping) {
        if (!same_view) {
            vc_len[b] = world.view_len;
            vc_count[b] = world.view_count;
            memcpy(cache.ops[b], world.view, world.view_len);
        }
        ovl_hash[b] = ovl_h & 0xFFFFFFu;
        memcpy(ovl_tiles[b], ovl_new, sizeof ovl_new);
    }

    if (window) {
        uint32_t csig = world.chat_open ? chat_signature(now) : hist_signature();
        if (!hud_ok || csig != chat_sig[b]) {   /* the window, only when it changes */
            if (world.chat_open)
                draw_chat_panel(now);
            else
                draw_hist_panel();
            chat_sig[b] = csig;
        }
        hud_sig[b] = sig;
    } else {
        unsigned parts[HP_N];
        hud_signature(parts, now);
        if (!hud_ok) {
            draw_hud(now);           /* (radar included) */
            hud_sig[b] = sig;
            radar_sig[b] = rsig;
        } else {
            update_hud(b, parts, now);
        }
        memcpy(hud_part[b], parts, sizeof parts);
#ifdef EXPANCE_VERIFY_REDRAW
        if (hud_ok && radar_ok) {    /* the same for the HUD: a few rows a frame */
            static uint8_t at;
            static uint16_t good, wrong;
            unsigned sum[2] = {0, 0};
            uint8_t k, y;
            unsigned x;
            for (k = 0; k < 2; k++) {
                for (y = at; y < at + 6; y++)
                    for (x = 0; x < 320; x++)
                        MIX(sum[k], gfx_vbuffer[HUD_Y + y][x]);
                if (!k)
                    draw_hud(now);
            }
            if (sum[0] != sum[1]) {
                wrong++;
                dbg_printf("HUD MISMATCH rows %u.. flags %02x %02x grav %u gas %u cap %u sh %u nc %u\n", at, world.st.flags,
                           world.st.flags2, world.st.grav, world.st.gas, world.st.capacitor, world.st.shields, world.ncontacts);
            } else if (!(++good & 15)) {
                dbg_printf("hud verify: %u right, %u wrong\n", good, wrong);
            }
            at = at >= 42 ? 0 : (uint8_t)(at + 6);
        }
#endif
    }
    if (!window && !radar_ok && hud_ok) {
        gfx_SetColor(C_PANEL);
        gfx_FillRectangle_NoClip(RADAR_X - RADAR_R - 1, RADAR_Y - RADAR_R - 1,
                                 2 * RADAR_R + 3, 2 * RADAR_R + 3);
        draw_radar(RADAR_X, RADAR_Y, RADAR_R);
        radar_sig[b] = rsig;
    }
    TK(PT_HUDDRAW);
#undef TK
    PROBE_LAP(PR_HUD);
    gfx_SwapDraw();
    draw_buf ^= 1;
    splash_palette(false);
    PROBE_LAP(PR_SWAP);
}

/* ---- shipyard ------------------------------------------------------- */

/* The schematic has the left column to itself (x 0..128): with 4 slots in
 * every section it reaches down to y 219. Everything else is on the right:
 * the design, the hull and one section's slots, then the selected row's
 * details, the ship's stats, the slot being added and the server's answer.
 * Text is 8 px a character: SY_COLS of them fit there. The keys are the two
 * lines at the bottom. */
#define SY_LIST_X   134
#define SY_COLS     22
#define SY_LIST_Y   18
#define SY_ROW_H    11
#define SY_VAL_X    56          /* value column, after "Design"/"Slot 1" */
#define SY_SEC_Y    42          /* the section's name ... */
#define SY_SLOT_Y   53          /* ... and its slots (up to MAX_SLOTS) */
#define SY_INFO_Y   100         /* the selected row: 3 lines */
#define SY_STAT_Y   133         /* the ship: 5 lines of 9 px (6 of 8) */
#define SY_YARD_Y   181         /* the slot being added */
#define SY_NOTE_Y   191         /* the server's answer: 3 lines */
#define SY_KEYS_Y   221

static const char *part_name(uint8_t id)
{
    const part_t *p = game_part(id);
    return id == 0 ? "-- empty --" : p ? p->name : "?";
}

static char *fmt_secs(char *p, uint16_t s)
{
    if (s >= 120u) {
        p = fmt_u32(p, (s + 30u) / 60u);
        memcpy(p, " min", 4);
        return p + 4;
    }
    p = fmt_u32(p, s);
    *p++ = ' ';
    *p++ = 's';
    return p;
}

/* Section box on the schematic: label above, part abbreviations inside. */
static void sy_box(uint8_t s, int x, int y)
{
    const design_t *d = &shipyard.design;
    bool hi = s == shipyard.sec;
    uint8_t i, n = d->n[s];
    int h = 3 + 9 * (n ? n : 1);

    gfx_SetColor(hi ? C_DKBLUE : C_PANEL);
    gfx_FillRectangle(x, y, 40, h);
    gfx_SetColor(hi ? C_CYAN : C_DIM);
    gfx_Rectangle(x, y, 40, h);
    for (i = 0; i < n; i++) {
        const part_t *pt = game_part(d->slot[s][i]);
        text(d->slot[s][i] ? (pt ? pt->abbr : "?") : ".", x + 4, y + 2 + i * 9,
             d->slot[s][i] ? C_WHITE : C_DIM);
    }
    text(section_short[s], x, y - 9, hi ? C_CYAN : C_GREY);
}

static uint8_t sy_item_col[SY_STAT_MAX];
static uint8_t sy_nitems;

static char *sy_add(const char *label, uint8_t color)
{
    char *p = cache.items[sy_nitems];
    sy_item_col[sy_nitems++] = color;
    strcpy(p, label);
    return p + strlen(p);
}

/* Ship stats: "Label value" items flowed left to right. */
static void sy_stats(const msg_design_result_t *r)
{
    static uint8_t line[SY_STAT_MAX];
    static int xs[SY_STAT_MAX];
    char *p;
    uint8_t i, nl = 0, pitch;
    int x = SY_LIST_X;

    sy_nitems = 0;
    if (!shipyard_base())
        fmt_speed(sy_add("Speed ", C_GREY), r->max_speed, 0);
    if (shipyard_base()) {
        /* (it does not travel) */
    } else if (r->warp_max) {
        p = fmt_tenths(sy_add("Warp ", C_GREY), r->warp_max);
        *p = '\0';
    } else {
        sy_add("No warp", C_DIM);
    }
    /* drawn at full load / what the generators make */
    p = fmt_tenths(sy_add("Power ", r->draw > r->gen ? C_ORANGE : C_GREY), r->draw);
    *p++ = '/';
    p = fmt_tenths(p, r->gen);
    *p = '\0';
    if (!shipyard_base()) {
        p = fmt_uint(sy_add("Turn ", C_GREY), r->turn, 1);
        *p = '\0';
    }
    p = fmt_uint(sy_add("Mass ", C_GREY), r->mass, 1);
    *p++ = 't';
    *p = '\0';
    if (r->hold_kg) {
        /* cargo capacity in tonnes, tenths shown when not whole */
        p = sy_add("Hold ", C_GREY);
        p = r->hold_kg % 1000u ? fmt_tenths(p, r->hold_kg / 100u) : fmt_u32(p, r->hold_kg / 1000u);
        *p++ = 't';
        *p = '\0';
    }
    if (r->shields) {
        p = fmt_uint(sy_add("Shields ", C_GREY), r->shields, 1);
        *p = '\0';
    }
    p = fmt_uint(sy_add("Rounds ", r->rockets ? C_GREY : C_DIM), r->rockets, 1);
    *p = '\0';

    for (i = 0; i < sy_nitems; i++) {
        int w = (int)gfx_GetStringWidth(cache.items[i]);
        if (x > SY_LIST_X && x + w > 318) {
            x = SY_LIST_X;
            nl++;
        }
        line[i] = nl;
        xs[i] = x;
        x += w + 6;
    }
    pitch = nl >= 5 ? 8 : 9;
    for (i = 0; i < sy_nitems; i++)
        text(cache.items[i], xs[i], SY_STAT_Y + line[i] * pitch, sy_item_col[i]);
}

static int sy_box_h(uint8_t s)
{
    uint8_t n = shipyard.design.n[s];
    return 3 + 9 * (n ? n : 1);
}

static void sy_schematic(void)          /* nose up */
{
    int mid = 28 + sy_box_h(SEC_FORE) + 12, bot = mid + sy_box_h(SEC_DORSAL) + 11;
    int y = bot + sy_box_h(SEC_VENTRAL) + 12;
    bool tall = y + sy_box_h(SEC_AFT) > SY_KEYS_Y;  /* 5 slots a section: ventral goes under port */

    sy_box(SEC_FORE, 46, 28);
    sy_box(SEC_PORT, 4, mid);
    sy_box(SEC_DORSAL, 46, mid);
    sy_box(SEC_STBD, 88, mid);
    if (tall) {
        sy_box(SEC_VENTRAL, 4, mid + sy_box_h(SEC_PORT) + 11);
        sy_box(SEC_AFT, 46, bot);
    } else {
        sy_box(SEC_VENTRAL, 46, bot);
        sy_box(SEC_AFT, 46, y);
    }
}

/* One row of the list: its label and value, "< >" when selected (where
 * there is room for them). */
static void sy_row(uint8_t row, int y, const char *label, const char *value, uint8_t color)
{
    if (row == shipyard.row && !shipyard.picking) {
        gfx_SetColor(C_DKBLUE);
        gfx_FillRectangle(SY_LIST_X - 3, y - 2, 320 - SY_LIST_X + 2, SY_ROW_H);
        gfx_SetColor(C_CYAN);
        gfx_Rectangle(SY_LIST_X - 3, y - 2, 320 - SY_LIST_X + 2, SY_ROW_H);
        if (SY_LIST_X + SY_VAL_X + (int)gfx_GetStringWidth(value) <= 294) {
            text("<", 296, y, C_CYAN);
            text(">", 306, y, C_CYAN);
        }
    }
    text(label, SY_LIST_X, y, C_GREY);
    text(value, SY_LIST_X + SY_VAL_X, y, color);
}

/* "Label 123" at the details' line n */
static void sy_info(const char *label, uint32_t v, const char *unit, uint8_t n)
{
    char buf[32];
    char *p = buf;
    strcpy(p, label);
    p = fmt_u32(p + strlen(p), v);
    strcpy(p, unit);
    text(buf, SY_LIST_X, SY_INFO_Y + n * 10, C_GREY);
}

static void sy_details(const frame_t *f)
{
    char buf[32];
    char *p = buf;

    if (shipyard.row == SY_ROW_TEMPLATE) {
        if (shipyard.tpl != 0xFF)
            text_wrap(world.templates[shipyard.tpl].blurb, SY_LIST_X, SY_INFO_Y, SY_COLS,
                      C_GREY, 3);
    } else if (shipyard.row == SY_ROW_FRAME) {
        if (f) {
            sy_info("Section strength ", f->structure, "", 0);
            sy_info("Core strength ", f->keel, "", 1);
            sy_info("Cost ", f->cost, " cr", 2);
        }
    } else {
        const part_t *pt = game_part(shipyard.design.slot[shipyard.sec]
                                                         [shipyard.row - SY_ROW_SLOTS]);
        if (!pt) {
            text("Empty slot", SY_LIST_X, SY_INFO_Y, C_DIM);
            return;
        }
        text_wrap(pt->blurb, SY_LIST_X, SY_INFO_Y, SY_COLS, C_GREY, 2);
        p = fmt_u32(p, pt->cost);            /* "14000 cr  30t  -18.0PU" */
        memcpy(p, " cr  ", 5);
        p = fmt_uint(p + 5, pt->mass, 1);
        *p++ = 't';
        if (pt->power) {
            *p++ = ' ';
            *p++ = ' ';
            *p++ = pt->power < 0 ? '-' : '+';
            p = fmt_tenths(p, (uint32_t)(pt->power < 0 ? -pt->power : pt->power));
            *p++ = 'P';
            *p++ = 'U';
        }
        *p = '\0';
        text(buf, SY_LIST_X, SY_INFO_Y + 20, C_DIM);
    }
}

/* ALPHA in a refit: which section gets a new slot, from the ship's SYSTEMS
 * (room per section, what it takes). In place of the list and the details. */
static void sy_picker(void)
{
    const msg_systems_t *sy = &world.systems;
    char buf[32];
    char *p;
    uint8_t s;
    int y = SY_LIST_Y + 15;

    gfx_SetColor(C_CYAN);
    gfx_Rectangle(SY_LIST_X - 4, SY_LIST_Y - 2, 320 - SY_LIST_X + 4, SY_STAT_Y - SY_LIST_Y);
    text("Add a slot to:", SY_LIST_X, SY_LIST_Y + 2, C_CYAN);
    for (s = 0; s < NSECT; s++, y += SY_ROW_H) {
        bool room = world.have_systems && (sy->slot_mask >> s) & 1;
        if (s == shipyard.pick) {
            gfx_SetColor(C_DKBLUE);
            gfx_FillRectangle(SY_LIST_X - 3, y - 2, 320 - SY_LIST_X + 2, SY_ROW_H);
            text(">", SY_LIST_X, y, C_CYAN);
        }
        text(section_names[s], SY_LIST_X + 10, y, room ? C_WHITE : C_DIM);
        text(!world.have_systems ? "..." : room ? "+1 slot" : "full", SY_LIST_X + 100, y,
             room ? C_GREEN : C_DIM);
    }
    if (world.have_systems) {                /* what one takes, and what is aboard */
        uint16_t have = sy->plates[sy->hull_alloy];
        p = buf;
        memcpy(p, "Kit 1/", 6);
        p = fmt_uint(p + 6, sy->kits, 1);
        memcpy(p, " Plates ", 8);
        p = fmt_uint(p + 8, sy->slot_plates, 1);
        *p++ = '/';
        p = fmt_uint(p, have, 1);
        *p = '\0';
        text(buf, SY_LIST_X, y + 2, sy->kits && have >= sy->slot_plates ? C_GREY : C_ORANGE);
    }
    text(world.have_systems && sy->slot_jobs ? "ENTER add DEL stop job" : "ENTER add  CLEAR close",
         SY_LIST_X, y + 13, C_DIM);
}

/* The slot being added: "Fore slot: 45 s +1" */
static void sy_yard(void)
{
    const msg_systems_t *sy = &world.systems;
    char buf[32];
    char *p = buf;

    if (!shipyard.refit || !world.have_systems || !sy->slot_jobs)
        return;
    strcpy(p, section_short[sy->slot_section]);
    p += strlen(p);
    memcpy(p, " slot: ", 7);
    p = fmt_secs(p + 7, sy->slot_left);
    if (sy->slot_jobs > 1) {
        *p++ = ' ';
        *p++ = '+';
        p = fmt_uint(p, sy->slot_jobs - 1u, 1);
    }
    *p = '\0';
    text(buf, SY_LIST_X, SY_YARD_Y, C_YELLOW);
}

void render_shipyard(uint32_t now)
{
    const msg_design_result_t *r = &world.result;
    uint8_t i, s = shipyard.sec;
    char buf[44];
    char *p;
    const frame_t *f = game_frame(shipyard.design.frame);
    bool base = shipyard_base();
    /* a station's is paid from its pool, which only the result tells */
    uint32_t purse = !base ? world.credits : world.have_result ? r->credits : 0;

    frame_begin();
    world.chart_valid = false;
    draw_starfield(0x5A1Du, 0, 0, 240);      /* (still: drifting, it had to be drawn all the time) */

    text(base ? "STATION BUILD" : "SHIPYARD", 4, 3, C_CYAN);
    /* wallet, and what launching this design would charge or refund */
    p = buf;
    if (world.have_result && r->charge != 0) {
        if (r->charge > 0) {
            memcpy(p, "Cost ", 5);
            p = fmt_u32(p + 5, (uint32_t)r->charge);
        } else {
            memcpy(p, "Refund ", 7);
            p = fmt_u32(p + 7, (uint32_t)(-r->charge));
        }
        memcpy(p, " of ", 4);
        p += 4;
    }
    p = fmt_u32(p, purse);
    memcpy(p, " cr", 4);
    if (!base || world.have_result)
        text(buf, 316 - (int)gfx_GetStringWidth(buf), 3,
             world.have_result && r->charge > 0 && (uint32_t)r->charge > purse ? C_RED : C_GREEN);
    gfx_SetColor(C_DKCYAN);
    gfx_HorizLine(0, 13, 320);

    sy_schematic();

    gfx_SetColor(C_PANEL);                   /* (no stars behind the text) */
    gfx_FillRectangle(SY_LIST_X - 4, SY_LIST_Y - 2, 320 - SY_LIST_X + 4,
                      SY_KEYS_Y - SY_LIST_Y);
    if (shipyard.picking) {
        sy_picker();
    } else {
        sy_row(SY_ROW_TEMPLATE, SY_LIST_Y, "Design",
               shipyard.tpl == 0xFF ? "(custom)" : world.templates[shipyard.tpl].name,
               C_YELLOW);
        sy_row(SY_ROW_FRAME, SY_LIST_Y + SY_ROW_H, "Hull", f ? f->name : "?", C_YELLOW);
        /* the section: its name and armor (from the last DESIGN_RESULT) */
        p = buf;
        strcpy(p, section_names[s]);
        p += strlen(p);
        if (world.have_result) {
            memcpy(p, " armor ", 7);
            p = fmt_uint(p + 7, r->armor[s], 1);
        }
        *p = '\0';
        text(buf, SY_LIST_X, SY_SEC_Y, C_CYAN);
        text("+/-", 316 - (int)gfx_GetStringWidth("+/-"), SY_SEC_Y, C_DKCYAN);
        for (i = 0; i < shipyard.design.n[s]; i++) {
            uint8_t pid = shipyard.design.slot[s][i];
            memcpy(buf, "Slot ", 5);
            *fmt_uint(buf + 5, i + 1u, 1) = '\0';
            sy_row((uint8_t)(SY_ROW_SLOTS + i),
                   SY_SLOT_Y + i * (shipyard.design.n[s] > 4 ? SY_ROW_H - 2 : SY_ROW_H), buf, part_name(pid),
                   pid ? C_WHITE : C_DIM);
        }
        sy_details(f);
    }

    /* stats from the server, the slot being added, the server's answer */
    if (world.have_result)
        sy_stats(r);
    sy_yard();
    if (shipyard.launching)
        text(base ? "Building..." : "Commissioning...", SY_LIST_X, SY_NOTE_Y, (now & 256) ? C_GREEN : C_DKGREEN);
    else if (world.sys_note[0] && (uint32_t)(now - world.sys_note_ms) < SYS_NOTE_MS)
        text_wrap(world.sys_note, SY_LIST_X, SY_NOTE_Y, SY_COLS, C_ORANGE, 3);
    else if (world.have_result)
        text_wrap(r->text, SY_LIST_X, SY_NOTE_Y, SY_COLS, r->ok ? C_GREEN : C_RED, 3);

    text("+/- section  < > part  DEL empty", 4, SY_KEYS_Y, C_DIM);
    text(base ? "ENTER build it  CLEAR back" :
         shipyard.refit ? "ENTER refit  ALPHA add slot  CLEAR back" : "ENTER launch  CLEAR quit",
         4, SY_KEYS_Y + 10, C_DIM);
    frame_end();
}

/* ---- [graph] map: sector chart + sensors, galaxy grid --------------- */

#define CH_X0   2
#define CH_Y0   14
#define CH_W    198
#define CH_H    200
#define CH_CX   (CH_X0 + CH_W / 2)
#define CH_CY   (CH_Y0 + CH_H / 2)
#define CH_R    96            /* px from the centre to the chart edge */
#define PANEL_X 206
#define LIST_ROWS 8
#define PANEL_COLS 14          /* text columns in the panel */
#define LS_PER_KM (1.0f / 299792.458f)

/* chart radius (light-seconds) per zoom step, closest first */
static const float zoom_ls[MAP_ZOOMS] = {
    0.0002f, 0.01f, 0.1f, 1.0f, 10.0f, 100.0f, 1000.0f, 10000.0f, 40000.0f,
};
static const char *const zoom_label[MAP_ZOOMS] = {
    "60 km", "3000 km", "0.1 lt-sec", "1 lt-sec", "10 lt-sec", "100 lt-sec",
    "1k lt-sec", "10k lt-sec", "40k lt-sec",
};

static float fix_to_ls(int32_t v)
{
    return (float)v / 65536.0f;
}

/* Compact distance for the body list (<= 5 chars, light-seconds). */
static char *fmt_ls_short(char *p, float d)
{
    if (d >= 10000.0f) {
        p = fmt_u32(p, (uint32_t)(d / 1000.0f));
        *p++ = 'k';
    } else if (d >= 100.0f) {
        p = fmt_u32(p, (uint32_t)d);
    } else if (d >= 0.1f) {
        p = fmt_tenths(p, (uint32_t)(d * 10.0f + 0.5f));
    } else {
        memcpy(p, "<.1", 3);
        p += 3;
    }
    return p;
}

/* Precise distance: metres/km below 1 light-second, else "12.3 lt-sec". */
static char *fmt_ls_long(char *p, float d)
{
    if (d < 1.0f) {
        p = fmt_range(p, (uint32_t)(d * (float)LIGHT_SPEED));
    } else {
        p = fmt_tenths(p, (uint32_t)(d * 10.0f + 0.5f));
        memcpy(p, " lt-sec", 7);
        p += 7;
    }
    return p;
}

static float body_dist(uint8_t i)
{
    chart_body_t *c = &cache.chart.bodies[i];
    if (!c->have_distance) {
        const body_t *b = &world.bodies[i];
        float dx = fix_to_ls(b->x - world.st.x), dy = fix_to_ls(b->y - world.st.y);
        float dz = fix_to_ls(b->z - world.st.z);
        c->distance = sqrtf(dx * dx + dy * dy + dz * dz);
        c->have_distance = true;
    }
    return c->distance;
}

/* Chart position of a point dx, dy (ls from the ship). False if far off. */
static bool chart_xy(float dx, float dy, float scale, int *x, int *y)
{
    float px = dx * scale, py = dy * scale;
    if (px < -3000.0f || px > 3000.0f || py < -3000.0f || py > 3000.0f)
        return false;
    *x = CH_CX + (int)px;
    *y = CH_CY - (int)py;
    return true;
}

/* Geometry is static within a SECTOR. Distances are lazy because only
 * the visible list rows and the course footer need them. */
static void chart_prepare(const map_view_t *mv)
{
    uint8_t zoom = mv->zoom < MAP_ZOOMS ? mv->zoom : 0;
    uint8_t i;
    bool moved = !world.chart_valid || cache.chart.x != world.st.x || cache.chart.y != world.st.y;
    /* A galaxy frame can still use distances in the course footer. */
    bool project = mv->mode != MAP_GALAXY && (moved || cache.chart.zoom != zoom);
    bool distances = moved || cache.chart.z != world.st.z;
    if (!project && !distances)
        return;
    if (project) {
        cache.chart.scale = (float)CH_R / zoom_ls[zoom];
        cache.chart.zoom = zoom;
    } else if (moved) {
        cache.chart.zoom = MAP_ZOOMS; /* reproject on returning to the chart */
    }
    for (i = 0; i < world.nbodies; i++) {
        chart_body_t *c = &cache.chart.bodies[i];
        if (distances)
            c->have_distance = false;
        if (project) {
            const body_t *b = &world.bodies[i];
            float scale = cache.chart.scale;
            c->visible = chart_xy(fix_to_ls(b->x - world.st.x), fix_to_ls(b->y - world.st.y),
                                  scale, &c->x, &c->y);
            if (c->visible) {
                float rp = (float)b->radius_km * LS_PER_KM * scale;
                c->radius = rp > 999.0f ? 999u : (unsigned)rp;
            }
        }
    }
    cache.chart.x = world.st.x;
    cache.chart.y = world.st.y;
    cache.chart.z = world.st.z;
    world.chart_valid = true;
}

static void chart_body(const body_t *b, uint8_t i, bool sel, bool course, uint32_t now)
{
    const chart_body_t *c = &cache.chart.bodies[i];
    int x, y;
    unsigned r;
    if (!c->visible)
        return;
    x = c->x;
    y = c->y;
    r = c->radius;
    switch (b->kind) {
    case BODY_STAR:
        gfx_SetColor(C_YELLOW);
        gfx_FillCircle(x, y, r < 3 ? 3 : r);
        gfx_SetColor(C_ORANGE);
        gfx_Circle(x, y, (r < 3 ? 3 : r) + 2);
        break;
    case BODY_PLANET:
        gfx_SetColor((i % 3) == 0 ? C_BLUE : (i % 3) == 1 ? C_DKGREEN : C_BROWN);
        gfx_FillCircle(x, y, r < 2 ? 2 : r);
        gfx_SetColor(C_LTBLUE);
        gfx_Circle(x, y, (r < 2 ? 2 : r) + 1);
        break;
    case BODY_STATION:
        gfx_SetColor(C_CYAN);
        gfx_Rectangle(x - 2, y - 2, 5, 5);
        break;
    case BODY_ASTEROIDS:
        gfx_SetColor(C_GREY);
        if (r > 2 && r < 400) {
            uint8_t a;
            for (a = 0; a < 32; a++)  /* dotted ring */
                gfx_SetPixel((uint24_t)(x + ((icos8((uint8_t)(a * 8)) * (int)r) >> 7)),
                             (uint8_t)(y + ((isin8((uint8_t)(a * 8)) * (int)r) >> 7)));
        }
        gfx_FillRectangle(x - 1, y - 1, 2, 2);
        gfx_SetPixel((uint24_t)(x + 2), (uint8_t)(y + 1));
        break;
    case BODY_NEBULA:
        gfx_SetColor(C_DKPURPLE);
        if (r < 400)
            gfx_Circle(x, y, r < 4 ? 4 : r);
        break;
    case BODY_BLACKHOLE:          /* dark, ringed by what falls in */
        gfx_SetColor(C_SPACE);
        gfx_FillCircle(x, y, r < 2 ? 2 : r);
        gfx_SetColor(C_ORANGE);
        gfx_Circle(x, y, (r < 2 ? 2 : r) + 2);
        gfx_SetColor(C_RED);
        gfx_Circle(x, y, (r < 2 ? 2 : r) + 4);
        break;
    default:
        break;
    }
    if (course && (now & 256)) {
        gfx_SetColor(C_GREEN);
        gfx_Circle(x, y, (r < 5 ? 5 : r) + 4);
    }
    if (sel) {
        unsigned h = (r < 4 ? 4 : r) + 3;
        if (h > 60) h = 60;
        draw_bracket(x, y, (uint8_t)h, C_YELLOW);
    }
}

/* The pull on the ship: a line toward it, coloured by its share of what
 * the drive holds (none when there is no meaningful gravity). */
static void chart_gravity(void)
{
    uint8_t g = world.st.grav, a = (uint8_t)(0u - world.st.grav_dir);
    int len = 14 + (int)world.st.grav_flat * 30 / 100;
    int x = CH_CX + ((icos8(a) * len) >> 7), y = CH_CY + ((isin8(a) * len) >> 7);
    if (!g)
        return;
    gfx_SetColor(g >= GRAV_RED ? C_RED : g >= GRAV_YELLOW ? C_YELLOW : C_GREEN);
    gfx_Line(CH_CX, CH_CY, x, y);
    gfx_Line(CH_CX + 1, CH_CY, x + 1, y);
    gfx_FillCircle(x, y, 2);
}

static void chart_ship(void)
{
    /* nose along the chart heading; screen y points down */
    uint8_t n = transform(shape_dart, 4, CH_CX, CH_CY, (uint8_t)(0u - world.st.heading));
    fill_fan(n, C_DKCYAN);
    outline(n, C_CYAN);
}

static uint8_t contact_color(uint8_t kind)
{
    return kind == CK_HOSTILE ? C_RED : kind == CK_ROCKET ? C_ORANGE
         : kind == CK_CACHE ? C_YELLOW : kind == CK_NEUTRAL ? C_WHITE
         : kind == CK_STARBASE ? C_CYAN : kind == CK_FRIEND ? C_FRIEND
         : kind == CK_FOE ? C_FOE : C_PILOT;
}

static bool is_ship(uint8_t kind)
{
    return kind == CK_PLAYER || kind == CK_HOSTILE || kind == CK_NEUTRAL || kind == CK_STARBASE ||
           kind == CK_FRIEND || kind == CK_FOE;
}

uint8_t map_ships(uint8_t *idx)
{
    uint8_t i, n = 0;
    for (i = 0; i < world.ncontacts; i++)
        if (is_ship(world.contacts[i * CONTACT_BYTES + 2]))
            idx[n++] = i;
    return n;
}

static uint16_t contact_id(const uint8_t *c)
{
    return (uint16_t)(c[0] | (c[1] << 8));
}

/* Contacts on the chart; in tactical mode ships are larger, the selected
 * one bracketed and the locked target boxed. */
static void chart_contacts(float scale, bool tactical, uint16_t sel)
{
    uint8_t i;
    for (i = 0; i < world.ncontacts; i++) {
        const uint8_t *c = &world.contacts[i * CONTACT_BYTES];
        uint8_t kind = c[2];
        float d = (float)proto_u32(c + 6) / (float)LIGHT_SPEED;
        uint8_t b = c[10];
        uint16_t id = contact_id(c);
        int x, y;
        if (kind == CK_STATION)
            continue;  /* already on the chart as a body */
        if (!chart_xy(d * (float)icos8(b) / 127.0f, d * (float)isin8(b) / 127.0f, scale,
                      &x, &y))
            continue;
        gfx_SetColor(contact_color(kind));
        if (tactical && is_ship(kind)) {
            gfx_FillRectangle(x - 2, y - 2, 5, 5);
            uint8_t lock = lock_color(id);
            if (lock) {
                gfx_SetColor(lock);
                gfx_Rectangle(x - 4, y - 4, 9, 9);
            }
            if (id == sel)
                draw_bracket(x, y, 8, C_YELLOW);
        } else {
            gfx_FillRectangle(x - 1, y - 1, 3, 3);
        }
    }
}

uint8_t map_fit_zoom(uint32_t range_m)
{
    float ls = (float)range_m / (float)LIGHT_SPEED;
    uint8_t z;
    for (z = 0; z + 1 < MAP_ZOOMS; z++)
        if (zoom_ls[z] >= ls * 1.1f)
            break;
    return z;
}

/* Sector edges (+-32768 ls) where they cross the chart: space continues. */
static void chart_edges(float scale)
{
    float ox = fix_to_ls(world.st.x), oy = fix_to_ls(world.st.y);
    float e;
    int k;
    gfx_SetColor(C_DKBLUE);
    for (k = -1; k <= 1; k += 2) {
        e = ((float)k * 32768.0f - ox) * scale;
        if (e > -CH_R && e < CH_R)
            gfx_VertLine(CH_CX + (int)e, CH_Y0, CH_H);
        e = ((float)k * 32768.0f - oy) * scale;
        if (e > -CH_R && e < CH_R)
            gfx_HorizLine(CH_X0, CH_CY - (int)e, CH_W);
    }
}

static void panel_frame(void)
{
    gfx_SetColor(C_PANEL);
    gfx_FillRectangle(PANEL_X - 2, 12, 320 - PANEL_X + 2, 204);
    gfx_SetColor(C_DKCYAN);
    gfx_Rectangle(PANEL_X - 2, 12, 320 - PANEL_X + 2, 204);
}

static void key_hints(const char *const *lines, uint8_t n, int y)
{
    uint8_t i, step = n > 7 ? 9 : 10;        /* (eight still end above the footer) */
    for (i = 0; i < n; i++)
        text(lines[i], PANEL_X, y + i * step, C_GREY);
}

static void map_footer(void)
{
    char buf[44];
    char *p = buf;
    if (world.course_set) {
        memcpy(p, "Course: ", 8);
        p += 8;
        if (world.course_sx == world.sx && world.course_sy == world.sy &&
            world.course_body < world.nbodies) {
            game_body_name(p, world.course_body, false);
            p += strlen(p);
            *p++ = ' ';
            p = fmt_ls_long(p, body_dist(world.course_body));
        } else {
            memcpy(p, "Sector ", 7);
            p = fmt_uint(p + 7, world.course_sx, 1);
            *p++ = ',';
            p = fmt_uint(p, world.course_sy, 1);
        }
        *p = '\0';
        text(buf, 2, 218, C_GREEN);
    } else if (world.st.flags & STF_COURSE) {
        text("Course set", 2, 218, C_GREEN);
    }
    if (game_log_line(0)->text[0]) {
        const log_line_t *l = game_log_line(newest_msg_first_line());
        text(l->text, 0, 229, channel_color(l->channel));
    }
}

static const char *contact_label(uint8_t kind)
{
    return kind == CK_HOSTILE ? "Enemy" : kind == CK_NEUTRAL ? "Neutral"
         : kind == CK_STARBASE ? "Station" : kind == CK_FRIEND ? "Ally" : "Player";
}

/* Tactical: the ships on sensors, nearest first. */
static void render_tactical_panel(const map_view_t *mv)
{
    static const char *const keys[8] = {
        "ENTER chase", "XT0n engage", "MATH scan", "ALPHA cloak", "<-/-> pages", "+/- zoom",
        "DEL no course", "GRAPH back",
    };
    static uint8_t idx[MAX_CONTACTS];
    char buf[24];
    char *p;
    uint8_t n = map_ships(idx), i, at = 0, top;
    const uint8_t *sel = NULL;

    text("Tactical", PANEL_X, 16, C_CYAN);
    text("Range", 316 - (int)gfx_GetStringWidth("Range"), 16, C_GREY);
    for (i = 0; i < n; i++)
        if (contact_id(&world.contacts[idx[i] * CONTACT_BYTES]) == mv->ship)
            at = i;
    top = at >= LIST_ROWS ? (uint8_t)(at - LIST_ROWS + 1) : 0;
    for (i = 0; i < LIST_ROWS && top + i < n; i++) {
        const uint8_t *c = &world.contacts[idx[top + i] * CONTACT_BYTES];
        bool is_sel = contact_id(c) == mv->ship;
        bool locked = lock_color(contact_id(c)) != 0;
        int y = 28 + i * 10;
        if (is_sel) {
            sel = c;
            gfx_SetColor(C_DKBLUE);
            gfx_FillRectangle(PANEL_X - 1, y - 1, 320 - PANEL_X - 1, 10);
        }
        p = buf;
        if (locked)
            *p++ = '>';
        strcpy(p, contact_label(c[2]));
        text(buf, PANEL_X, y, world.hint.ship && contact_id(c) == world.hint.ship
                                  ? world.hint.color : contact_color(c[2]));
        p = buf;
        if (c[11] == READ_ERR) {
            p = fmt_hull(p, READ_ERR);
        } else if (proto_u32(c + 6) < 10000000u) {
            p = fmt_range(p, proto_u32(c + 6));
        } else {                             /* from 10,000 km: "1.26ls", beside "Neutral" */
            unsigned cls = (unsigned)(proto_u32(c + 6) / (LIGHT_SPEED / 100u));
            p = fmt_uint(p, cls / 100u, 1);
            *p++ = '.';
            p = fmt_uint(p, cls % 100u, 2);
            *p++ = 'l';
            *p++ = 's';
        }
        *p = '\0';
        text(buf, 316 - (int)gfx_GetStringWidth(buf), y, is_sel ? C_WHITE : C_GREY);
    }
    if (!n)
        text("No ships", PANEL_X, 28, C_DIM);
    if (sel) {
        p = buf;
        memcpy(p, "Hull ", 5);
        p = fmt_hull(p + 5, sel[11]);
        if (lock_color(contact_id(sel))) {
            memcpy(p, " LOCK", 5);       /* (14 columns: PANEL_COLS) */
            p += 5;
        }
        *p = '\0';
        text(buf, PANEL_X, 112, C_YELLOW);
    }
    text("Sensors: ships", PANEL_X, 124, C_CYAN);
    key_hints(keys, 8, 144);
}

static void render_chart(const map_view_t *mv, uint32_t now)
{
    static const char *const keys[8] = {
        "ENTER course", "+/- zoom", "2nd scan", "MODE galaxy", "DEL no course",
        "GRAPH back", "<-/-> pages", "ALPHA QI jump",
    };
    const msg_status_t *st = &world.st;
    /* the patrol's body, when it is in this sector */
    uint8_t pb = st->patrol_body != PATROL_NONE && st->patrol_sx == world.sx &&
                 st->patrol_sy == world.sy ? st->patrol_body : PATROL_NONE;
    /* where the planet mission leads */
    uint8_t mb = world.hint.text[0] && world.hint.color == C_CYAN && world.hint.sx == world.sx &&
                 world.hint.sy == world.sy ? world.hint.body : PATROL_NONE;
    char buf[32];
    char *p;
    float scale = cache.chart.scale;
    uint8_t i, top, lv, room;
    int y;

    /* header */
    p = buf;
    memcpy(p, "Sector ", 7);
    p = fmt_uint(p + 7, world.sx, 1);
    *p++ = ',';
    p = fmt_uint(p, world.sy, 1);
    *p = '\0';
    text(buf, 2, 2, C_CYAN);
    text(zoom_label[mv->zoom], CH_X0 + CH_W - (int)gfx_GetStringWidth(zoom_label[mv->zoom]),
         2, C_GREY);

    /* chart */
    gfx_SetColor(C_DIM);
    gfx_Rectangle(CH_X0 - 1, CH_Y0 - 1, CH_W + 2, CH_H + 2);
    gfx_SetClipRegion(CH_X0, CH_Y0, CH_X0 + CH_W, CH_Y0 + CH_H);
    chart_edges(scale);
    gfx_SetColor(C_PANEL);
    gfx_Circle(CH_CX, CH_CY, CH_R / 2);
    for (i = world.nbodies; i-- > 0;)
        chart_body(&world.bodies[i], i, i == mv->sel,
                   world.course_set && world.course_sx == world.sx &&
                   world.course_sy == world.sy && world.course_body == i, now);
    chart_contacts(scale, mv->tactical, mv->ship);
    chart_gravity();
    chart_ship();
    gfx_SetClipRegion(0, 0, 320, 240);

    panel_frame();
    if (mv->tactical) {
        render_tactical_panel(mv);
        map_footer();
        return;
    }
    /* body list */
    text("Body", PANEL_X, 16, C_GREY);
    text("Lt-sec", 316 - (int)gfx_GetStringWidth("Lt-sec"), 16, C_GREY);
    top = mv->sel >= LIST_ROWS ? (uint8_t)(mv->sel - LIST_ROWS + 1) : 0;
    for (i = 0; i < LIST_ROWS && top + i < world.nbodies; i++) {
        uint8_t b = (uint8_t)(top + i);
        bool sel = b == mv->sel;
        y = 28 + i * 10;
        if (sel) {
            gfx_SetColor(C_DKBLUE);
            gfx_FillRectangle(PANEL_X - 1, y - 1, 320 - PANEL_X - 1, 10);
        }
        p = fmt_ls_short(buf, body_dist(b));
        *p = '\0';
        text(buf, 316 - (int)gfx_GetStringWidth(buf), y, sel ? C_WHITE : C_GREY);
        room = (uint8_t)(PANEL_COLS - 1 - (p - buf));
        game_body_name(buf, b, true);
        if (strlen(buf) > room)              /* (a long name: as much as fits) */
            buf[room] = '\0';
        text(buf, PANEL_X, y, sel ? C_WHITE : b == mb ? C_CYAN : b == pb ? C_YELLOW : C_GREY);
    }
    if (!world.nbodies)
        text("Deep space", PANEL_X, 28, C_DIM);
    if (mv->sel < world.nbodies) {
        p = fmt_ls_long(buf, body_dist(mv->sel));
        *p = '\0';
        text(buf, PANEL_X, 112, C_YELLOW);
    }

    /* sensors */
    lv = LEVEL_MAX;
    for (i = 0; i < world.power.n; i++)
        if (world.power.sys[i].system == SYS_SENSORS)
            lv = world.power.sys[i].level;
    text("Sensors", PANEL_X, 124, C_CYAN);
    bar(PANEL_X + 60, 124, 48, (uint8_t)(lv * 10u), C_CYAN);
    if (st->patrol_body != PATROL_NONE) {
        /* the patrol: "Vex 0/2 Mars" (destroyed of how many, where), or its
         * sector when elsewhere; yellow, as the orders and the list entry */
        memcpy(buf, "Vex ", 4);
        p = fmt_uint(buf + 4, st->patrol_done, 1);
        *p++ = '/';
        p = fmt_uint(p, st->patrol_need, 1);
        *p++ = ' ';
        if (pb < world.nbodies) {
            game_body_name(p, pb, true);
        } else {
            p = fmt_uint(p, st->patrol_sx, 1);
            *p++ = ',';
            p = fmt_uint(p, st->patrol_sy, 1);
            *p = '\0';
        }                                    /* (a long one: "0/2 128,129") */
        p = strlen(buf) > PANEL_COLS ? buf + 4 : buf;
        if (strlen(p) > PANEL_COLS)
            p[PANEL_COLS] = '\0';
        text(p, PANEL_X, 134, C_YELLOW);
    }
    key_hints(keys, game_fitted(PART_QI_DRIVE) ? 8 : 7, 146);
    map_footer();
}

#define GX_CELL 13
#define GX_N    15            /* cells per side, odd: cursor in the middle */
#define GX_X0   4
#define GX_Y0   14

static void render_galaxy(const map_view_t *mv, uint32_t now)
{
    static const char *const keys[6] = {
        "ENTER course", "arrows move", "2nd scan", "MODE chart", "GRAPH back",
        "ALPHA QI jump",
    };
    char buf[24];
    char *p;
    int i, j;
    const scan_cell_t *c;

    text("Galaxy", 2, 2, C_CYAN);
    for (j = 0; j < GX_N; j++) {
        for (i = 0; i < GX_N; i++) {
            int sx = (int)mv->gx + i - GX_N / 2, sy = (int)mv->gy + GX_N / 2 - j;
            int x = GX_X0 + i * GX_CELL, y = GX_Y0 + j * GX_CELL;
            if (sx < 0 || sy < 0 || sx >= GALAXY_SIZE || sy >= GALAXY_SIZE)
                continue;
            c = game_scan((uint8_t)sx, (uint8_t)sy);
            gfx_SetColor(c && (c->flags & SCAN_VISITED) ? C_DKBLUE : C_PANEL);
            gfx_FillRectangle(x + 1, y + 1, GX_CELL - 1, GX_CELL - 1);
            if (c && (c->flags & SCAN_KNOWN)) {
                if (c->stars) {
                    gfx_SetColor(C_YELLOW);
                    gfx_FillRectangle(x + 2, y + 2, 3, 3);
                }
                if (c->stations) {
                    gfx_SetColor(C_CYAN);
                    gfx_Rectangle(x + 7, y + 2, 4, 4);
                }
                if (c->hostiles) {
                    gfx_SetColor(C_RED);
                    gfx_FillRectangle(x + 2, y + 8, c->hostiles > 3 ? 9 : c->hostiles * 3, 3);
                }
            }
            if (sx == world.sx && sy == world.sy) {
                gfx_SetColor(C_WHITE);
                gfx_Rectangle(x, y, GX_CELL + 1, GX_CELL + 1);
            }
            if (world.course_set && sx == world.course_sx && sy == world.course_sy &&
                (now & 256)) {
                gfx_SetColor(C_GREEN);
                gfx_Rectangle(x + 1, y + 1, GX_CELL - 1, GX_CELL - 1);
            }
        }
    }
    i = GX_X0 + (GX_N / 2) * GX_CELL;
    j = GX_Y0 + (GX_N / 2) * GX_CELL;
    gfx_SetColor(C_YELLOW);
    gfx_Rectangle(i - 1, j - 1, GX_CELL + 3, GX_CELL + 3);

    panel_frame();
    p = buf;
    p = fmt_uint(p, mv->gx, 1);
    *p++ = ',';
    p = fmt_uint(p, mv->gy, 1);
    *p = '\0';
    text(buf, PANEL_X, 16, C_WHITE);
    c = game_scan(mv->gx, mv->gy);
    if (!c || !(c->flags & SCAN_KNOWN)) {
        text("Not charted", PANEL_X, 30, C_DIM);
    } else {
        p = buf;
        memcpy(p, "Vex      ", 9);
        p = c->hostiles == READ_ERR ? fmt_hull(p + 9, READ_ERR) : fmt_uint(p + 9, c->hostiles, 1);
        *p = '\0';
        text(buf, PANEL_X, 30, c->hostiles ? C_RED : C_GREY);
        p = buf;
        memcpy(p, "Stations ", 9);
        p = fmt_uint(p + 9, c->stations, 1);
        *p = '\0';
        text(buf, PANEL_X, 42, C_CYAN);
        p = buf;
        memcpy(p, "Stars    ", 9);
        p = fmt_uint(p + 9, c->stars, 1);
        *p = '\0';
        text(buf, PANEL_X, 54, C_YELLOW);
    }
    if (mv->gx == world.sx && mv->gy == world.sy)
        text("You are here", PANEL_X, 70, C_GREEN);
    else {
        /* straight-line distance in sectors (65536 ls each) */
        int dx = (int)mv->gx - world.sx, dy = (int)mv->gy - world.sy;
        float d = sqrtf((float)(dx * dx + dy * dy));
        p = buf;
        p = fmt_tenths(p, (uint32_t)(d * 10.0f + 0.5f));
        memcpy(p, " sectors", 8);
        p[8] = '\0';
        text(buf, PANEL_X, 70, C_GREY);
    }
    if (game_fitted(PART_QI_DRIVE))
        key_hints(keys, 6, 152);
    else
        key_hints(keys, 5, 162);
    map_footer();
}

void render_map(const map_view_t *mv, uint32_t now)
{
    frame_begin();
    contact_palette();
    chart_prepare(mv);
    if (mv->mode == MAP_GALAXY)
        render_galaxy(mv, now);
    else
        render_chart(mv, now);
    frame_end();
}

/* ---- [trace] power management ---------------------------------------- */

static uint8_t supply_color(uint8_t pct)
{
    return pct >= 100 ? C_GREEN : pct >= 50 ? C_YELLOW : C_RED;
}

void render_power(uint8_t sel, uint32_t now)
{
    const msg_power_t *pw = &world.power;
    char buf[40];
    char *p;
    uint8_t i;

    frame_begin();
    text("POWER", 4, 3, C_CYAN);
    gfx_SetColor(C_DKCYAN);
    gfx_HorizLine(0, 13, 320);
    if (!world.have_power) {
        text_center("Waiting for the power report...", 100, C_GREY);
        frame_end();
        return;
    }

    p = buf;
    memcpy(p, "Generators ", 11);
    p = fmt_tenths(p + 11, pw->gen);
    memcpy(p, " of ", 4);
    p = fmt_tenths(p + 4, pw->gen_max);
    memcpy(p, " PU/s", 5);
    p[5] = '\0';
    text(buf, 4, 20, pw->gen < pw->gen_max ? C_ORANGE : C_GREEN);

    p = buf;
    memcpy(p, "Demand ", 7);
    p = fmt_tenths(p + 7, pw->demand);
    memcpy(p, " PU/s", 5);
    p[5] = '\0';
    text(buf, 4, 31, pw->demand > pw->gen ? C_RED : C_GREY);

    if (pw->gas != GAS_NA) {                 /* reactor gas, hold included */
        p = buf;
        memcpy(p, "Gas ", 4);
        p = fmt_uint(p + 4, pw->gas, 1);
        memcpy(p, " kg", 4);
        p += 3;
        if (pw->gas_min != GAS_NA) {
            *p++ = ' ';
            *p++ = ' ';
            p = fmt_uint(p, pw->gas_min / 60u, 1);
            *p++ = 'h';
            p = fmt_uint(p, pw->gas_min % 60u, 2);
            *p = '\0';
        }
        text(buf, 316 - (int)gfx_GetStringWidth(buf), 31,
             !pw->gas ? C_RED : pw->gas <= 25 ? C_ORANGE : C_GREY);
    }

    text("Energy", 4, 42, C_GREY);
    bar(84, 42, 120, pw->cap_max ? (uint8_t)((uint32_t)pw->cap * 100u / pw->cap_max) : 0,
        C_YELLOW);
    p = fmt_u32(buf, pw->cap / 10u);
    *p++ = '/';
    p = fmt_u32(p, pw->cap_max / 10u);
    memcpy(p, " PU", 3);
    p[3] = '\0';
    text(buf, 212, 42, C_GREY);

    if (world.st.flags2 & STF2_BLACKOUT)
        text_center("POWER FAILURE: back at 25% charge", 56, (now & 512) ? C_RED : C_ORANGE);
    else if (world.st.flags & STF_BROWNOUT)
        text_center("Low power: lower some levels", 56, (now & 512) ? C_RED : C_ORANGE);
    else if (pw->demand > pw->gen)
        text_center("Running on stored energy", 56, C_YELLOW);
    else
        text_center("Supply OK", 56, C_DKGREEN);

    text("System", 4, 70, C_DIM);
    text("Level", 76, 70, C_DIM);
    text("Use", 220 - (int)gfx_GetStringWidth("Use"), 70, C_DIM);
    text("Supply", 312 - (int)gfx_GetStringWidth("Supply"), 70, C_DIM);
    for (i = 0; i < NSYSTEMS; i++) {
        const wire_system_t *s = NULL;
        uint8_t k, lv, col;
        int y = 82 + i * 16;
        bool fixed = i == SYS_LIFE;

        for (k = 0; k < pw->n; k++)
            if (pw->sys[k].system == i)
                s = &pw->sys[k];
        if (i == sel) {
            gfx_SetColor(C_DKBLUE);
            gfx_FillRectangle(1, y - 3, 318, 14);
            gfx_SetColor(C_CYAN);
            gfx_Rectangle(1, y - 3, 318, 14);
        }
        text(system_names[i], 4, y, i == sel ? C_WHITE : C_GREY);
        lv = s ? s->level : LEVEL_MAX;
        for (k = 0; k < LEVEL_MAX; k++) {
            col = k < lv ? (fixed ? C_DIM : lv <= 3 ? C_ORANGE : C_CYAN) : C_PANEL;
            gfx_SetColor(col);
            gfx_FillRectangle(76 + k * 8, y, 7, 7);
        }
        if (!s)
            continue;
        p = fmt_tenths(buf, s->draw);
        *p = '\0';
        text(buf, 220 - (int)gfx_GetStringWidth(buf), y, C_WHITE);
        p = fmt_uint(buf, s->supplied, 1);
        *p++ = '%';
        *p = '\0';
        text(buf, 304 - (int)gfx_GetStringWidth(buf), y,
             s->draw ? supply_color(s->supplied) : C_DIM);
    }
    text("UP/DOWN select   +/- level", 4, 204, C_DIM);
    text("ENTER all to full  [/] full stop", 4, 214, C_DIM);
    text("TRACE back  GRAPH map", 4, 224, C_DIM);
    frame_end();
}

/* ---- PANEL screens: the station's tabs, the hold, founding a station -- */

#define PN_ROWS 10           /* rows shown (the server sends a window of them) */
#define PN_EDGE 2            /* rows kept in sight past the cursor */
#define PN_Y    54
#define PN_H    11

/* Draw a '|'-separated line: cell 0 at x, the rest at the panel's columns
 * (x / 2; 0 right-aligned at the edge). */
static void panel_cells(const msg_ui_t *pn, const char *s, int x, int y, uint8_t col)
{
    char buf[PANEL_CELL_MAX + 1];
    uint8_t k = 0, n;
    for (;;) {
        const char *bar_at = strchr(s, '|');
        n = (uint8_t)(bar_at ? (size_t)(bar_at - s) : strlen(s));
        if (n > PANEL_CELL_MAX)
            n = PANEL_CELL_MAX;
        memcpy(buf, s, n);
        buf[n] = '\0';
        if (k) {
            uint8_t c = k <= pn->ncols ? pn->cols[k - 1] : 0;
            x = c ? 2 * (int)c : 316 - (int)gfx_GetStringWidth(buf);
        }
        text(buf, x, y, col);
        if (!bar_at)
            return;
        s = bar_at + 1;
        k++;
    }
}

/* '|'-separated lines down from y, 10 px apart */
static void panel_lines(const char *s, int y, uint8_t col)
{
    char buf[53];
    for (;;) {
        const char *bar_at = strchr(s, '|');
        size_t n = bar_at ? (size_t)(bar_at - s) : strlen(s);
        if (n > 52)
            n = 52;
        memcpy(buf, s, n);
        buf[n] = '\0';
        text(buf, 4, y, col);
        if (!bar_at)
            return;
        s = bar_at + 1;
        y += 10;
    }
}

static uint8_t panel_top;            /* the list's row at the top of the screen */

void render_panel(uint8_t sel, const char *typing, uint32_t now)
{
    const msg_ui_t *pn = &world.ui;
    char buf[24];
    uint8_t i, top;
    int x, y;

    frame_begin();
    if (!world.have_panel) {
        gfx_SetColor(C_DKCYAN);
        gfx_HorizLine(0, 13, 320);
        text_center("One moment...", 100, C_GREY);
        frame_end();
        return;
    }
    text(pn->title, 4, 3, C_CYAN);
    text(pn->corner, 316 - (int)gfx_GetStringWidth(pn->corner), 3, C_GREEN);
    gfx_SetColor(C_DKCYAN);
    gfx_HorizLine(0, 13, 320);
    /* the tabs: [left] / [right] */
    for (i = 0, x = 4; i < pn->ntabs; i++) {
        int w = (int)gfx_GetStringWidth(pn->tabs[i]);
        if (i == pn->tab) {
            gfx_SetColor(C_DKBLUE);
            gfx_FillRectangle(x - 3, 16, w + 6, 12);
            gfx_SetColor(C_CYAN);
            gfx_Rectangle(x - 3, 16, w + 6, 12);
        }
        text(pn->tabs[i], x, 18, i == pn->tab ? C_WHITE : C_DIM);
        x += w + 12;
    }
    text(pn->info, 4, 32, C_GREY);
    panel_cells(pn, pn->heads, 4, 43, C_DIM);

    /* the rows: a window of the server's window. It moves only when sel comes
     * near its edge, so the same rows stay put when the server's window moves. */
    top = 0;
    if (sel >= pn->first && sel < pn->first + pn->nrows && pn->nrows > PN_ROWS) {
        int at = sel - pn->first, t = (int)panel_top - pn->first;
        if (t < at + PN_EDGE + 1 - PN_ROWS)
            t = at + PN_EDGE + 1 - PN_ROWS;
        if (t > at - PN_EDGE)
            t = at - PN_EDGE;
        if (t > pn->nrows - PN_ROWS)
            t = pn->nrows - PN_ROWS;
        top = t > 0 ? (uint8_t)t : 0;
    }
    panel_top = (uint8_t)(pn->first + top);
    for (i = top; i < pn->nrows && i < top + PN_ROWS; i++) {
        const panel_row_t *r = &pn->rows[i];
        bool on = (uint8_t)(pn->first + i) == sel;
        uint8_t col = r->flags & PROW_HEAD ? C_CYAN : r->flags & PROW_DIM ? C_DIM
                    : r->flags & PROW_WARN ? C_ORANGE : r->flags & PROW_GOOD ? C_GREEN
                    : on ? C_WHITE : C_GREY;
        y = PN_Y + (i - top) * PN_H;
        if (on && !(r->flags & PROW_HEAD)) {
            gfx_SetColor(C_DKBLUE);
            gfx_FillRectangle(1, y - 2, 318, PN_H);
            gfx_SetColor(C_CYAN);
            gfx_Rectangle(1, y - 2, 318, PN_H);
        }
        panel_cells(pn, r->cells, r->flags & PROW_HEAD ? 4 : 8, y, col);
    }
    if (pn->first + top > 0)
        text("^", 160, PN_Y - 9, C_DIM);
    if (pn->first + top + PN_ROWS < pn->total)
        text("v", 160, PN_Y + PN_ROWS * PN_H - 3, C_DIM);

    y = PN_Y + PN_ROWS * PN_H + 7;           /* (clear of the "v") */
    panel_lines(pn->detail, y, C_GREY);
    if (typing) {
        size_t n = strlen(typing);
        buf[0] = '>';
        buf[1] = ' ';
        memcpy(buf + 2, typing, n);
        buf[2 + n] = (now & 512) ? '_' : ' ';
        buf[3 + n] = '\0';
        gfx_SetColor(C_DKBLUE);
        gfx_FillRectangle(1, y + 21, 318, 12);
        text(buf, 4, y + 23, C_WHITE);
        panel_lines("[enter] done  [clear] cancel|[alpha] ABC / abc / 123", 214, C_DIM);
    } else {
        if (pn->note[0])
            text_center_wrap(pn->note[0] == '!' ? pn->note + 1 : pn->note, y + 22,
                             pn->note[0] == '!' ? C_ORANGE : C_GREEN, 2);
        panel_lines(pn->keys, 214, C_DIM);
    }
    frame_end();
}

/* ---- [window] systems: alloys, health and the workshop ------------- */

#define SYS_ROWS_SHOWN 10
#define SYS_ROW_Y      58
#define SYS_ROW_H      12

static const char *const alloy_names[ALLOY_COUNT] = {"Steel", "Titanium", "Durasteel", "Electrum", "Neutronium", "Voidsteel"};
static const char *const alloy_short[ALLOY_COUNT] = {"St", "Ti", "Du", "El", "Ne", "Vd"};   /* the plates line: 40 columns */
static const uint8_t alloy_colors[ALLOY_COUNT] = {C_GREY, C_CYAN, C_PURPLE, C_YELLOW, C_LTBLUE, C_PINK};

/* "Fore Pulse laser" or "Hull": what a (section, slot) row is. */
static char *sys_what(char *p, uint8_t section, uint8_t part)
{
    const char *s;
    size_t n;
    if (section == SYS_HULL) {
        memcpy(p, "Hull", 4);
        return p + 4;
    }
    s = section < NSECT ? section_short[section] : "?";
    n = strlen(s);
    memcpy(p, s, n);
    p += n;
    *p++ = ' ';
    s = part_name(part);
    n = strlen(s);
    if (n > PART_NAME_MAX)
        n = PART_NAME_MAX;
    memcpy(p, s, n);
    return p + n;
}

void render_systems(uint8_t sel, uint8_t alloy, uint32_t now)
{
    const msg_systems_t *sy = &world.systems;
    char buf[64];          /* the plates line: up to 43 with its NUL */
    char *p;
    uint8_t i, n, first;
    int y;

    frame_begin();
    text("SYSTEMS  < Cargo >", 4, 3, C_CYAN);
    gfx_SetColor(C_DKCYAN);
    gfx_HorizLine(0, 13, 320);
    if (!world.have_systems) {
        text_center("Checking the ship...", 100, C_GREY);
        frame_end();
        return;
    }
    if (sy->flags & (SYS_F_DOCKED | SYS_F_STATION)) {
        const char *s = sy->flags & SYS_F_DOCKED ? "Docked: builds 4x" : "Station: builds 4x";
        text(s, 316 - (int)gfx_GetStringWidth(s), 3, C_GREEN);
    }

    /* the plates in the hold */
    p = buf;
    for (i = 0; i < ALLOY_COUNT; i++) {
        size_t k = strlen(alloy_short[i]);
        memcpy(p, alloy_short[i], k);
        p += k;
        *p++ = ' ';
        p = fmt_u32(p, sy->plates[i]);
        if (i + 1 < ALLOY_COUNT)
            *p++ = ' ';
    }
    *p = '\0';
    text(buf, 4, 19, C_GREY);

    /* the job */
    p = buf;
    if (!sy->job) {
        memcpy(p, "Workshop idle", 13);
        p += 13;
    } else {
        uint8_t part = 0;
        for (i = 0; i < sy->count; i++)
            if (sy->rows[i].section == sy->job_section && sy->rows[i].slot == sy->job_slot)
                part = sy->rows[i].part;
        {
            static const char *const verbs[] = {"Repair ", "Rebuild ", "Upgrade "};
            const char *v = verbs[sy->job == SYS_JOB_UPGRADE ? 2 : sy->job == SYS_JOB_BUILD];
            size_t k = strlen(v);
            memcpy(p, v, k);
            p = sys_what(p + k, sy->job_section, part);
        }
        memcpy(p, ": ", 2);
        p = fmt_secs(p + 2, sy->job_left);
        if (sy->queued) {
            memcpy(p, " +", 2);
            p = fmt_u32(p + 2, sy->queued);
        }
    }
    *p = '\0';
    text(buf, 4, 31, sy->job ? C_YELLOW : C_DIM);

    text("Part", 4, 46, C_DIM);
    text("Alloy", 172, 46, C_DIM);
    text("Health", 316 - (int)gfx_GetStringWidth("Health"), 46, C_DIM);
    n = (uint8_t)(sy->count + 1);
    first = sel >= SYS_ROWS_SHOWN ? (uint8_t)(sel - SYS_ROWS_SHOWN + 1) : 0;
    for (i = first; i < n && i < first + SYS_ROWS_SHOWN; i++) {
        uint8_t sec = SYS_HULL, slot = 0, part = 0, al = sy->hull_alloy, hp = sy->hull;
        bool busy, offline = false;
        if (i) {
            const systems_row_t *x = &sy->rows[i - 1];
            sec = x->section;
            slot = x->slot;
            part = x->part;
            al = x->alloy;
            hp = x->health;
        }
        busy = sy->job && sy->job_section == sec && (sec == SYS_HULL || sy->job_slot == slot);
        offline = i != 0 && (sy->rows[i - 1].plates & 0x80) != 0;
        y = SYS_ROW_Y + (i - first) * SYS_ROW_H;
        if (i == sel) {
            gfx_SetColor(C_DKBLUE);
            gfx_FillRectangle(1, y - 3, 318, SYS_ROW_H);
            gfx_SetColor(offline ? C_RED : C_CYAN);
            gfx_Rectangle(1, y - 3, 318, SYS_ROW_H);
        }
        p = sys_what(buf, sec, part);
        if (offline) {
            memcpy(p, " [off]", 6);
            p += 6;
        }
        if (busy)
            *p++ = '*';
        *p = '\0';
        text(buf, 4, y, offline ? (i == sel ? C_RED : C_DIM) : (i == sel ? C_WHITE : C_GREY));
        text(alloy_names[al], 172, y, alloy_colors[al]);
        bar(236, y, 40, hp, supply_color(hp));
        p = fmt_uint(buf, hp, 1);
        *p++ = '%';
        *p = '\0';
        text(buf, 316 - (int)gfx_GetStringWidth(buf), y, supply_color(hp));
    }
    if (first > 0)
        text("^", 160, SYS_ROW_Y - 9, C_DIM);
    if (first + SYS_ROWS_SHOWN < n)
        text("v", 160, SYS_ROW_Y + SYS_ROWS_SHOWN * SYS_ROW_H - 3, C_DIM);

    /* the selected row: what a rebuild would take */
    y = SYS_ROW_Y + SYS_ROWS_SHOWN * SYS_ROW_H + 6;
    p = buf;
    if (sel <= sy->count) {
        /* the hull row (0): the frame, repaired in plates of its own alloy */
        const systems_row_t *x = sel ? &sy->rows[sel - 1] : NULL;
        uint8_t cur = x ? x->alloy : sy->hull_alloy;
        uint16_t plates = x ? (uint16_t)(x->plates & 0x7F) : sy->hull_plates;
        uint16_t build_s = x ? x->build_s : sy->hull_build_s;
        if (alloy <= cur || alloy >= ALLOY_COUNT) {
            memcpy(p, "Best alloy already", 18);
            p += 18;
        } else {
            size_t k = strlen(alloy_names[alloy]);
            memcpy(p, alloy_names[alloy], k);
            p += k;
            memcpy(p, ": ", 2);
            p = fmt_u32(p + 2, plates);
            memcpy(p, " plates (have ", 14);
            p = fmt_u32(p + 14, sy->plates[alloy]);
            memcpy(p, ") ", 2);
            p = fmt_secs(p + 2, build_s);
        }
    }
    *p = '\0';
    text(buf, 4, y, C_GREY);
    if (world.sys_note[0] && (uint32_t)(now - world.sys_note_ms) < SYS_NOTE_MS)
        text_center_wrap(world.sys_note, y + 9, C_ORANGE, 2);

    text("ENTER repair  2nd rebuild  DEL stop job", 4, 211, C_DIM);
    text("+/- alloy   STAT part stats   MODE on/off", 4, 221, C_DIM);
    text("<> Cargo tab   WINDOW/CLEAR back", 4, 231, C_DIM);
    frame_end();
}

/* ---- [stat] on Systems: one part's stats, upgrades and rounds ----- */

#define PT_LINE_Y   46
#define PT_LINE_H   10
#define PT_UP_X     200

static char *fmt_pct(char *p, uint8_t v)
{
    p = fmt_u32(p, v);
    *p++ = '%';
    return p;
}

void render_part(uint8_t sel, uint32_t now)
{
    const msg_part_t *pt = &world.part;
    char buf[48];
    char *p;
    uint8_t i, nl;
    int y;
    bool docked = (world.st.flags & STF_DOCKED) != 0;

    frame_begin();
    if (!world.have_part) {
        text("PART", 4, 3, C_CYAN);
        gfx_SetColor(C_DKCYAN);
        gfx_HorizLine(0, 13, 320);
        text_center("Reading the part...", 100, C_GREY);
        frame_end();
        return;
    }
    p = sys_what(buf, pt->part ? pt->section : SYS_HULL, pt->part);
    *p = '\0';
    text(pt->part ? buf : "PART", 4, 3, C_CYAN);
    if (pt->part)
        text(alloy_names[pt->alloy], 316 - (int)gfx_GetStringWidth(alloy_names[pt->alloy]), 3,
             alloy_colors[pt->alloy]);
    gfx_SetColor(C_DKCYAN);
    gfx_HorizLine(0, 13, 320);
    if (!pt->part) {
        text_center(pt->text[0] ? pt->text : "No part there.", 100, C_ORANGE);
        text("STAT/CLEAR back", 4, 224, C_DIM);
        frame_end();
        return;
    }

    /* condition: health, hit points, what each kind of damage does to it */
    p = buf;
    memcpy(p, "Health ", 7);
    p = fmt_pct(p + 7, pt->health);
    if (pt->max_hp) {
        memcpy(p, "   HP ", 6);
        p = fmt_u32(p + 6, pt->hp);
        *p++ = '/';
        p = fmt_u32(p, pt->max_hp);
    }
    *p = '\0';
    text(buf, 4, 18, supply_color(pt->health));
    bar(236, 18, 80, pt->health, supply_color(pt->health));
    p = buf;
    memcpy(p, "Takes: heat ", 12);           /* % of each kind that reaches it */
    p = fmt_pct(p + 12, pt->resist[0]);
    memcpy(p, " kin ", 5);
    p = fmt_pct(p + 5, pt->resist[1]);
    memcpy(p, " expl ", 6);
    p = fmt_pct(p + 6, pt->resist[2]);
    *p = '\0';
    text(buf, 4, 30, C_GREY);

    /* its numbers, down the left */
    nl = pt->nlines;
    if (nl > (pt->nmuns ? 10 : PART_LINES_MAX))
        nl = pt->nmuns ? 10 : PART_LINES_MAX;
    for (i = 0; i < nl; i++) {
        y = PT_LINE_Y + i * PT_LINE_H;
        text(pt->lines[i].label, 4, y, C_DIM);
        text(pt->lines[i].value, 84, y, C_WHITE);
    }

    /* upgrades, on the right: name and level, then the next level's price */
    if (pt->nups) {
        text(docked ? "UPGRADES" : "UPGRADES (dock)", PT_UP_X, PT_LINE_Y - 2, C_DIM);
        for (i = 0; i < pt->nups; i++) {
            const part_up_t *u = &pt->ups[i];
            bool top = u->level >= u->max_level;
            y = PT_LINE_Y + 10 + i * 22;
            if (i == sel) {
                gfx_SetColor(C_DKBLUE);
                gfx_FillRectangle(PT_UP_X - 3, y - 2, 121, 21);
                gfx_SetColor(C_CYAN);
                gfx_Rectangle(PT_UP_X - 3, y - 2, 121, 21);
            }
            text(u->name, PT_UP_X, y, i == sel ? C_WHITE : C_GREY);
            p = fmt_u32(buf, u->level);
            *p++ = '/';
            p = fmt_u32(p, u->max_level);
            *p = '\0';
            text(buf, 316 - (int)gfx_GetStringWidth(buf), y, top ? C_GREEN : C_GREY);
            if (top) {
                text("top level", PT_UP_X, y + 10, C_DIM);
            } else {
                bool pts = u->cost & COST_POINTS;    /* (the server says if there are none) */
                p = fmt_u32(buf, u->cost & ~COST_POINTS);
                strcpy(p, pts ? " stealth  " : " cr  ");
                p = fmt_secs(p + strlen(p), u->seconds);
                *p = '\0';
                text(buf, PT_UP_X, y + 10,
                     docked && (pts || world.credits >= u->cost) ? C_YELLOW : C_DIM);
            }
        }
    }

    /* the rounds a launcher can load, under its numbers */
    if (pt->nmuns) {
        y = PT_LINE_Y + nl * PT_LINE_H + 4;
        text("ROUNDS", 4, y, C_DIM);
        for (i = 0; i < pt->nmuns; i++) {
            const part_mun_t *m = &pt->muns[i];
            bool on = m->item == pt->munition;
            uint8_t k = (uint8_t)(pt->nups + i);
            int yy = y + 10 + i * PT_LINE_H;
            if (k == sel) {
                gfx_SetColor(C_DKBLUE);
                gfx_FillRectangle(1, yy - 2, 190, PT_LINE_H);
                gfx_SetColor(C_CYAN);
                gfx_Rectangle(1, yy - 2, 190, PT_LINE_H);
            }
            text(on ? ">" : " ", 4, yy, C_GREEN);
            text(m->name, 14, yy, on ? C_WHITE : C_GREY);
            p = fmt_u32(buf, m->have);
            *p = '\0';
            text(buf, 188 - (int)gfx_GetStringWidth(buf), yy, m->have ? C_GREY : C_DIM);
        }
    }

    if (pt->text[0])
        text_center_wrap(pt->text, 193, pt->text[0] == 'U' || pt->text[0] == 'L' ||
                                        pt->text[0] == 'Q' ? C_GREEN : C_ORANGE, 2);
    if (pt->nups || pt->nmuns)
        text(pt->nmuns ? "UP/DOWN pick   ENTER upgrade / load"
                       : "UP/DOWN pick   ENTER upgrade", 4, 214, C_DIM);
    text("STAT/CLEAR back", 4, 224, C_DIM);
    (void)now;
    frame_end();
}

/* ---- title ---------------------------------------------------------- */

/* Logo glyph strokes on a 4 x 8 grid (x0,y0,x1,y1 per stroke). */
static const uint8_t g_E[] = {4, 0, 0, 0, 0, 0, 0, 6, 0, 6, 4, 6, 0, 3, 3, 3};
static const uint8_t g_x[] = {0, 2, 4, 6, 4, 2, 0, 6};
static const uint8_t g_p[] = {0, 2, 0, 8, 0, 2, 3, 2, 3, 2, 4, 3, 4, 3, 4, 5, 4, 5, 3, 6, 3, 6, 0, 6};
static const uint8_t g_a[] = {0, 2, 4, 2, 4, 2, 4, 6, 4, 6, 0, 6, 0, 6, 0, 4, 0, 4, 4, 4};
static const uint8_t g_n[] = {0, 2, 0, 6, 0, 2, 3, 2, 3, 2, 4, 3, 4, 3, 4, 6};
static const uint8_t g_C[] = {4, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 5, 0, 5, 1, 6, 1, 6, 4, 6};

static void glyph(const uint8_t *g, uint8_t nbytes, int ox, int oy, uint8_t sc,
                  uint8_t color)
{
    uint8_t i;
    int8_t t;
    gfx_SetColor(color);
    for (i = 0; i + 3 < nbytes; i += 4) {
        int x0 = ox + g[i] * sc, y0 = oy + g[i + 1] * sc;
        int x1 = ox + g[i + 2] * sc, y1 = oy + g[i + 3] * sc;
        for (t = -1; t <= 1; t++) {
            gfx_Line(x0 + t, y0, x1 + t, y1);
            gfx_Line(x0, y0 + t, x1, y1 + t);
        }
    }
}

static void draw_logo(int y, uint32_t t)
{
    const uint8_t sc = 7;
    int x = 26;
    uint8_t cyan = C_CYAN, orange = (t & 512) ? C_ORANGE : C_YELLOW;

    glyph(g_E, sizeof g_E, x, y, sc, cyan);     x += 4 * sc + 12;
    glyph(g_x, sizeof g_x, x, y, sc, cyan);     x += 4 * sc + 12;
    glyph(g_p, sizeof g_p, x, y, sc, cyan);     x += 4 * sc + 12;
    glyph(g_a, sizeof g_a, x, y, sc, cyan);     x += 4 * sc + 12;
    glyph(g_n, sizeof g_n, x, y, sc, cyan);     x += 4 * sc + 12;
    glyph(g_C, sizeof g_C, x, y, sc, orange);   x += 4 * sc + 12;
    glyph(g_E, sizeof g_E, x, y, sc, orange);
}

/* Title text over the backdrop art: a dark shadow keeps it readable. */
static void text_lift(const char *s, int x, int y, uint8_t color)
{
    if (x < 0)
        x = (int)(160 - gfx_GetStringWidth(s) / 2);
    text(s, x + 1, y + 1, C_SPACE);
    text(s, x, y, color);
}

void render_title(uint8_t sel, uint8_t nassets, uint32_t t)
{
    static const char *const items[2] = {
        "1  Connect to server",
        "2  Quit",
    };
    uint8_t i;
    uint8_t ship_h = (uint8_t)(t >> 5);
    int sx, sy;

    frame_begin();
    draw_starfield(0xE0CEu, (int16_t)(t >> 2), 0, 240);

    /* the website's backdrop: a nebula (drawn at 2x) and a black hole */
    splash_palette(true);
    splash_frame = true;
    sprite_blit(splash_nebula, SPLASH_NEB_H, 0, 0, SPLASH_NEB_SHIFT, &gfx_vbuffer[0][0],
                GFX_LCD_HEIGHT);
    sprite_blit(splash_hole, SPLASH_HOLE_H, SPLASH_HOLE_X, SPLASH_HOLE_Y, 0,
                &gfx_vbuffer[0][0], GFX_LCD_HEIGHT);

    /* orbit ellipse + a ship circling the logo */
    gfx_SetColor(C_DKPURPLE);
    gfx_Ellipse(160, 62, 128, 40);
    sx = 160 + ((icos8(ship_h) * 128) >> 7);
    sy = 62 + ((isin8(ship_h) * 40) >> 7);
    draw_ship(1, sx, sy, (uint8_t)(ship_h + 64), true, true, t);

    draw_logo(28, t);
    gfx_SetColor(C_DKCYAN);
    gfx_HorizLine(26, 96, 268);
    text_center("deep space combat & exploration", 102, C_GREY);

    for (i = 0; i < 2; i++) {
        int y = 140 + i * 16;
        if (i == sel) {
            gfx_SetColor(C_DKBLUE);
            gfx_FillRectangle(70, y - 4, 180, 15);
            gfx_SetColor(C_CYAN);
            gfx_Rectangle(70, y - 4, 180, 15);
        }
        text_lift(items[i], 84, y, i == sel ? C_WHITE : C_GREY);
    }
    text_lift("arrows + ENTER, or 1/2", -1, 196, C_GREY);
    if (nassets) {
        char buf[24];
        char *p = fmt_uint(buf, nassets, 1);
        memcpy(p, " custom assets", 15);
        text_lift(buf, -1, 212, C_GREEN);
    }
    text_lift("proto " XSTR(PROTO_MAJOR) "." XSTR(PROTO_MINOR), 2, 230, C_GREY);
    text_lift("CLEAR quits", -1, 230, C_GREY);
    frame_end();
}

/* ---- connect / handshake / notices ---------------------------------- */

static void field_box(int y, const char *label, const char *value, bool active,
                      uint32_t t)
{
    int w;
    text(label, 24, y, active ? C_CYAN : C_GREY);
    gfx_SetColor(active ? C_DKBLUE : C_PANEL);
    gfx_FillRectangle(24, y + 11, 272, 16);
    gfx_SetColor(active ? C_CYAN : C_DIM);
    gfx_Rectangle(24, y + 11, 272, 16);
    text(value, 30, y + 15, C_WHITE);
    if (active && (t & 256)) {
        w = (int)gfx_GetStringWidth(value);
        gfx_SetColor(C_YELLOW);
        gfx_FillRectangle(30 + w, y + 14, 2, 10);
    }
}

void render_set_palette(uint8_t first, uint8_t count, const uint8_t *rgb)
{
    unsigned i;
    for (i = 0; i < count && first + i < 256u; i++, rgb += 3)
        gfx_palette[first + i] = gfx_RGBTo1555(rgb[0], rgb[1], rgb[2]);
    tint_palette();
}

void render_servers(const char servers[][SAVE_SERVER_MAX + 1], uint8_t n, uint8_t sel,
                    const char *status, uint32_t t)
{
    uint8_t i;

    frame_begin();
    draw_starfield(0xC0DEu, (int16_t)(t >> 3), 0, 240);
    text_scale(2);
    text_center("SERVERS", 12, C_CYAN);
    text_scale(1);
    text(n ? "Recent servers" : "No servers yet", 24, 40, C_GREY);
    for (i = 0; i <= n; i++) {
        int y = 54 + i * 20;
        bool hi = i == sel;
        gfx_SetColor(hi ? C_DKBLUE : C_PANEL);
        gfx_FillRectangle(24, y, 272, 16);
        gfx_SetColor(hi ? C_CYAN : C_DIM);
        gfx_Rectangle(24, y, 272, 16);
        if (i < n) {
            char line[44];
            size_t len = strlen(servers[i]);
            if (len > 34) {             /* 8 px font, 272 px box: keep the end */
                memcpy(line, "...", 3);
                memcpy(line + 3, servers[i] + len - 31, 32);
            } else {
                memcpy(line, servers[i], len + 1);
            }
            text(line, 30, y + 4, hi ? C_WHITE : C_GREY);
        } else {
            text("+ New server", 30, y + 4, hi ? C_YELLOW : C_GREY);
        }
    }
    text("UP/DOWN: choose   ENTER: select", 24, 170, C_DIM);
    text(sel < n ? "DEL: forget   CLEAR: back" : "CLEAR: back", 24, 182, C_DIM);
    if (status && status[0])
        text_center(status, 202, C_YELLOW);
    frame_end();
}

void render_connect(const char *host, const char *port, const char *name, uint8_t field,
                    uint8_t mode, const char *status, uint32_t t)
{
    static const char *const modes[3] = {"ABC", "abc", "123"};

    frame_begin();
    draw_starfield(0xC0DEu, (int16_t)(t >> 3), 0, 240);
    text_scale(2);
    text_center("CONNECT", 12, C_CYAN);
    text_scale(1);

    field_box(38, "Server host or address", host, field == 0, t);
    field_box(74, "Port", port, field == 1, t);
    field_box(110, "Callsign (1-16 chars)", name, field == 2, t);

    text("Input mode:", 24, 150, C_GREY);
    text(modes[mode], 120, 150, C_YELLOW);
    text("ALPHA: switch mode   DEL: erase", 24, 164, C_DIM);
    text("UP/DOWN: field   CLEAR: clear/back", 24, 176, C_DIM);
    text("ENTER: connect", 24, 188, C_DIM);
    if (status && status[0])
        text_center(status, 204, C_RED);
    frame_end();
}

void render_popup(const char *title, const char *body, uint32_t t)
{
    char *p = (char *)body;   /* split in place (popup_text): no 600-byte copy */
    int y = 52;

    (void)t;
    frame_begin();
    gfx_SetColor(C_PANEL);
    gfx_FillRectangle(12, 16, 296, 208);
    gfx_SetColor(C_CYAN);
    gfx_Rectangle(12, 16, 296, 208);
    gfx_Rectangle(14, 18, 292, 204);
    text_center(title, 28, C_YELLOW);
    gfx_SetColor(C_DIM);
    gfx_HorizLine(24, 42, 272);
    /* paragraphs split on '\n', each word-wrapped to 34 columns */
    while (*p && y < 196) {
        char *nl = strchr(p, '\n');
        uint8_t rows;
        if (nl)
            *nl = '\0';
        rows = text_wrap(p, 24, y, 34, C_WHITE, (uint8_t)((196 - y) / 10));
        y += rows * 10 + 6;
        if (!nl)
            break;
        *nl = '\n';
        p = nl + 1;
    }
    text_center("ENTER: OK", 206, C_GREEN);
    frame_end();
}

void render_handshake(const char *host, uint16_t port, uint8_t step,
                      const char *detail, uint32_t t)
{
    static const char *const steps[4] = {
        "Start lwIP network stack",
        "USB link + DHCP lease",
        "Open TCP connection",
        "Protocol handshake",
    };
    char buf[48];
    char *p;
    uint8_t i;
    size_t n;

    frame_begin();
    draw_starfield(0xC0DEu, (int16_t)(t >> 2), 0, 240);
    text_scale(2);
    text_center("HAILING", 12, C_CYAN);
    text_scale(1);

    n = strlen(host);
    if (n > 30) n = 30;
    memcpy(buf, host, n);
    p = buf + n;
    *p++ = ':';
    p = fmt_uint(p, port, 1);
    *p = '\0';
    text_center(buf, 40, C_WHITE);

    for (i = 0; i < 4; i++) {
        int y = 70 + i * 18;
        uint8_t color = i < step ? C_GREEN : i == step ? C_YELLOW : C_DIM;
        gfx_SetColor(color);
        if (i < step)
            gfx_FillRectangle(40, y, 8, 8);
        else if (i == step && (t & 256))
            gfx_FillRectangle(41, y + 1, 6, 6);
        gfx_Rectangle(40, y, 8, 8);
        text(steps[i], 56, y, color);
    }
    if (detail && detail[0])
        text_center(detail, 160, C_GREY);
    text_center("CLEAR cancels", 220, C_DIM);
    frame_end();
}

void render_login(const char *url, const char *code, const char *name, uint16_t secs_left, uint32_t t)
{
    char buf[9 + PROTO_NAME_MAX + 1];
    char *p;
    uint8_t rows;

    frame_begin();
    draw_starfield(0xC0DEu, (int16_t)(t >> 2), 0, 240);
    text_scale(2);
    text_center("SIGN IN", 12, C_CYAN);
    text_scale(1);

    text_center("On a phone or computer, open", 44, C_GREY);
    rows = text_center_wrap(url, 58, C_WHITE, 3);
    text_center("and enter this code:", 66 + rows * 10, C_GREY);

    text_scale(3);
    text_center(code, 96 + rows * 10, C_YELLOW);
    text_scale(1);

    p = buf;
    memcpy(p, "Expires in ", 11);
    p = fmt_uint(p + 11, secs_left / 60u, 1);
    *p++ = ':';
    p = fmt_uint(p, secs_left % 60u, 2);
    *p = '\0';
    text_center(buf, 150, C_GREY);
    text_center((t & 512) ? "Waiting for approval..." : "Waiting for approval", 163, C_DIM);
    p = buf;
    memcpy(p, "Callsign ", 9);           /* (PROTO_NAME_MAX = 16 more fit buf) */
    strcpy(p + 9, name);
    text_center(buf, 184, C_CYAN);
    text_center("(a new one renames your pilot)", 195, C_DIM);
    text_center("CLEAR cancels", 220, C_DIM);
    frame_end();
}

void render_notice(const char *title, const char *line1, const char *line2,
                   const char *hint)
{
    frame_begin();
    draw_starfield(0xDEADu, 0, 0, 240);
    text_scale(2);
    text_center(title, 60, C_ORANGE);
    text_scale(1);
    {
        uint8_t rows = 0;
        if (line1)
            rows = text_center_wrap(line1, 100, C_WHITE, 3);
        if (line2)
            text_center_wrap(line2, 104 + rows * 10, C_GREY, 4);
    }
    if (hint) text_center(hint, 200, C_DIM);
    frame_end();
}
