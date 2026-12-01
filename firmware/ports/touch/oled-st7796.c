/*
 * The oled.h backend for the RP2350 touch board's 480x320 ST7796.
 *
 * The same layering as oled-st7789.c on the ESP32 colour kit: oled-core.c
 * keeps the 128x64 frame and its text layer, panel-color.c renders them at
 * the panel's size one band at a time, and this file puts the bands on the
 * glass. At 480x320 the eight rows are 40 px apart and each glyph pixel is
 * a 4x5 block, so the UI fills the whole screen with no letterbox.
 *
 * Text is redrawn in Spleen 16x32 (panel-font.h) rather than the 5x7 scaled
 * up, which was too big and too heavy on this glass.
 *
 * What touch adds on top of the screens, which are unchanged:
 *
 *   - when row 7 is a hint line, it is drawn as the two buttons touch-ui.c
 *     reacts to, labelled from the hint ("X:BACK ... OK:SEL" gives BACK and
 *     SEL); on a protected screen the right one reads "HOLD ..." and fills
 *     from the left while held (oled-st7796.h);
 *   - the main menu's LOCK is a padlock in the title row's right corner,
 *     which fills from the bottom while held; the title under it is clipped;
 *   - a list longer than the screen gets a thin scrollbar on the right edge
 *     (oled_set_scroll());
 *   - the native PIN pad and seed keyboard (oled-st7796.h).
 *
 * And the board's look (look.h): the website's colours, a pixel icon beside
 * the menu items and titles it knows, the boot screen and the key spark.
 */
#include "oled-st7796.h"

#include <stdio.h>
#include <string.h>

#include "backlight-level.h"
#include "board.h"
#include "esp_err.h"
#include "esp_log.h"
#include "look.h"
#include "oled-core.h"
#include "oled.h"
#include "panel-color.h"
#include "scan-keys.h"
#include "st7796.h"
#include "touch-ui.h"

static const char *TAG = "st7796";

#define W ST7796_WIDTH
#define H ST7796_HEIGHT

/* Two fonts (panel-font.h): TEXT_FONT redraws the knob screens' 21-column
 * grid (panel-color.c and the rows redrawn here), so it must fit a
 * column, W * 6 / 128 px; UI_FONT labels the buttons, keys and lists. On
 * 480x320 both are Spleen 16x32 in 22-px columns. On a narrow portrait
 * panel a column is 11 px: Spleen 12x24, whose glyphs leave their last
 * column blank, and the same for the widgets. */
#if TOUCH_PANEL_SMALL
#  define TEXT_FONT panel_font_spleen12x24
#  define UI_FONT   panel_font_spleen12x24
#else
#  define TEXT_FONT panel_font_spleen16x32
#  define UI_FONT   panel_font_spleen16x32
#endif
/* Panel rows rendered per SPI write. 20 on the RP2350; the ESP32-S3 touch
   build passes 10, as its internal RAM also holds Bluetooth's buffers. */
#ifndef OLED_ST7796_BAND_ROWS
#  define OLED_ST7796_BAND_ROWS 20
#endif
#define BAND_ROWS OLED_ST7796_BAND_ROWS

/* One band of 20 rows, 19.2 KB in internal RAM. The transfer blocks for
   now; a DMA version would render the next band while this one is sent. */
static uint16_t band[BAND_ROWS * W];

static PanelPalette wire;
static LookColors lw;          /* look_colors(), in wire order */

static uint16_t to_wire(uint16_t c) { return (uint16_t)((c >> 8) | (c << 8)); }

static void build_wire_palette(void)
{
    const PanelPalette *p = look_palette();
    wire.bg = to_wire(p->bg);
    for (int i = 0; i < OLED_ROLE_COUNT; i++) wire.fg[i] = to_wire(p->fg[i]);
    wire.select_bg = to_wire(p->select_bg);
    wire.select_fg = to_wire(p->select_fg);
    wire.rule = to_wire(p->rule);
    wire.qr_dark = to_wire(p->qr_dark);
    wire.qr_light = to_wire(p->qr_light);
    wire.picture = to_wire(p->picture);
    wire.picture_key = to_wire(p->picture_key);
    wire.picture_spark = to_wire(p->picture_spark);
    wire.picture_halo = to_wire(p->picture_halo);
    for (int i = 0; i < 64; i++) wire.gray[i] = to_wire(p->gray[i]);
    const LookColors *c = look_colors();
    lw.face = to_wire(c->face);
    lw.edge = to_wire(c->edge);
    lw.line = to_wire(c->line);
    lw.pressed = to_wire(c->pressed);
    lw.glow = to_wire(c->glow);
    lw.key = to_wire(c->key);
    lw.spark = to_wire(c->spark);
}

/* ------------------------------------------------- drawing into a band */

/* Rows [y0, y0 + rows) of the panel, in `band`. Everything below clips to
 * it, so a widget is drawn by calling the same code once per band. */
typedef struct { uint16_t *px; int y0, rows; } Band;

static void fill(const Band *b, int x, int y, int w, int h, uint16_t c)
{
    int ya = y < b->y0 ? b->y0 : y;
    int yb = y + h > b->y0 + b->rows ? b->y0 + b->rows : y + h;
    int xa = x < 0 ? 0 : x;
    int xb = x + w > W ? W : x + w;
    for (int yy = ya; yy < yb; yy++) {
        uint16_t *row = b->px + (size_t)(yy - b->y0) * W;
        for (int xx = xa; xx < xb; xx++) row[xx] = c;
    }
}

static void frame(const Band *b, int x, int y, int w, int h, int t, uint16_t c)
{
    fill(b, x, y, w, t, c);
    fill(b, x, y + h - t, w, t, c);
    fill(b, x, y, t, h, c);
    fill(b, x + w - t, y, t, h, c);
}

/* A disc (ring with inner radius ri > 0) centred at (cx, cy). */
static void disc(const Band *b, int cx, int cy, int r, int ri, uint16_t c)
{
    for (int dy = -r; dy <= r; dy++) {
        const int y = cy + dy;
        if (y < b->y0 || y >= b->y0 + b->rows) continue;
        for (int dx = -r; dx <= r; dx++) {
            const int d = dx * dx + dy * dy;
            if (d <= r * r && d >= ri * ri && cx + dx >= 0 && cx + dx < W) {
                b->px[(size_t)(y - b->y0) * W + cx + dx] = c;
            }
        }
    }
}

/* `s` in `font` with its cell's top-left at (x, y), only the pixels inside
 * columns [cx0, cx1). */
static void textf(const Band *b, const PanelFont *font, int x, int y, const char *s, uint16_t c,
                  int cx0, int cx1)
{
    const int ya = y < b->y0 ? b->y0 : y;
    const int yb = y + font->h > b->y0 + b->rows ? b->y0 + b->rows : y + font->h;
    if (cx0 < 0) cx0 = 0;
    if (cx1 > W) cx1 = W;
    for (int yy = ya; yy < yb; yy++) {
        uint16_t *row = b->px + (size_t)(yy - b->y0) * W;
        for (int i = 0; s[i]; i++) {
            const unsigned char *bits = panel_font_row(font, (unsigned char)s[i], yy - y);
            for (int gx = 0; gx < font->w; gx++) {
                if (!((bits[gx >> 3] >> (7 - (gx & 7))) & 1)) continue;
                const int xx = x + i * font->w + gx;
                if (xx >= cx0 && xx < cx1) row[xx] = c;
            }
        }
    }
}

/* The same in UI_FONT. */
static void text(const Band *b, int x, int y, const char *s, uint16_t c, int cx0, int cx1)
{
    textf(b, &UI_FONT, x, y, s, c, cx0, cx1);
}

static int text_w(const char *s) { return (int)strlen(s) * UI_FONT.w; }

/* Centred in a box, clipped to it. On a narrow panel a label too long for
 * its box drops to Spleen 8x16 ("REJECT" beside the step arrows). */
static void text_in(const Band *b, int x, int y, int w, int h, const char *s, uint16_t c)
{
    const PanelFont *f = &UI_FONT;
    if (TOUCH_PANEL_SMALL && text_w(s) > w - 4) f = &panel_font_spleen8x16;
    const int tw = (int)strlen(s) * f->w;
    textf(b, f, x + (w - tw) / 2, y + (h - f->h) / 2, s, c, x, x + w);
}

/* ------------------------------------------------------- the look's art */

/* An icon (look-art.h) at 2x, centred in the 24x24 box at (x, y): one art
 * pixel is a 2x2 block, the stroke of Spleen 16x32. */
#define ICON_BOX 24

static void draw_icon(const Band *b, LookIcon icon, int x, int y, uint16_t c)
{
    if (icon < 0 || icon >= LOOK_ICON_COUNT) return;
    if (b->y0 >= y + ICON_BOX || b->y0 + b->rows <= y) return;
    const LookIconInfo *in = &look_icon_info[icon];
    const int ox = x + (12 - in->w), oy = y + (12 - in->h);
    for (int r = 0; r < in->h; r++) {
        const uint8_t *row = look_icon_bits + in->offset + 2 * r;
        const unsigned v = (unsigned)row[0] << 4 | row[1] >> 4;
        for (int k = 0; k < in->w; k++) {
            if (v & (0x800u >> k)) fill(b, ox + 2 * k, oy + 2 * r, 2, 2, c);
        }
    }
}

/* The boot logo (look-art.h) at `s`x (1 or 2) with its top-left at (x, y). */
static void draw_logo(const Band *b, int x, int y, int s)
{
    const int h = s * LOOK_LOGO_H;
    const int ya = b->y0 > y ? b->y0 : y;
    const int yb = b->y0 + b->rows < y + h ? b->y0 + b->rows : y + h;
    const uint16_t ink[4] = {0, lw.glow, wire.fg[OLED_ROLE_ACCENT], lw.key};
    for (int yy = ya; yy < yb; yy++) {
        const uint8_t *src = look_logo + (size_t)((yy - y) / s) * LOOK_LOGO_STRIDE;
        uint16_t *row = b->px + (size_t)(yy - b->y0) * W;
        for (int cx = 0; cx < LOOK_LOGO_W; cx++) {
            const int v = (src[cx >> 2] >> (6 - 2 * (cx & 3))) & 3;
            const int xx = x + s * cx;
            if (!v || xx < 0 || xx + s > W) continue;
            for (int k = 0; k < s; k++) row[xx + k] = ink[v];
        }
    }
}

