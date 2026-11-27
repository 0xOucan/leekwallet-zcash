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
 */
#include "oled-st7796.h"

#include <string.h>

#include "backlight-level.h"
#include "board.h"
#include "esp_err.h"
#include "esp_log.h"
#include "oled-core.h"
#include "oled.h"
#include "panel-color.h"
#include "st7796.h"
#include "touch-ui.h"

static const char *TAG = "st7796";

#define W ST7796_WIDTH
#define H ST7796_HEIGHT
#define BAND_ROWS 20

/* One band of 20 rows, 19.2 KB in internal RAM. The transfer blocks for
   now; a DMA version would render the next band while this one is sent. */
static uint16_t band[BAND_ROWS * W];

static PanelPalette wire;

static uint16_t to_wire(uint16_t c) { return (uint16_t)((c >> 8) | (c << 8)); }

static void build_wire_palette(void)
{
    const PanelPalette *p = panel_color_palette();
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

/* `s` in Spleen 16x32 with its cell's top-left at (x, y), only the pixels
 * inside columns [cx0, cx1). */
static void text(const Band *b, int x, int y, const char *s, uint16_t c, int cx0, int cx1)
{
    const PanelFont *font = &panel_font_spleen16x32;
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

static int text_w(const char *s) { return (int)strlen(s) * panel_font_spleen16x32.w; }

/* Centred in a box, clipped to it. */
static void text_in(const Band *b, int x, int y, int w, int h, const char *s, uint16_t c)
{
    text(b, x + (w - text_w(s)) / 2, y + (h - panel_font_spleen16x32.h) / 2, s, c, x, x + w);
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
 * s = 4 the lock screen's. */
static void draw_padlock(const Band *b, int x, int y, int s, int permille)
{
    if (b->y0 >= y + 32 * s || b->y0 + b->rows <= y) return;
    const uint16_t ink = wire.fg[OLED_ROLE_ACCENT];
    const int cx = x + 14 * s, cy = y + 9 * s;
    disc(b, cx, cy, 8 * s, 5 * s, ink);
    fill(b, cx - 8 * s, cy, 3 * s, 6 * s, ink);
    fill(b, cx + 5 * s + 1, cy, 3 * s, 6 * s, ink);
    const int bx = x, by = y + 14 * s, bw = 28 * s, bh = 18 * s, t = 2 * s;
    fill(b, bx, by, bw, bh, wire.bg);
    frame(b, bx, by, bw, bh, t, ink);
    const int fh = (bh - 2 * t) * permille / 1000;
    if (fh > 0) fill(b, bx + t, by + bh - t - fh, bw - 2 * t, fh, wire.fg[OLED_ROLE_GOOD]);
    fill(b, bx + 12 * s, by + 6 * s, 4 * s, 6 * s, permille >= 500 ? wire.bg : ink);   /* keyhole */
}

static void draw_lock(const Band *b, int permille)
{
    if (b->y0 >= LOCK_CLEAR_H) return;
    fill(b, LOCK_CLEAR_X, 0, W - LOCK_CLEAR_X, LOCK_CLEAR_H, wire.bg);
    draw_padlock(b, LOCK_X, LOCK_Y, 1, permille);
}

/* The lock screen on glass: under "Keep holding" (row 2), a big padlock
 * that fills as the hold goes on, in place of the knob's text bar, and the
 * screen's last line under it. */
#define BIGLOCK_Y0    122                      /* below row 2 */
#define BIGLOCK_S     4                        /* 112 x 128 px */
#define BIGLOCK_Y     (BIGLOCK_Y0 + 8)
#define BIGLOCK_NOTE  "Let go to cancel"

static void draw_lock_hold(const Band *b, int permille)
{
    if (b->y0 + b->rows <= BIGLOCK_Y0) return;
    fill(b, 0, BIGLOCK_Y0, W, H - BIGLOCK_Y0, wire.bg);
    draw_padlock(b, (W - 28 * BIGLOCK_S) / 2, BIGLOCK_Y, BIGLOCK_S, permille);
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
        const int tx = x + (w - text_w(label)) / 2, ty = y + (h - panel_font_spleen16x32.h) / 2;
        text(b, tx, ty, label, wire.select_fg, x, fx);
        text(b, tx, ty, label, wire.fg[OLED_ROLE_TEXT], fx, x + w);
        return;
    }
    fill(b, x, y, w, h, btn->primary ? wire.select_bg : wire.bg);
    frame(b, x, y, w, h, 1, btn->primary ? wire.select_bg : wire.rule);
    text_in(b, x, y, w, h, btn->label, btn->primary ? wire.select_fg : wire.fg[OLED_ROLE_TEXT]);
}

/* The scrollbar: a 4-px track on the right edge between the title and the
 * footer, the thumb visible/total of it at top/total. */
#define SCROLL_X  (W - 5)
#define SCROLL_W  4
#define SCROLL_Y0 44
#define SCROLL_Y1 276

static void draw_scroll(const Band *b, OledScroll sc)
{
    if (sc.visible <= 0 || sc.total <= sc.visible) return;
    const int len = SCROLL_Y1 - SCROLL_Y0;
    int thumb = len * sc.visible / sc.total;
    if (thumb < 24) thumb = 24;
    int top = sc.top < 0 ? 0 : sc.top > sc.total - sc.visible ? sc.total - sc.visible : sc.top;
    const int y = SCROLL_Y0 + (len - thumb) * top / (sc.total - sc.visible);
    fill(b, SCROLL_X, SCROLL_Y0, SCROLL_W, len, wire.gray[10]);
    fill(b, SCROLL_X, y, SCROLL_W, thumb, wire.fg[OLED_ROLE_ACCENT]);
}

/* -------------------------------------------------------------------- API */

esp_err_t oled_i2c_init(void) { return ESP_OK; }

esp_err_t oled_init(void)
{
    build_wire_palette();
    /* Spleen 16x32 in each 22-px column and 40-px row: 2-px strokes and
       ~20-px capitals, instead of the 5x7 at 4x5 (4-5 px strokes, 35 px). */
    panel_color_set_font(&panel_font_spleen16x32);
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
    char left[TOUCH_UI_LABEL_MAX + 1], right[TOUCH_UI_LABEL_MAX + 1];
    const bool footer = touch_ui_footer(&ts, left, right);
    const bool hold_ok = footer && touch_ui_hold_button(&ts);
    const Button btn[2] = {
        {BTN_GAP, W / 2 - BTN_GAP / 2, left, false, false},
        {W / 2 + BTN_GAP / 2, W - BTN_GAP, right, true, hold_ok},
    };
    /* The padlock while it is offered, and under the finger holding it
     * even once the lock screen has replaced the menu. */
    const int lock_hold = picture ? -1 : oled_core_lock_hold();
    const bool lock = !picture && lock_hold < 0 &&
                      (touch_ui_lock_icon(&ts) || hold_target == TOUCH_HOLD_LOCK);
    const OledScroll sc = picture ? (OledScroll){0} : oled_core_scroll();

    for (int y = y0; y < y1; y += BAND_ROWS) {
        const int rows = (y1 - y < BAND_ROWS) ? y1 - y : BAND_ROWS;
        panel_color_render(&f, &wire, W, H, y, rows, band);
        const Band b = {band, y, rows};
        if (footer && y + rows > FOOT_Y0) {
            fill(&b, 0, FOOT_Y0, W, H - FOOT_Y0, wire.bg);
            draw_button(&b, &btn[0], 0);
            draw_button(&b, &btn[1], hold_target == TOUCH_HOLD_OK ? hold_permille : 0);
        }
        if (lock) draw_lock(&b, hold_target == TOUCH_HOLD_LOCK ? hold_permille : 0);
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
        frame(b, x, y, w, h, 1, wire.gray[10]);
        text_in(b, x, y, w, h, label, wire.gray[22]);
        return;
    }
    uint16_t face, edge, ink;
    switch (style) {
    case KEY_PRIMARY:
        face = pressed ? wire.fg[OLED_ROLE_ACCENT] : wire.select_bg;
        edge = face;
        ink = pressed ? wire.bg : wire.select_fg;
        break;
    case KEY_DANGER:
        face = pressed ? wire.fg[OLED_ROLE_DANGER] : wire.bg;
        edge = wire.fg[OLED_ROLE_DANGER];
        ink = pressed ? wire.bg : wire.fg[OLED_ROLE_DANGER];
        break;
    default:
        face = pressed ? wire.select_bg : wire.gray[9];
        edge = pressed ? wire.select_bg : wire.gray[18];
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
    if (c->title) text(b, lx, 14, c->title, wire.fg[OLED_ROLE_ACCENT], lx, lx + lw);
    /* One dot per possible digit: filled for each typed, a ring for the rest.
     * All PIN_PAD_MAX_LEN are shown, so the field does not say how long the
     * PIN must be. */
    const int n = c->p->max_len ? c->p->max_len : PIN_PAD_MAX_LEN;
    for (int i = 0; i < n; i++) {
        const int cx = lx + 11 + i * 22, cy = 100;
        if (i < c->p->len) disc(b, cx, cy, 7, 0, wire.fg[OLED_ROLE_TEXT]);
        else disc(b, cx, cy, 7, 5, wire.gray[24]);
    }
    if (c->status) text(b, lx, 140, c->status, wire.fg[OLED_ROLE_DIM], lx, lx + lw);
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
    frame(b, ix, iy, iw, ih, 1, wire.rule);
    if (c->title) {
        /* One line if it fits, else two, split at the space that balances
         * them best ("Word 12 of 24" -> "Word 12" / "of 24"). */
        const int fit = (iw - 8) / panel_font_spleen16x32.w;
        const int n = (int)strlen(c->title);
        if (n <= fit) {
            text(b, ix + 4, iy + 6, c->title, wire.fg[OLED_ROLE_DIM], ix + 2, ix + iw - 2);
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
    text(b, ix + 4, iy + 62, shown, wire.fg[OLED_ROLE_TEXT], ix + 2, ix + iw - 2);
    for (int key = 0; key < SEED_KEYS_COUNT; key++) {
        SeedKeysRect r;
        if (!seed_keys_key_rect(key, &r)) continue;
        const bool on = seed_keys_key_enabled(c->k, key);
        if (key >= SEED_KEY_SUGG0) {
            if (!on) {
                frame(b, r.x, r.y, r.w, r.h, 1, wire.gray[6]);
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
            draw_key(b, r.x, r.y, r.w, r.h, "", KEY_PLAIN, on, down);
            if (b->y0 < r.y + r.h && b->y0 + b->rows > r.y)
                draw_backspace(b, r.x + r.w / 2, r.y + r.h / 2,
                               down ? wire.select_fg : wire.fg[OLED_ROLE_TEXT]);
            continue;
        }
        /* EXIT, and BACK (DEL with nothing typed: leaves the word), are red. */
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
        fill(b, r.x, r.y, r.w, r.h, lit ? wire.select_bg : wire.gray[6]);
        frame(b, r.x, r.y, r.w, r.h, 2, f->recheck[i] ? wire.fg[OLED_ROLE_WARN] : wire.gray[16]);
        char num[12];
        snprintf(num, sizeof num, "%2d", i + 1);
        const int ty = r.y + (r.h - panel_font_spleen16x32.h) / 2;
        text(b, r.x + 8, ty, num, lit ? wire.select_fg : wire.fg[OLED_ROLE_DIM], r.x, r.x + r.w);
        const char *w = seed_keys_word(f->words[i]);
        text(b, r.x + 8 + 3 * panel_font_spleen16x32.w, ty, w ? w : "?",
             lit ? wire.select_fg : wire.fg[OLED_ROLE_TEXT], r.x, r.x + r.w);
    }
    const int rows = seed_flow_review_rows(f);
    if (rows > SEED_FLOW_ROWS_SHOWN) {
        const int y0 = SEED_FLOW_CELL_Y0,
                  len = SEED_FLOW_ROWS_SHOWN * (SEED_FLOW_CELL_H + SEED_FLOW_CELL_GAPY) - SEED_FLOW_CELL_GAPY;
        const int thumb = len * SEED_FLOW_ROWS_SHOWN / rows;
        const int y = y0 + (len - thumb) * f->review_top / (rows - SEED_FLOW_ROWS_SHOWN);
        fill(b, SCROLL_X, y0, SCROLL_W, len, wire.gray[10]);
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
    const int tx = r.x + (r.w - text_w(label)) / 2, ty = r.y + (r.h - panel_font_spleen16x32.h) / 2;
    text(b, tx, ty, label, wire.select_fg, r.x, fx);
    text(b, tx, ty, label, wire.fg[OLED_ROLE_TEXT], fx, r.x + r.w);
}

esp_err_t oled_st7796_draw_seed_flow(const SeedFlow *f, int permille, int y0, int y1)
{
    const FlowCtx c = {f, permille};
    return draw_widget(flow_fn, &c, y0, y1);
}

/* ------------------------------------------------------------ the rest */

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