/* `s` with the website's glow (.glow: a soft green halo), then `s` itself. */
static void text_glow(const Band *b, int x, int y, const char *s, uint16_t c)
{
    static const int8_t off[][2] = {{-2, 0}, {2, 0}, {0, -2}, {0, 2}, {-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    for (size_t i = 0; i < sizeof off / sizeof off[0]; i++)
        text(b, x + off[i][0], y + off[i][1], s, lw.glow, 0, W);
    text(b, x, y, s, c, 0, W);
}

/* ------------------------------------------- icons beside rows and titles */

/*
 * The screens are the knob's (oled-core), so nothing says "this row is the
 * Receive item". The text does: a list row is "> Label" (selected) or
 * "  Label" on rows 1-6, a title is row 0, and look_icon_for() knows the
 * labels. A row that gets an icon is redrawn here over what panel-color.c
 * drew: the "> " marker gives way to the icon (the selection bar still says
 * which row is selected), the label stays where it was; a title moves right
 * to make room for its icon, if it still fits. Icons are still pictures:
 * nothing here moves.
 */
#define ROW_PITCH      (H / OLED_PAGES)                /* 40 */
#define ROW_TEXT_Y     ((ROW_PITCH - TEXT_FONT.h) / 2) /* the glyphs' top in a row */
/* A list row's icon replaces its "> " marker. On 480 px the marker's two
   columns (44 px) hold the icon; on a narrow panel they are 22 px, so the
   icon moves to the edge and the label right by ICON_LIST_DX. */
#if TOUCH_PANEL_SMALL
#  define ICON_LIST_X  2
#  define ICON_LIST_DX 8
#else
#  define ICON_LIST_X  12
#  define ICON_LIST_DX 0
#endif
#define TITLE_ICON_GAP 10
/* How far a title moves off a narrow panel's rounded top-left corner. */
#define CORNER_DX      8

typedef struct {
    LookIcon icon;
    int8_t kind;        /* 0 none, 1 list row, 2 title */
    int8_t first_col;   /* the first glyph redrawn (the label's), frame column */
    int16_t dx;         /* how far the glyphs move right */
    int16_t icon_x;
    bool selected;
    bool back;          /* the title row: a "<" at its left (touch_ui_back_arrow()) */
} RowDeco;

/* The back arrow's left edge and the title's least x beside it. */
#define BACK_ARROW_X   20
#define BACK_TITLE_X   56

static void chevron(const Band *b, int x, int y, int h, int dir, uint16_t c);

/* First panel column of frame column `c`, as panel-color.c lays them out. */
static int col_x(int c) { return (c * W + OLED_WIDTH - 1) / OLED_WIDTH; }

/* Row `page` as text, spaces where columns were skipped (touch-ui.c's
 * row_text), and the frame column of its first glyph (-1 if none). */
static void row_text(const uint8_t *glyphs, int page, char *out, int cap, int *first)
{
    const uint8_t *g = glyphs + (size_t)page * OLED_WIDTH;
    int n = 0, next = 0;
    *first = -1;
    for (int c = 0; c < OLED_WIDTH && n < cap - 1; c++) {
        if (!g[c]) continue;
        if (*first < 0) *first = c;
        for (int gap = c - next; gap >= 6 && n < cap - 1; gap -= 6) out[n++] = ' ';
        if (n < cap - 1) out[n++] = (char)g[c];
        next = c + 6;
    }
    out[n] = '\0';
}

static int last_col(const uint8_t *glyphs, int page)
{
    for (int c = OLED_WIDTH - 1; c >= 0; c--)
        if (glyphs[(size_t)page * OLED_WIDTH + c]) return c;
    return -1;
}

/* Which rows get an icon. The title must stay left of `title_limit` (the
 * padlock's corner, when it is shown). */
static void plan_rows(const uint8_t *glyphs, int title_limit, bool back, RowDeco deco[OLED_PAGES])
{
    memset(deco, 0, sizeof(RowDeco) * OLED_PAGES);
    char t[OLED_CHARS_PER_LINE + 2];
    int first;
    /* List rows: all or none, so the labels stay in one column. */
    bool any = false, list[OLED_PAGES] = {false};
    for (int p = 1; p < OLED_PAGES - 1; p++) {
        row_text(glyphs, p, t, sizeof t, &first);
        const bool sel = first == 0 && t[0] == '>' && t[1] == ' ';
        const bool unsel = first == 12 && t[0] == ' ' && t[1] == ' ';
        if (!(sel || unsel) || !t[2] || t[2] == ' ') continue;
        list[p] = true;
        deco[p].selected = sel;
        deco[p].icon = look_icon_for(t + 2);
        if (deco[p].icon != LOOK_ICON_NONE) any = true;
    }
    for (int p = 1; p < OLED_PAGES - 1; p++) {
        if (!any || !list[p]) {
            deco[p].icon = LOOK_ICON_NONE;
            continue;
        }
        deco[p].kind = 1;
        deco[p].first_col = 12;
        deco[p].dx = ICON_LIST_DX;
        deco[p].icon_x = ICON_LIST_X;
    }
    /* The title, moved right by its icon's width (half of it if centred). */
    row_text(glyphs, 0, t, sizeof t, &first);
    deco[0].icon = LOOK_ICON_NONE;
    if (back) {
        /* A phone's header: "<" then the title, no icon, the title moved
           right only as far as it has to be to clear the arrow. */
        deco[0].kind = 2;
        deco[0].back = true;
        deco[0].first_col = (int8_t)(first < 0 ? 0 : first);
        if (first >= 0) {
            const int glyph_x = col_x(first) + (col_x(first + 6) - col_x(first) - TEXT_FONT.w) / 2;
            deco[0].dx = (int16_t)(glyph_x < BACK_TITLE_X ? BACK_TITLE_X - glyph_x : 0);
        }
        return;
    }
    const LookIcon ti = first >= 0 ? look_icon_for(t) : LOOK_ICON_NONE;
    const int lc = last_col(glyphs, 0);
    if (ti == LOOK_ICON_NONE) {
        /* A title against the left edge is in the rounded corner on a
           narrow panel: move it right, if it still fits. */
        if (TOUCH_PANEL_SMALL && first == 0 && col_x(lc + 6) + CORNER_DX <= title_limit) {
            deco[0] = (RowDeco){LOOK_ICON_NONE, 2, 0, CORNER_DX, 0, false, false};
        }
        return;
    }
    const int shift = (first < 6 ? ICON_BOX + TITLE_ICON_GAP + 2 : (ICON_BOX + TITLE_ICON_GAP) / 2) +
                      (TOUCH_PANEL_SMALL && first < 6 ? CORNER_DX : 0);
    const int glyph_x = col_x(first) + (col_x(first + 6) - col_x(first) - TEXT_FONT.w) / 2;
    if (col_x(lc + 6) + shift > title_limit) return;
    deco[0] = (RowDeco){ti, 2, (int8_t)first, (int16_t)shift,
                        (int16_t)(glyph_x + shift - ICON_BOX - TITLE_ICON_GAP), false, false};
}

/* The glyphs of row `page` from frame column `from`, moved `dx` right, each
 * centred in its cell as panel-color.c draws them, in their roles' colours. */
static void row_glyphs(const Band *b, const PanelFrame *f, int page, int from, int dx, bool selected)
{
    const PanelFont *font = &TEXT_FONT;
    const uint8_t *g = f->glyphs + (size_t)page * OLED_WIDTH;
    const uint8_t *ro = f->roles + (size_t)page * OLED_WIDTH;
    const int y = page * ROW_PITCH + ROW_TEXT_Y;
    for (int c = from; c < OLED_WIDTH; c++) {
        if (!g[c]) continue;
        uint16_t fg;
        if (ro[c] == OLED_ROLE_AUTO || ro[c] >= OLED_ROLE_COUNT)
            fg = selected ? wire.select_fg : wire.fg[page == 0 ? OLED_ROLE_ACCENT : OLED_ROLE_TEXT];
        else
            fg = wire.fg[ro[c]];
        const int cx0 = col_x(c), cx1 = c + 6 > OLED_WIDTH ? W : col_x(c + 6);
        const char s[2] = {(char)g[c], 0};
        textf(b, font, cx0 + (cx1 - cx0 - font->w) / 2 + dx, y, s, fg, 0, W);
    }
}

static uint16_t icon_color(const PanelFrame *f, const RowDeco *d, int page)
{
    if (d->selected) return wire.select_fg;
    if (look_icon_danger(d->icon)) return wire.fg[OLED_ROLE_DANGER];
    /* A title's icon takes the title's colour ("Signed" is OK green). */
    const uint8_t r = f->roles[(size_t)page * OLED_WIDTH + d->first_col];
    if (page == 0 && r != OLED_ROLE_AUTO && r < OLED_ROLE_COUNT) return wire.fg[r];
    return wire.fg[OLED_ROLE_ACCENT];
}

static void draw_row_decos(const Band *b, const PanelFrame *f, const RowDeco deco[OLED_PAGES])
{
    for (int p = 0; p < OLED_PAGES - 1; p++) {
        const RowDeco *d = &deco[p];
        if (!d->kind) continue;
        const int y = p * ROW_PITCH + ROW_TEXT_Y;
        if (b->y0 >= y + TEXT_FONT.h || b->y0 + b->rows <= y) continue;
        /* Over the glyphs' rows only: the selection bar and the title's rule
         * in the leading stay as they were. */
        fill(b, 0, y, W, TEXT_FONT.h, d->selected ? wire.select_bg : wire.bg);
        row_glyphs(b, f, p, d->first_col, d->dx, d->selected);
        draw_icon(b, d->icon, d->icon_x, p * ROW_PITCH + (ROW_PITCH - ICON_BOX) / 2, icon_color(f, d, p));
        if (d->back) chevron(b, BACK_ARROW_X, y + 4, 24, -1, wire.fg[OLED_ROLE_TEXT]);
    }
}

/* --------------------------------------------- the touch layer's extras */

static TouchHoldTarget hold_target = TOUCH_HOLD_NONE;
static int hold_permille;

void oled_st7796_set_hold(TouchHoldTarget target, int permille)
{
    hold_target = target;
    hold_permille = permille < 0 ? 0 : permille > 1000 ? 1000 : permille;
}

#define FOOT_Y0     (H - H / OLED_PAGES)       /* 280: row 7 */
#define BTN_TOP     (FOOT_Y0 + 3)
#define BTN_BOTTOM  (H - 3)
#define BTN_GAP     12

/* The padlock: a 28x30 icon in the title row's right corner. The touch
 * target (TOUCH_UI_LOCK_W x _H) is larger than what is drawn. */
#define LOCK_CLEAR_X (W - 46)                  /* the title is clipped from here */
#define LOCK_CLEAR_H 36                        /* above the title's rule */
#define LOCK_X       (W - 38)
#define LOCK_Y       4

/* A padlock 28s wide and 32s tall with its top-left at (x, y): a ring for
 * the shackle (its lower half hidden by the body), a body that fills green
 * from the bottom with `permille`, a keyhole. s = 1 is the title-row icon,
 * s = 4 the lock screen's. `lift` raises the shackle that many pixels, its
 * right leg out of the body: the padlock open, for the key spark. */
static void draw_padlock(const Band *b, int x, int y, int s, int permille, int lift)
{
    if (b->y0 >= y + 32 * s || b->y0 + b->rows <= y) return;
    const uint16_t ink = wire.fg[OLED_ROLE_ACCENT];
    const int cx = x + 14 * s, cy = y + 9 * s - lift;
    disc(b, cx, cy, 8 * s, 5 * s, ink);
    fill(b, cx - 8 * s, cy, 3 * s, 6 * s + lift, ink);
    fill(b, cx + 5 * s + 1, cy, 3 * s, lift ? 3 * s : 6 * s, ink);
    const int bx = x, by = y + 14 * s, bw = 28 * s, bh = 18 * s, t = 2 * s;
    fill(b, bx, by, bw, bh, wire.bg);
    frame(b, bx, by, bw, bh, t, ink);
    const int fh = (bh - 2 * t) * permille / 1000;
    if (fh > 0) fill(b, bx + t, by + bh - t - fh, bw - 2 * t, fh, wire.fg[OLED_ROLE_GOOD]);
    fill(b, bx + 12 * s, by + 6 * s, 4 * s, 6 * s, permille >= 500 ? wire.bg : ink);   /* keyhole */
}

/*
 * The key spark (the website's .key-spark): after an unlock, the padlock
 * opens and three sparks fly out of it, shrinking and fading in
 * LOOK_SPARK_STEPS steps, ~0.4 s in all. Each spark is the website's: a dot
 * with four arms, here 2x2 blocks. Only in the title row (above its rule),
 * and only where the padlock is: never on a protected screen.
 */
static int spark_step = -1;

void oled_st7796_set_spark(int step)
{
    spark_step = step >= 0 && step < LOOK_SPARK_STEPS ? step : -1;
}

esp_err_t oled_st7796_flush_spark(void) { return oled_st7796_flush_rows(0, ROW_PITCH); }

/* `a` toward `b` by `num`/`den`, native RGB565, then to wire order. */
static uint16_t blend_wire(uint16_t a, uint16_t b, int num, int den)
{
    const int ra = a >> 11, ga = (a >> 5) & 63, ba = a & 31;
    const int rb = b >> 11, gb = (b >> 5) & 63, bb = b & 31;
    const int r = ra + (rb - ra) * num / den, g = ga + (gb - ga) * num / den, bl = ba + (bb - ba) * num / den;
    return to_wire((uint16_t)(r << 11 | g << 5 | bl));
}

static void spark_block(const Band *b, int x, int y, uint16_t c)
{
    if (y < 0 || y + 2 > LOCK_CLEAR_H + 1) return;   /* not into the rule */
    fill(b, x, y, 2, 2, c);
}

static void draw_spark(const Band *b, int step)
{
    /* Three directions, x1000, at 180 and +-130 degrees: the padlock sits in
     * the corner and the row is barely taller than it, so they fly out to
     * its left, as a fan. */
    static const int16_t dir[3][2] = {{-1000, 0}, {-643, 766}, {-643, -766}};
    const int cx = LOCK_X + 14, cy = LOCK_Y + 16;
    const int rx = 30 + 8 * step, ry = 15 + step;
    static const int8_t arm[LOOK_SPARK_STEPS] = {3, 3, 2, 0};   /* the website's scale 1 -> 0.3 */
    const uint16_t c = blend_wire(look_colors()->spark, look_palette()->bg, step, LOOK_SPARK_STEPS);
    for (int i = 0; i < 3; i++) {
        const int x = cx + dir[i][0] * rx / 1000 - 1, y = cy + dir[i][1] * ry / 1000 - 1;
        spark_block(b, x, y, c);
        if (!arm[step]) continue;
        spark_block(b, x + arm[step], y, c);
        spark_block(b, x - arm[step], y, c);
        spark_block(b, x, y + arm[step], c);
        spark_block(b, x, y - arm[step], c);
    }
}

static void draw_lock(const Band *b, int permille, int spark)
{
    if (b->y0 >= LOCK_CLEAR_H) return;
    fill(b, LOCK_CLEAR_X, 0, W - LOCK_CLEAR_X, LOCK_CLEAR_H, wire.bg);
    draw_padlock(b, LOCK_X, LOCK_Y, 1, permille, spark >= 0 && spark < 3 ? 5 : 0);
    if (spark >= 0) draw_spark(b, spark);
}

/* The lock screen on glass: under "Keep holding" (row 2), a big padlock
 * that fills as the hold goes on, in place of the knob's text bar, and the
 * screen's last line under it. */
#define BIGLOCK_Y0    122                      /* below row 2 */
#if TOUCH_PANEL_SMALL
#define BIGLOCK_S     3                        /* 84 x 96 px, room for the note */
#else
#define BIGLOCK_S     4                        /* 112 x 128 px */
#endif
#define BIGLOCK_Y     (BIGLOCK_Y0 + 8)
#define BIGLOCK_NOTE  "Let go to cancel"

static void draw_lock_hold(const Band *b, int permille)
{
    if (b->y0 + b->rows <= BIGLOCK_Y0) return;
    fill(b, 0, BIGLOCK_Y0, W, H - BIGLOCK_Y0, wire.bg);
    draw_padlock(b, (W - 28 * BIGLOCK_S) / 2, BIGLOCK_Y, BIGLOCK_S, permille, 0);
    text_in(b, 0, BIGLOCK_Y + 32 * BIGLOCK_S + 4, W, H - (BIGLOCK_Y + 32 * BIGLOCK_S + 4), BIGLOCK_NOTE,
            wire.fg[OLED_ROLE_DIM]);
}

typedef struct { int x0, x1; const char *label; bool primary; bool hold; } Button;

static void draw_button(const Band *b, const Button *btn, int permille)
{
    if (!btn->label[0]) return;
    const int x = btn->x0, y = BTN_TOP, w = btn->x1 - btn->x0, h = BTN_BOTTOM - BTN_TOP;
    if (btn->hold) {
        /* Outlined; the bar grows from the left while held. */
        char label[TOUCH_UI_LABEL_MAX + 6];
        strcpy(label, "HOLD ");
        strcat(label, btn->label);
        if (text_w(label) > w - 8) strcpy(label, btn->label);
        const int fx = x + (w * permille) / 1000;
        fill(b, x, y, w, h, wire.bg);
        if (fx > x) fill(b, x, y, fx - x, h, wire.select_bg);
        frame(b, x, y, w, h, 2, wire.select_bg);
        const int tx = x + (w - text_w(label)) / 2, ty = y + (h - UI_FONT.h) / 2;
        text(b, tx, ty, label, wire.select_fg, x, fx);
        text(b, tx, ty, label, wire.fg[OLED_ROLE_TEXT], fx, x + w);
        return;
    }
    /* The website's buttons: green on a dark face with a green edge, or
       filled green with dark text. */
    fill(b, x, y, w, h, btn->primary ? wire.select_bg : lw.face);
    frame(b, x, y, w, h, 1, btn->primary ? wire.select_bg : lw.edge);
    text_in(b, x, y, w, h, btn->label, btn->primary ? wire.select_fg : wire.fg[OLED_ROLE_ACCENT]);
}

/* A step button (touch_ui_stepper()): the knob turned back (up) or on
 * (down), a filled triangle on a plain button's face. */
static void draw_tri_key(const Band *b, int x0, int y, int w, int h, bool up)
{
    fill(b, x0, y, w, h, lw.face);
    frame(b, x0, y, w, h, 1, lw.edge);
    const int cx = x0 + w / 2, cy = y + h / 2, half = 12;
    for (int i = 0; i <= half; i++) {
        const int row = up ? cy - half / 2 + i : cy + half / 2 - i;
        fill(b, cx - i, row, 2 * i + 1, 1, wire.fg[OLED_ROLE_ACCENT]);
    }
}

static void draw_step(const Band *b, int x0, int x1, bool up)
{
    draw_tri_key(b, x0, BTN_TOP, x1 - x0, BTN_BOTTOM - BTN_TOP, up);
}

/* The buttons beside a full-screen QR (touch_ui_qr_key()): in the light
 * strips left and right of the code, a third of the height each, so a
 * thumb finds them without touching the code. */
static OledQrKeysFn qr_keys_fn;

void oled_st7796_set_qr_keys(OledQrKeysFn fn) { qr_keys_fn = fn; }

#define QR_KEY_PAD 6
#define QR_KEY_H   72

static void qr_label_key(const Band *b, int x, int w, int cy, const char *label)
{
    const int y = cy - QR_KEY_H / 2;
    fill(b, x, y, w, QR_KEY_H, lw.face);
    frame(b, x, y, w, QR_KEY_H, 1, lw.edge);
    text_in(b, x, y, w, QR_KEY_H, label, wire.fg[OLED_ROLE_ACCENT]);
}

static void draw_qr_keys(const Band *b, const TouchQrKeys *k)
{
    const int strip = touch_ui_qr_strip(W, H);
    if (strip) {
        /* Portrait: the slots touch_ui_qr_key() reads, under the code. */
        const int n = k->steps ? 4 : 2, y = H - strip + 4, h = strip - 10;
        for (int i = 0; i < n; i++) {
            const int x0 = W * i / n + 4, w = W * (i + 1) / n - W * i / n - 8;
            const char *label = i == 0 ? k->back : i == n - 1 ? k->ok : NULL;
            if (label) {
                fill(b, x0, y, w, h, lw.face);
                frame(b, x0, y, w, h, 1, lw.edge);
                text_in(b, x0, y, w, h, label, wire.fg[OLED_ROLE_ACCENT]);
            } else if (i > 0 && i < n - 1) {
                draw_tri_key(b, x0, y, w, h, i == 1);
            }
        }
        return;
    }
    const int bar = touch_ui_qr_bar(W, H);
    const int x = QR_KEY_PAD, w = bar - 2 * QR_KEY_PAD;
    if (k->back) qr_label_key(b, x, w, H / 2, k->back);
    const int rx = W - bar + QR_KEY_PAD;
    if (k->ok) qr_label_key(b, rx, w, H / 2, k->ok);
    if (k->steps) {
        draw_tri_key(b, rx, H / 6 - QR_KEY_H / 2, w, QR_KEY_H, true);
        draw_tri_key(b, rx, H - H / 6 - QR_KEY_H / 2, w, QR_KEY_H, false);
    }
}

/* The scrollbar: a 4-px track on the right edge between the title and the
 * footer, the thumb visible/total of it at top/total. */
#define SCROLL_X  (W - 5)
#define SCROLL_W  4
#define SCROLL_Y0 44
/* Ends clear of a narrow panel's rounded bottom-right corner. */
#define SCROLL_Y1 (TOUCH_PANEL_SMALL ? H - 24 : 276)

static void draw_scroll(const Band *b, OledScroll sc)
{
    if (sc.visible <= 0 || sc.total <= sc.visible) return;
    const int len = SCROLL_Y1 - SCROLL_Y0;
    int thumb = len * sc.visible / sc.total;
    if (thumb < 24) thumb = 24;
    int top = sc.top < 0 ? 0 : sc.top > sc.total - sc.visible ? sc.total - sc.visible : sc.top;
    const int y = SCROLL_Y0 + (len - thumb) * top / (sc.total - sc.visible);
    fill(b, SCROLL_X, SCROLL_Y0, SCROLL_W, len, lw.line);
    fill(b, SCROLL_X, y, SCROLL_W, thumb, wire.fg[OLED_ROLE_ACCENT]);
}

/* -------------------------------------------------------------------- API */

esp_err_t oled_i2c_init(void) { return ESP_OK; }

esp_err_t oled_init(void)
{
    build_wire_palette();
    /* Spleen 16x32 in each 22-px column and 40-px row: 2-px strokes and
       ~20-px capitals, instead of the 5x7 at 4x5 (4-5 px strokes, 35 px). */
    panel_color_set_font(&TEXT_FONT);
    if (!st7796_init()) {
        ESP_LOGE(TAG, "ST7796 init failed");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "ST7796 %dx%d, MADCTL 0x%02x", W, H, LEEK_ST7796_MADCTL);
    return ESP_OK;
}

static bool backlight_on;

static void backlight_once(void)
{
    if (!backlight_on) {
        st7796_backlight(1000);
        backlight_on = true;
    }
}

/* Render and send panel rows [y0, y1) of the oled-core screen. */
static esp_err_t flush_rows(int y0, int y1)
{
    if (!st7796_ready()) return ESP_ERR_INVALID_STATE;
    PanelFrame f = {
        .frame = oled_core_framebuffer(),
        .glyphs = oled_core_glyphs(),
        .roles = oled_core_roles(),
        .picture = oled_core_panel_picture(),
        .tint = oled_core_panel_tint(),
    };
    f.qr = oled_core_last_qr(&f.qr_inverted);
    f.qr_caption = oled_core_qr_caption();
    f.qr_fill = oled_core_qr_fill();
    const OledPanelGray g = oled_core_panel_gray();
    f.gray = g.px;
    f.gray_x = g.x; f.gray_y = g.y; f.gray_w = g.w; f.gray_h = g.h;

    const bool picture = f.qr != NULL || f.picture != NULL;
    const TouchScreen ts = {.glyphs = f.glyphs, .qr_shown = picture, .lock_icon = BOARD_LOCK_ICON};
    TouchQrKeys qk = {0};
    if (f.qr && qr_keys_fn) qr_keys_fn(&qk.back, &qk.ok, &qk.steps);
    const bool qr_keys = qk.back || qk.ok || qk.steps;
    char left[TOUCH_UI_LABEL_MAX + 1], right[TOUCH_UI_LABEL_MAX + 1];
    const bool footer = touch_ui_footer(&ts, left, right);
    const bool hold_ok = footer && touch_ui_hold_button(&ts);
    /* With step arrows the footer is in four, as touch_ui_footer_zone()
       splits it: left, up, down, right. */
    const bool step = footer && touch_ui_stepper(&ts);
    const int split_l = step ? W / 3 : W / 2, split_r = step ? W * 2 / 3 : W / 2;
    const Button btn[2] = {
        {BTN_GAP, split_l - BTN_GAP / 2, left, false, false},
        {split_r + BTN_GAP / 2, W - BTN_GAP, right, true, hold_ok},
    };
    /* The padlock while it is offered, and under the finger holding it
     * even once the lock screen has replaced the menu. */
    const int lock_hold = picture ? -1 : oled_core_lock_hold();
    const bool lock = !picture && lock_hold < 0 &&
                      (touch_ui_lock_icon(&ts) || hold_target == TOUCH_HOLD_LOCK);
    const OledScroll sc = picture ? (OledScroll){0} : oled_core_scroll();
    /* Icons beside the rows and the title that have one. */
    RowDeco deco[OLED_PAGES];
    plan_rows(f.glyphs, lock ? LOCK_CLEAR_X : W - 8, !picture && touch_ui_back_arrow(&ts), deco);
    const bool decos = !picture && f.gray == NULL;
    /* The key spark, only beside the padlock and never on a screen that
       asks for a decision (touch_ui_protected()). */
    const int spark = lock && !touch_ui_protected(&ts) ? spark_step : -1;

    /* On a portrait panel a QR with buttons is a square at the top, the
       buttons in the strip under it (touch_ui_qr_strip()). */
    const int qr_h = qr_keys ? H - touch_ui_qr_strip(W, H) : H;

    for (int y = y0; y < y1; y += BAND_ROWS) {
        const int rows = (y1 - y < BAND_ROWS) ? y1 - y : BAND_ROWS;
        const int drawn = y >= qr_h ? 0 : y + rows > qr_h ? qr_h - y : rows;
        if (drawn) panel_color_render(&f, &wire, W, qr_h, y, drawn, band);
        for (int i = drawn * W; i < rows * W; i++) band[i] = wire.bg;
        const Band b = {band, y, rows};
        if (decos) draw_row_decos(&b, &f, deco);
        if (footer && y + rows > FOOT_Y0) {
            fill(&b, 0, FOOT_Y0, W, H - FOOT_Y0, wire.bg);
            draw_button(&b, &btn[0], 0);
            draw_button(&b, &btn[1], hold_target == TOUCH_HOLD_OK ? hold_permille : 0);
            if (step) {
                draw_step(&b, W / 3 + BTN_GAP / 2, W / 2 - BTN_GAP / 2, true);
                draw_step(&b, W / 2 + BTN_GAP / 2, W * 2 / 3 - BTN_GAP / 2, false);
            }
        }
        if (qr_keys) draw_qr_keys(&b, &qk);
        if (lock) draw_lock(&b, hold_target == TOUCH_HOLD_LOCK ? hold_permille : 0, spark);
        if (lock_hold >= 0) draw_lock_hold(&b, lock_hold);
        draw_scroll(&b, sc);
        st7796_write_rows((uint16_t)y, (uint16_t)rows, band);
    }
    backlight_once();
    return ESP_OK;
}

esp_err_t oled_flush(void) { return flush_rows(0, H); }

esp_err_t oled_st7796_flush_rows(int y0, int y1)
{
    if (y0 < 0) y0 = 0;
    if (y1 > H) y1 = H;
    return y0 < y1 ? flush_rows(y0, y1) : ESP_OK;
}

esp_err_t oled_st7796_flush_lock_hold(void) { return flush_rows(BIGLOCK_Y, BIGLOCK_Y + 32 * BIGLOCK_S); }

esp_err_t oled_st7796_flush_hold(void)
{
    if (hold_target == TOUCH_HOLD_OK) return flush_rows(FOOT_Y0, H);
    if (hold_target == TOUCH_HOLD_LOCK) return flush_rows(0, 40);
    esp_err_t e = flush_rows(0, 40);
    if (e == ESP_OK) e = flush_rows(FOOT_Y0, H);
    return e;
}

/* ------------------------------------------------------ native widgets */

typedef void (*WidgetFn)(const Band *b, const void *ctx);

static esp_err_t draw_widget(WidgetFn fn, const void *ctx, int y0, int y1)
{
    if (!st7796_ready()) return ESP_ERR_INVALID_STATE;
    if (y0 < 0) y0 = 0;
    if (y1 > H) y1 = H;
    for (int y = y0; y < y1; y += BAND_ROWS) {
        const int rows = (y1 - y < BAND_ROWS) ? y1 - y : BAND_ROWS;
        const Band b = {band, y, rows};
        fill(&b, 0, y, W, rows, wire.bg);
        fn(&b, ctx);
        st7796_write_rows((uint16_t)y, (uint16_t)rows, band);
    }
    /* The band held the pad's digits as pixels: leave nothing behind. */
    memset(band, 0, sizeof band);
    backlight_once();
    return ESP_OK;
}

typedef enum { KEY_PLAIN, KEY_PRIMARY, KEY_DANGER } KeyStyle;

static void draw_key(const Band *b, int x, int y, int w, int h, const char *label,
                     KeyStyle style, bool enabled, bool pressed)
{
    if (b->y0 >= y + h || b->y0 + b->rows <= y) return;
    if (!enabled) {
        frame(b, x, y, w, h, 1, lw.line);
        text_in(b, x, y, w, h, label, wire.gray[22]);
        return;
    }
    uint16_t face, edge, ink;
    switch (style) {
    case KEY_PRIMARY:
        face = pressed ? lw.pressed : wire.select_bg;
        edge = face;
        ink = wire.select_fg;
        break;
    case KEY_DANGER:
        face = pressed ? wire.fg[OLED_ROLE_DANGER] : wire.bg;
        edge = wire.fg[OLED_ROLE_DANGER];
        ink = pressed ? wire.bg : wire.fg[OLED_ROLE_DANGER];
        break;
    default:
        face = pressed ? wire.select_bg : lw.face;
        edge = pressed ? wire.select_bg : lw.line;
        ink = pressed ? wire.select_fg : wire.fg[OLED_ROLE_TEXT];
        break;
    }
    fill(b, x, y, w, h, face);
    frame(b, x, y, w, h, 2, edge);
    text_in(b, x, y, w, h, label, ink);
}

/* The delete key's icon, a "backspace" arrow pointing left (the way text is
 * deleted in a left-to-right word; BIP-39 words are always typed that way):
 * a pentagon outline 2 px thick with an X inside, centred on (cx, cy). */
static void draw_backspace(const Band *b, int cx, int cy, uint16_t ink)
{
    const int hh = 11, tip = 11, bw = 22;     /* half height, tip length, body */
    const int x0 = cx - (tip + bw) / 2;       /* the point */
    const int x1 = x0 + tip + bw;             /* the right edge */
    for (int dy = -hh; dy <= hh; dy++) {
        const int y = cy + dy;
        const int ady = dy < 0 ? -dy : dy;
        const int left = x0 + ady * tip / hh;
        if (ady >= hh - 1) {
            fill(b, left, y, x1 - left, 1, ink);           /* top and bottom */
        } else {
            fill(b, left, y, 2, 1, ink);                   /* slanted side */
            fill(b, x1 - 2, y, 2, 1, ink);                 /* right side */
        }
    }
    /* The X, in the body. */
    const int xc = x0 + tip + bw / 2 - 1, r = 5;
    for (int d = -r; d <= r; d++) {
        fill(b, xc + d, cy + d, 2, 1, ink);
        fill(b, xc + d, cy - d, 2, 1, ink);
    }
}

typedef struct {
    const PinPad *p;
    const char *title, *status;
    int pressed;
} PinPadCtx;

static void pin_pad_fn(const Band *b, const void *v)
{
    const PinPadCtx *c = v;
    const int lx = PIN_PAD_LEFT_X, lw = PIN_PAD_LEFT_W;
    if (c->title) text(b, lx, PIN_PAD_TITLE_Y, c->title, wire.fg[OLED_ROLE_ACCENT], lx, lx + lw);
    /* One dot per possible digit: filled for each typed, a ring for the rest.
     * All PIN_PAD_MAX_LEN are shown, so the field does not say how long the
     * PIN must be. */
    const int n = c->p->max_len ? c->p->max_len : PIN_PAD_MAX_LEN;
    /* Under the title on 480 px; centred across a narrow panel. */
    const int dx0 = TOUCH_PANEL_SMALL ? (W - n * 22) / 2 : lx;
    for (int i = 0; i < n; i++) {
        const int cx = dx0 + 11 + i * 22, cy = PIN_PAD_DOTS_Y;
        if (i < c->p->len) disc(b, cx, cy, 7, 0, wire.fg[OLED_ROLE_TEXT]);
        else disc(b, cx, cy, 7, 5, wire.fg[OLED_ROLE_DIM]);
    }
    if (c->status) text(b, lx, PIN_PAD_STATUS_Y, c->status, wire.fg[OLED_ROLE_DIM], lx, W - lx);
    for (int k = 0; k < PIN_PAD_KEYS; k++) {
        PinPadRect r;
        pin_pad_key_rect(k, &r);
        const KeyStyle st = k == PIN_PAD_KEY_OK ? KEY_PRIMARY : k == PIN_PAD_KEY_CANCEL ? KEY_DANGER : KEY_PLAIN;
        draw_key(b, r.x, r.y, r.w, r.h, pin_pad_key_label(c->p, k), st,
                 pin_pad_key_enabled(c->p, k), k == c->pressed);
    }
}

esp_err_t oled_st7796_draw_pin_pad(const PinPad *p, const char *title, const char *status,
                                   int pressed, int y0, int y1)
{
    const PinPadCtx c = {p, title, status, pressed};
    return draw_widget(pin_pad_fn, &c, y0, y1);
}

typedef struct {
    const SeedKeys *k;
    const char *title;
    int pressed;
} SeedCtx;

static void seed_fn(const Band *b, const void *v)
{
    const SeedCtx *c = v;
    const int ix = SEED_KEYS_INFO_X, iy = SEED_KEYS_INFO_Y, iw = SEED_KEYS_INFO_W, ih = SEED_KEYS_INFO_H;
    if (SEED_KEYS_INFO_FRAME) frame(b, ix, iy, iw, ih, 1, wire.rule);
    if (c->title) {
        /* One line if it fits, else two, split at the space that balances
         * them best ("Word 12 of 24" -> "Word 12" / "of 24"). */
        const int fit = (iw - 8) / UI_FONT.w;
        const int n = (int)strlen(c->title);
        if (n <= fit || !SEED_KEYS_INFO_FRAME) {
            text(b, ix + 4, iy + SEED_KEYS_TITLE_DY, c->title, wire.fg[OLED_ROLE_DIM], ix + 2, ix + iw - 2);
        } else {
            int best = -1, best_len = 1000;
            for (int i = 1; i < n; i++) {
                if (c->title[i] != ' ') continue;
                const int a = i, z = n - i - 1, m = a > z ? a : z;
                if (a <= fit && z <= fit && m < best_len) { best = i; best_len = m; }
            }
            char l1[24] = {0};
            const char *l2 = "";
            if (best > 0 && best < (int)sizeof l1) {
                memcpy(l1, c->title, (size_t)best);
                l2 = c->title + best + 1;
            } else {
                snprintf(l1, sizeof l1, "%s", c->title);
            }
            text(b, ix + 4, iy + 2, l1, wire.fg[OLED_ROLE_DIM], ix + 2, ix + iw - 2);
            text(b, ix + 4, iy + 31, l2, wire.fg[OLED_ROLE_DIM], ix + 2, ix + iw - 2);
        }
    }
    char shown[SEED_KEYS_WORD_MAX + 2];
    strcpy(shown, c->k->prefix);
    if (c->k->len < SEED_KEYS_WORD_MAX) strcat(shown, "_");
    text(b, ix + 4, iy + SEED_KEYS_PREFIX_DY, shown, wire.fg[OLED_ROLE_TEXT], ix + 2, ix + iw - 2);
    for (int key = 0; key < SEED_KEYS_COUNT; key++) {
        SeedKeysRect r;
        if (!seed_keys_key_rect(key, &r)) continue;
        const bool on = seed_keys_key_enabled(c->k, key);
        if (key >= SEED_KEY_SUGG0) {
            if (!on) {
                frame(b, r.x, r.y, r.w, r.h, 1, lw.line);
                continue;
            }
            /* The only word left is offered as the obvious next tap. */
            const KeyStyle st = c->k->nsugg == 1 ? KEY_PRIMARY : KEY_PLAIN;
            draw_key(b, r.x, r.y, r.w, r.h, seed_keys_key_label(c->k, key), st, true, key == c->pressed);
            continue;
        }
        if (key == SEED_KEY_DEL && c->k->len) {
            /* Deleting a letter: the backspace arrow instead of "DEL". */
            const bool down = key == c->pressed;
            draw_key(b, r.x, r.y, r.w, r.h, "", KEY_DANGER, on, down);
            if (b->y0 < r.y + r.h && b->y0 + b->rows > r.y)
                draw_backspace(b, r.x + r.w / 2, r.y + r.h / 2,
                               down ? wire.bg : wire.fg[OLED_ROLE_DANGER]);
            continue;
        }
        /* EXIT and BACK (DEL with nothing typed) are red, like the arrow above. */
        const bool red = key == SEED_KEY_CANCEL || key == SEED_KEY_DEL;
        const KeyStyle st = red ? KEY_DANGER : KEY_PLAIN;
        draw_key(b, r.x, r.y, r.w, r.h, seed_keys_key_label(c->k, key), st, on, key == c->pressed);
    }
}

esp_err_t oled_st7796_draw_seed_keys(const SeedKeys *k, const char *title, int pressed,
                                     int y0, int y1)
{
    const SeedCtx c = {k, title, pressed};
    return draw_widget(seed_fn, &c, y0, y1);
}

/* The whole touch seed flow (seed-flow.h). */
typedef struct {
    const SeedFlow *f;
    int permille;
} FlowCtx;

static void flow_fn(const Band *b, const void *v)
{
    const FlowCtx *c = v;
    const SeedFlow *f = c->f;
    SeedKeysRect r;
    switch (f->phase) {
    case SEED_FLOW_COUNT:
        text_in(b, 0, 16, W, 40, "How many words?", wire.fg[OLED_ROLE_ACCENT]);
        seed_flow_key_rect(f, SEED_FLOW_KEY_12, &r);
        draw_key(b, r.x, r.y, r.w, r.h, "12 words", KEY_PLAIN, true, f->lit == SEED_FLOW_KEY_12);
        seed_flow_key_rect(f, SEED_FLOW_KEY_24, &r);
        draw_key(b, r.x, r.y, r.w, r.h, "24 words", KEY_PLAIN, true, f->lit == SEED_FLOW_KEY_24);
        seed_flow_key_rect(f, SEED_FLOW_KEY_EXIT, &r);
        draw_key(b, r.x, r.y, r.w, r.h, "EXIT", KEY_DANGER, true, f->lit == SEED_FLOW_KEY_EXIT);
        return;
    case SEED_FLOW_WORDS: {
        char title[24];
        seed_flow_title(f, title);
        const SeedCtx sc = {&f->keys, title, f->lit};
        seed_fn(b, &sc);
        return;
    }
    case SEED_FLOW_REVIEW:
        break;
    }
    /* REVIEW. The header says what the checksum says, and nothing more: a
     * bad one cannot name the wrong word, so every word is marked. */
    if (f->checksum_ok) text_in(b, 0, 4, W, 36, "Checksum OK", wire.fg[OLED_ROLE_GOOD]);
    else text_in(b, 0, 4, W, 36, "Bad checksum: recheck", wire.fg[OLED_ROLE_DANGER]);
    for (int i = 0; i < f->count; i++) {
        if (!seed_flow_key_rect(f, SEED_FLOW_KEY_CELL0 + i, &r)) continue;
        if (b->y0 >= r.y + r.h || b->y0 + b->rows <= r.y) continue;
        const bool lit = f->lit == SEED_FLOW_KEY_CELL0 + i;
        fill(b, r.x, r.y, r.w, r.h, lit ? wire.select_bg : lw.face);
        frame(b, r.x, r.y, r.w, r.h, 2, f->recheck[i] ? wire.fg[OLED_ROLE_WARN] : lw.line);
        char num[12];
        snprintf(num, sizeof num, "%2d", i + 1);
        const int ty = r.y + (r.h - UI_FONT.h) / 2;
        text(b, r.x + 8, ty, num, lit ? wire.select_fg : wire.fg[OLED_ROLE_DIM], r.x, r.x + r.w);
        const char *w = seed_keys_word(f->words[i]);
        text(b, r.x + 8 + 3 * UI_FONT.w, ty, w ? w : "?",
             lit ? wire.select_fg : wire.fg[OLED_ROLE_TEXT], r.x, r.x + r.w);
    }
    const int rows = seed_flow_review_rows(f);
    if (rows > SEED_FLOW_ROWS_SHOWN) {
        const int y0 = SEED_FLOW_CELL_Y0,
                  len = SEED_FLOW_ROWS_SHOWN * (SEED_FLOW_CELL_H + SEED_FLOW_CELL_GAPY) - SEED_FLOW_CELL_GAPY;
        const int thumb = len * SEED_FLOW_ROWS_SHOWN / rows;
        const int y = y0 + (len - thumb) * f->review_top / (rows - SEED_FLOW_ROWS_SHOWN);
        fill(b, SCROLL_X, y0, SCROLL_W, len, lw.line);
        fill(b, SCROLL_X, y, SCROLL_W, thumb, wire.fg[OLED_ROLE_ACCENT]);
    }
    seed_flow_key_rect(f, SEED_FLOW_KEY_EXIT, &r);
    draw_key(b, r.x, r.y, r.w, r.h, "EXIT", KEY_DANGER, true, f->lit == SEED_FLOW_KEY_EXIT);
    seed_flow_key_rect(f, SEED_FLOW_KEY_IMPORT, &r);
    if (!f->checksum_ok) {
        draw_key(b, r.x, r.y, r.w, r.h, "IMPORT", KEY_PLAIN, false, false);
        return;
    }
    /* Held, like every protected approval: the bar fills from the left. */
    if (b->y0 >= r.y + r.h || b->y0 + b->rows <= r.y) return;
    const char *label = "HOLD IMPORT";
    const int fx = r.x + r.w * (c->permille < 0 ? 0 : c->permille) / 1000;
    fill(b, r.x, r.y, r.w, r.h, wire.bg);
    if (fx > r.x) fill(b, r.x, r.y, fx - r.x, r.h, wire.select_bg);
    frame(b, r.x, r.y, r.w, r.h, 2, wire.select_bg);
    const int tx = r.x + (r.w - text_w(label)) / 2, ty = r.y + (r.h - UI_FONT.h) / 2;
    text(b, tx, ty, label, wire.select_fg, r.x, fx);
    text(b, tx, ty, label, wire.fg[OLED_ROLE_TEXT], fx, r.x + r.w);
}

esp_err_t oled_st7796_draw_seed_flow(const SeedFlow *f, int permille, int y0, int y1)
{
    const FlowCtx c = {f, permille};
    return draw_widget(flow_fn, &c, y0, y1);
}

/* --------------------------------------------------------- boot screen */

/*
 * The website's boot screen (leekwallet-zcash-web, .boot): the logo with its
 * glow on the left, the wordmark under it, and on the right the boot lines
 * appearing one by one, each ending in a green OK, over a progress bar.
 * 480x320 is too short to stack them as the website does.
 */
#if TOUCH_PANEL_SMALL
/* Portrait: the logo at 1x top left, the name beside it, the checks under
   them across the width, the bar last. No room for "Tap to skip" under the
   bar; the note goes beside the logo. */
#define BOOT_LOGO_S   1                               /* 74 x 87 px */
#define BOOT_LOGO_X   12
#define BOOT_LOGO_Y   8
#define BOOT_WORD_X   (BOOT_LOGO_X + LOOK_LOGO_W + 14)
#define BOOT_WORD_Y   16
#define BOOT_ZEC_Y    44
#define BOOT_NOTE_Y   72
#define BOOT_LINE_X   14
#define BOOT_LINE_X1  (W - 14)
#define BOOT_LINE_Y0  102
#define BOOT_LINE_DY  25
#define BOOT_BAR_Y    256
#define BOOT_BAR_H    12
#define BOOT_FOOT_Y   (-1)                            /* none */
#else
#define BOOT_LOGO_S   2
#define BOOT_LOGO_X   12
#define BOOT_LOGO_Y   8                               /* 2x: 148 x 174 px */
#define BOOT_WORD_Y   192
#define BOOT_ZEC_Y    228
#define BOOT_LINE_X   200
#define BOOT_LINE_X1  (W - 10)
#define BOOT_LINE_Y0  14
#define BOOT_LINE_DY  38
#define BOOT_BAR_Y    252
#define BOOT_BAR_H    14
#define BOOT_FOOT_Y   282
#endif

typedef struct {
    const LookBootLine *lines;
    int n, shown, permille;
    const char *note;
} BootCtx;

static void boot_fn(const Band *b, const void *v)
{
    const BootCtx *c = v;
    const int cell = UI_FONT.w;
    const int logo_w = BOOT_LOGO_S * LOOK_LOGO_W;
    draw_logo(b, BOOT_LOGO_X, BOOT_LOGO_Y, BOOT_LOGO_S);
#if TOUCH_PANEL_SMALL
    text_glow(b, BOOT_WORD_X, BOOT_WORD_Y, "LeekWallet", wire.fg[OLED_ROLE_ACCENT]);
    text(b, BOOT_WORD_X, BOOT_ZEC_Y, "Zcash", wire.fg[OLED_ROLE_WARN], 0, W);
    (void)logo_w;
#else
    text_glow(b, BOOT_LOGO_X + (logo_w - text_w("LeekWallet")) / 2, BOOT_WORD_Y, "LeekWallet",
              wire.fg[OLED_ROLE_ACCENT]);
    text(b, BOOT_LOGO_X + (logo_w - text_w("Zcash")) / 2, BOOT_ZEC_Y, "Zcash", wire.fg[OLED_ROLE_WARN], 0, W);
    text(b, 8, BOOT_FOOT_Y, "Tap to skip", wire.fg[OLED_ROLE_DIM], 0, BOOT_LINE_X - 8);
#endif
    for (int i = 0; i < c->n && i < c->shown && i < LOOK_BOOT_LINES_MAX; i++) {
        const LookBootLine *l = &c->lines[i];
        const int y = BOOT_LINE_Y0 + i * BOOT_LINE_DY;
        if (b->y0 >= y + UI_FONT.h || b->y0 + b->rows <= y) continue;
        const int sx = BOOT_LINE_X1 - text_w(l->status);
        text(b, BOOT_LINE_X, y, l->label, wire.fg[OLED_ROLE_TEXT], BOOT_LINE_X, sx - cell);
        /* Dots from the label to the status, on the font's baseline. */
        for (int x = BOOT_LINE_X + text_w(l->label) + cell / 2; x + 2 <= sx - cell / 2; x += cell / 2)
            fill(b, x, y + UI_FONT.h * 3 / 4, 2, 2, wire.fg[OLED_ROLE_DIM]);
        const oled_role_t r = l->role > OLED_ROLE_AUTO && l->role < OLED_ROLE_COUNT ? l->role : OLED_ROLE_OK;
        text(b, sx, y, l->status, wire.fg[r], sx, W);
    }
    const int bw = BOOT_LINE_X1 - BOOT_LINE_X;
    frame(b, BOOT_LINE_X, BOOT_BAR_Y, bw, BOOT_BAR_H, 2, lw.edge);
    const int fw = (bw - 8) * (c->permille < 0 ? 0 : c->permille > 1000 ? 1000 : c->permille) / 1000;
    if (fw > 0) fill(b, BOOT_LINE_X + 4, BOOT_BAR_Y + 4, fw, BOOT_BAR_H - 8, wire.fg[OLED_ROLE_ACCENT]);
#if TOUCH_PANEL_SMALL
    if (c->note) text(b, BOOT_WORD_X, BOOT_NOTE_Y, c->note, wire.fg[OLED_ROLE_DIM], BOOT_WORD_X, W - 4);
#else
    if (c->note)
        text(b, BOOT_LINE_X1 - text_w(c->note), BOOT_FOOT_Y, c->note, wire.fg[OLED_ROLE_DIM], BOOT_LINE_X, W);
#endif
}

esp_err_t oled_st7796_draw_boot(const LookBootLine *lines, int n, int shown, int permille,
                                const char *note)
{
    const BootCtx c = {lines, n, shown, permille, note};
    return draw_widget(boot_fn, &c, 0, H);
}

esp_err_t oled_st7796_draw_boot_step(const LookBootLine *lines, int n, int shown, int permille,
                                     const char *note)
{
    const BootCtx c = {lines, n, shown, permille, note};
    esp_err_t e = ESP_OK;
    if (shown > 0 && shown <= LOOK_BOOT_LINES_MAX) {
        const int y = BOOT_LINE_Y0 + (shown - 1) * BOOT_LINE_DY;
        e = draw_widget(boot_fn, &c, y, y + UI_FONT.h);
    }
    if (e == ESP_OK) e = draw_widget(boot_fn, &c, BOOT_BAR_Y, BOOT_BAR_Y + BOOT_BAR_H);
    return e;
}

/* ------------------------------------------------------------ the rest */

/* ------------------------------------------------- phone-style lists */

/* A chevron 3 px thick, `h` tall, its point at (x, y + h / 2), pointing
 * left (dir < 0) or right. */
static void chevron(const Band *b, int x, int y, int h, int dir, uint16_t c)
{
    const int half = h / 2;
    for (int i = 0; i <= half; i++) {
        const int dx = dir < 0 ? x + i : x - i;
        fill(b, dir < 0 ? dx : dx - 3, y + half - i, 3, 2, c);
        fill(b, dir < 0 ? dx : dx - 3, y + half + i, 3, 2, c);
    }
}

/* A tick, its corner near (x, y). */
static void tick(const Band *b, int x, int y, uint16_t c)
{
    for (int i = 0; i < 8; i++) fill(b, x + i, y + i, 3, 3, c);
    for (int i = 0; i < 16; i++) fill(b, x + 8 + i, y + 8 - i, 3, 3, c);
}

static void list_switch(const Band *b, int x, int y, bool on)
{
    const uint16_t track = on ? lw.edge : lw.line;
    disc(b, x + 16, y + 16, 16, 0, track);
    disc(b, x + 42, y + 16, 16, 0, track);
    fill(b, x + 16, y, 26, 32, track);
    disc(b, on ? x + 42 : x + 16, y + 16, 12, 0, on ? wire.bg : wire.fg[OLED_ROLE_DIM]);
}

typedef struct {
    const TouchList *l;
    int scroll, pressed;
    bool scrolling;
} ListCtx;

/* A row's icon and label; closer to the edge on a narrow panel. */
#define LIST_ICON_X  (TOUCH_PANEL_SMALL ? 10 : 16)
#define LIST_LABEL_X (TOUCH_PANEL_SMALL ? 44 : 56)

static void list_row(const Band *b, const ListCtx *c, int i, int top)
{
    const TouchList *l = c->l;
    const TouchItem *it = &l->item[i];
    const int h = touch_list_item_h(l, i);
    if (b->y0 >= top + h || b->y0 + b->rows <= top) return;
    const PanelFont *font = &UI_FONT;
    const uint16_t ink = it->danger ? wire.fg[OLED_ROLE_DANGER] : wire.fg[OLED_ROLE_TEXT];
    const uint16_t dim = wire.fg[OLED_ROLE_DIM];

    if (it->kind == TOUCH_ITEM_SECTION) {
        text(b, 16, top + h - font->h, it->label, dim, 0, W);
        return;
    }
    if (it->kind == TOUCH_ITEM_SLIDER) {
        const int span = TOUCH_LIST_SLIDER_X1 - TOUCH_LIST_SLIDER_X0;
        const int pos = TOUCH_LIST_SLIDER_X0 +
                        (l->slider_max > 0 ? span * l->slider_value / l->slider_max : 0);
        text(b, (W - text_w(l->slider_text)) / 2, top + 10, l->slider_text,
             wire.fg[OLED_ROLE_ACCENT], 0, W);
        const int ty = top + 76;
        fill(b, TOUCH_LIST_SLIDER_X0, ty - 4, span, 8, lw.line);
        fill(b, TOUCH_LIST_SLIDER_X0, ty - 4, pos - TOUCH_LIST_SLIDER_X0, 8,
             wire.fg[OLED_ROLE_ACCENT]);
        disc(b, pos, ty, 20, 0, c->pressed == i ? wire.fg[OLED_ROLE_ACCENT]
                                                : wire.fg[OLED_ROLE_TEXT]);
        return;
    }
    if (c->pressed == i) fill(b, 0, top, W, h, lw.line);
    fill(b, 0, top + h - 1, W, 1, blend_wire(wire.bg, lw.line, 1, 2));

    const LookIcon icon = look_icon_for(it->label);
    if (icon != LOOK_ICON_NONE) {
        draw_icon(b, icon, LIST_ICON_X, top + (h - ICON_BOX) / 2,
                  it->danger ? wire.fg[OLED_ROLE_DANGER] : wire.fg[OLED_ROLE_ACCENT]);
    }
    /* Right to left: the control, then the value, then the label in what
       is left. */
    int right = W - 16;
    const int my = top + (h - font->h) / 2;
    switch (it->kind) {
    case TOUCH_ITEM_NAV:
        chevron(b, W - 18, top + 21, 22, +1, dim);
        right = W - 50;
        break;
    case TOUCH_ITEM_SWITCH:
        list_switch(b, W - 74, top + 16, it->on);
        right = W - 86;
        break;
    case TOUCH_ITEM_CHOICE:
        if (it->on) tick(b, W - 48, top + 26, wire.fg[OLED_ROLE_ACCENT]);
        right = W - 56;
        break;
    default:
        break;
    }
    /* The value, where the label still fits beside it: on a narrow panel
       the label wins ("Network" over "Mainnet"; the page itself says). */
    if (it->value[0]) {
        const int vw = text_w(it->value);
        if (!TOUCH_PANEL_SMALL || LIST_LABEL_X + text_w(it->label) <= right - vw - 16) {
            text(b, right - vw, my, it->value, dim, 0, W);
            right -= vw + 16;
        }
    }
    text(b, LIST_LABEL_X, my, it->label, ink, LIST_LABEL_X, right);
}

static void list_fn(const Band *b, const void *ctx)
{
    const ListCtx *c = ctx;
    const TouchList *l = c->l;
    const PanelFont *font = &UI_FONT;

    /* The rows, clipped under the header. */
    if (b->y0 + b->rows > TOUCH_LIST_HEADER_H) {
        int top = TOUCH_LIST_HEADER_H - c->scroll;
        for (int i = 0; i < l->n; i++) {
            list_row(b, c, i, top);
            top += touch_list_item_h(l, i);
        }
        const int max = touch_list_max_scroll(l);
        if (c->scrolling && max > 0) {
            const int track = H - TOUCH_LIST_HEADER_H;
            int bh = track * track / (track + max);
            if (bh < 30) bh = 30;
            int s = c->scroll < 0 ? 0 : (c->scroll > max ? max : c->scroll);
            fill(b, W - 7, TOUCH_LIST_HEADER_H + (track - bh) * s / max, 4, bh,
                 wire.fg[OLED_ROLE_ACCENT]);
        }
    }
    /* The header, over anything scrolled under it. */
    if (b->y0 < TOUCH_LIST_HEADER_H) {
        fill(b, 0, 0, W, TOUCH_LIST_HEADER_H, wire.bg);
        fill(b, 0, TOUCH_LIST_HEADER_H - 1, W, 1, lw.line);
        int tx = 16;
        if (!l->root) {
            if (c->pressed == TOUCH_LIST_HIT_BACK) {
                fill(b, 0, 0, TOUCH_LIST_BACK_W, TOUCH_LIST_HEADER_H - 1, lw.line);
            }
            chevron(b, 22, 14, 24, -1, wire.fg[OLED_ROLE_TEXT]);
            tx = TOUCH_LIST_BACK_W;
        }
        const int tr = l->lock ? W - TOUCH_LIST_LOCK_W : W - 8;
        text(b, tx, (TOUCH_LIST_HEADER_H - font->h) / 2, l->title, wire.fg[OLED_ROLE_ACCENT],
             tx, tr);
        if (l->lock) draw_padlock(b, W - 46, 9, 1, 0, 0);
    }
}

esp_err_t oled_st7796_draw_list(const TouchList *l, int scroll, int pressed, bool scrolling,
                                int y0, int y1)
{
    if (l == NULL) return ESP_ERR_INVALID_ARG;
    const ListCtx c = {l, scroll, pressed, scrolling};
    return draw_widget(list_fn, &c, y0, y1);
}

/* ---------------------------------------------------- the Scan screen */

/* The picture: the gray layer ui.c set (200 x 150) at 3/2, nearest
 * neighbour, a dark frame while there is none yet. */
/* How far the preview is turned (scan_keys_view_source()): kept from the
 * last view drawn, since a live frame redraws only the picture. */
static int scan_quarter;

static void scan_picture(const Band *b)
{
    const OledPanelGray g = oled_core_panel_gray();
    if (scan_quarter != 0 && g.px != NULL && g.w == SCAN_VIEW_SRC_W && g.h == SCAN_VIEW_SRC_H) {
        const int ya = b->y0 > SCAN_VIEW_Y ? b->y0 : SCAN_VIEW_Y;
        const int yb = b->y0 + b->rows < SCAN_VIEW_Y + SCAN_VIEW_H ? b->y0 + b->rows
                                                                   : SCAN_VIEW_Y + SCAN_VIEW_H;
        for (int y = ya; y < yb; y++) {
            uint16_t *row = b->px + (size_t)(y - b->y0) * W + SCAN_VIEW_X;
            for (int x = 0; x < SCAN_VIEW_W; x++) {
                int sx, sy;
                row[x] = scan_keys_view_source(scan_quarter, x, y - SCAN_VIEW_Y, SCAN_VIEW_W,
                                               SCAN_VIEW_H, g.w, g.h, &sx, &sy)
                             ? wire.gray[g.px[(size_t)sy * g.w + sx] >> 2]
                             : wire.bg;
            }
        }
        return;
    }
    const int ya = b->y0 > SCAN_VIEW_Y ? b->y0 : SCAN_VIEW_Y;
    const int yb = b->y0 + b->rows < SCAN_VIEW_Y + SCAN_VIEW_H ? b->y0 + b->rows
                                                               : SCAN_VIEW_Y + SCAN_VIEW_H;
    const bool have = g.px != NULL && g.w == SCAN_VIEW_SRC_W && g.h == SCAN_VIEW_SRC_H;
    for (int y = ya; y < yb; y++) {
        uint16_t *row = b->px + (size_t)(y - b->y0) * W + SCAN_VIEW_X;
        if (!have) {
            for (int x = 0; x < SCAN_VIEW_W; x++) row[x] = wire.gray[2];
            continue;
        }
        const uint8_t *src = g.px + (size_t)((y - SCAN_VIEW_Y) * SCAN_VIEW_SRC_H / SCAN_VIEW_H) * g.w;
        for (int x = 0; x < SCAN_VIEW_W; x++) row[x] = wire.gray[src[x * SCAN_VIEW_SRC_W / SCAN_VIEW_W] >> 2];
    }
}

/* Row `page` of the screen ui.c drew, in its own colour, clipped to the
 * text column. */
static void scan_line(const Band *b, int page, int y, oled_role_t fallback)
{
    char line[OLED_CHARS_PER_LINE + 2];
    int first = -1;
    const uint8_t *glyphs = oled_core_glyphs();
    row_text(glyphs, page, line, sizeof line, &first);
    if (page == 7 && first >= 0 && line[0] == 'X' && line[1] == ':') {
        /* ui.c's plain Scan screen (no camera): its status is on row 3 and
           row 7 is the BACK hint, which the BACK button already is. */
        page = 3;
        row_text(glyphs, page, line, sizeof line, &first);
    }
    if (first < 0) return;
    int role = oled_core_roles()[(size_t)page * OLED_WIDTH + first];
    if (role == OLED_ROLE_AUTO || role >= OLED_ROLE_COUNT) role = fallback;
    /* row_text() keeps the spaces the 21-column grid centred the line
       with; it is centred again here, so they go. */
    char *t = line;
    while (*t == ' ') t++;
    if ((int)strlen(t) > SCAN_TEXT_CHARS) t[SCAN_TEXT_CHARS] = '\0';
    const int x = SCAN_TEXT_X + (SCAN_TEXT_W - text_w(t)) / 2;
    text(b, x, y, t, wire.fg[role], SCAN_TEXT_X, SCAN_TEXT_X + SCAN_TEXT_W);
}

static void scan_text(const Band *b)
{
    /* Row 7: progress, the hint or what just happened. Row 6: zoom, fps
       and how many codes were seen and read. */
    scan_line(b, 7, SCAN_TEXT_Y0, OLED_ROLE_TEXT);
    scan_line(b, 6, SCAN_TEXT_Y0 + SCAN_TEXT_PITCH, OLED_ROLE_DIM);
}

static void scan_key(const Band *b, const OledScanView *v, int key)
{
    ScanKeysRect r;
    if (!scan_keys_rect(key, &r)) return;
    const bool pressed = v->pressed == key;
    char label[12];
    switch (key) {
    case SCAN_KEY_ZOOM:
        snprintf(label, sizeof label, "ZOOM %s", v->zoom ? v->zoom : "");
        draw_key(b, r.x, r.y, r.w, r.h, label, KEY_PLAIN, true, pressed);
        break;
    case SCAN_KEY_ROTATE:
        static const char *const turned[4] = {"ROTATE", "ROT 90", "ROT 180", "ROT 270"};
        draw_key(b, r.x, r.y, r.w, r.h, turned[v->quarter & 3], KEY_PLAIN, true, pressed);
        break;
    case SCAN_KEY_MIRROR:
        if (v->mirrored && !pressed) {
            /* Amber: a mirrored code is found but never read. */
            if (b->y0 >= r.y + r.h || b->y0 + b->rows <= r.y) break;
            fill(b, r.x, r.y, r.w, r.h, wire.bg);
            frame(b, r.x, r.y, r.w, r.h, 2, wire.fg[OLED_ROLE_WARN]);
            text_in(b, r.x, r.y, r.w, r.h, "MIRRORED", wire.fg[OLED_ROLE_WARN]);
        } else {
            draw_key(b, r.x, r.y, r.w, r.h, v->mirrored ? "MIRRORED" : "MIRROR", KEY_PLAIN,
                     true, pressed);
        }
        break;
    case SCAN_KEY_BACK:
        draw_key(b, r.x, r.y, r.w, r.h, "BACK", KEY_DANGER, true, pressed);
        break;
    default:
        break;
    }
}

static void scan_fn(const Band *b, const void *ctx)
{
    const OledScanView *v = ctx;
    scan_picture(b);
    scan_text(b);
    for (int k = 0; k < SCAN_KEYS_COUNT; k++) scan_key(b, v, k);
}

esp_err_t oled_st7796_draw_scan(const OledScanView *v)
{
    if (v == NULL) return ESP_ERR_INVALID_ARG;
    scan_quarter = v->quarter & 3;
    return draw_widget(scan_fn, v, 0, H);
}

/* fn over the rectangle [x, x + w) x [y0, y1) only: each band is rendered
 * full width, then its rows are packed to `w` pixels and sent as one
 * window. */
static esp_err_t draw_rect(WidgetFn fn, const void *ctx, int x, int w, int y0, int y1)
{
    if (!st7796_ready()) return ESP_ERR_INVALID_STATE;
    if (x < 0) { w += x; x = 0; }
    if (x + w > W) w = W - x;
    if (y0 < 0) y0 = 0;
    if (y1 > H) y1 = H;
    if (w <= 0 || y1 <= y0) return ESP_OK;
    for (int y = y0; y < y1; y += BAND_ROWS) {
        const int rows = (y1 - y < BAND_ROWS) ? y1 - y : BAND_ROWS;
        const Band b = {band, y, rows};
        fill(&b, x, y, w, rows, wire.bg);
        fn(&b, ctx);
        for (int r = 0; r < rows; r++) {
            memmove(band + (size_t)r * w, band + (size_t)r * W + x, (size_t)w * sizeof band[0]);
        }
        st7796_write_rect((uint16_t)x, (uint16_t)y, (uint16_t)w, (uint16_t)rows, band);
    }
    memset(band, 0, sizeof band);
    return ESP_OK;
}

static void scan_picture_fn(const Band *b, const void *ctx) { (void)ctx; scan_picture(b); }
static void scan_text_fn(const Band *b, const void *ctx)    { (void)ctx; scan_text(b); }

esp_err_t oled_st7796_draw_scan_live(void)
{
    esp_err_t e = draw_rect(scan_picture_fn, NULL, SCAN_VIEW_X, SCAN_VIEW_W, SCAN_VIEW_Y,
                            SCAN_VIEW_Y + SCAN_VIEW_H);
    if (e != ESP_OK) return e;
    e = draw_rect(scan_text_fn, NULL, SCAN_TEXT_X, SCAN_TEXT_W, SCAN_TEXT_Y0,
                  SCAN_TEXT_Y0 + 2 * SCAN_TEXT_PITCH);
    backlight_once();
    return e;
}

typedef struct { const OledScanView *v; int key; } ScanKeyCtx;

static void scan_key_fn(const Band *b, const void *ctx)
{
    const ScanKeyCtx *c = ctx;
    scan_key(b, c->v, c->key);
}

esp_err_t oled_st7796_draw_scan_key(const OledScanView *v, int key)
{
    ScanKeysRect r;
    if (v == NULL || !scan_keys_rect(key, &r)) return ESP_ERR_INVALID_ARG;
    scan_quarter = v->quarter & 3;
    const ScanKeyCtx c = {v, key};
    return draw_rect(scan_key_fn, &c, r.x, r.w, r.y, r.y + r.h);
}

esp_err_t oled_refresh(void) { return oled_flush(); }
esp_err_t oled_set_fast_refresh(bool fast) { (void)fast; return ESP_OK; }
esp_err_t oled_set_contrast(uint8_t level) { (void)level; return ESP_OK; }

esp_err_t oled_set_backlight_duty(uint16_t duty)
{
    if (duty < 1) duty = 1;
    if (duty > BL_DUTY_MAX) duty = BL_DUTY_MAX;
    st7796_backlight((uint16_t)((uint32_t)duty * 1000u / BL_DUTY_MAX));
    return ESP_OK;
}

esp_err_t oled_clear_panel_now(void)
{
    oled_clear();
    return oled_flush();
}

esp_err_t oled_draw_raw(const uint8_t *data, size_t len)
{
    (void)data; (void)len;
    return ESP_ERR_NOT_SUPPORTED;
}

bool oled_present(void) { return st7796_ready(); }

uint8_t oled_panel_rows(void) { return H > 255 ? 255 : H; }
