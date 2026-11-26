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

static void draw_lock(const Band *b, int permille)
{
    if (b->y0 >= LOCK_CLEAR_H) return;
    fill(b, LOCK_CLEAR_X, 0, W - LOCK_CLEAR_X, LOCK_CLEAR_H, wire.bg);
    const uint16_t ink = wire.fg[OLED_ROLE_ACCENT];
    /* Shackle: a ring, its lower half hidden by the body drawn over it. */
    const int cx = LOCK_X + 14, cy = LOCK_Y + 9;
    disc(b, cx, cy, 8, 5, ink);
    fill(b, cx - 8, cy, 3, 6, ink);
    fill(b, cx + 6, cy, 3, 6, ink);
    /* Body, filling from the bottom while held. */
    const int bx = LOCK_X, by = LOCK_Y + 14, bw = 28, bh = 18;
    fill(b, bx, by, bw, bh, wire.bg);
    frame(b, bx, by, bw, bh, 2, ink);
    const int fh = (bh - 4) * permille / 1000;
    if (fh > 0) fill(b, bx + 2, by + bh - 2 - fh, bw - 4, fh, wire.fg[OLED_ROLE_GOOD]);
    fill(b, bx + 12, by + 6, 4, 6, permille >= 500 ? wire.bg : ink);   /* keyhole */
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
    const bool lock = !picture && (touch_ui_lock_icon(&ts) || hold_target == TOUCH_HOLD_LOCK);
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
        draw_scroll(&b, sc);
        st7796_write_rows((uint16_t)y, (uint16_t)rows, band);
    }
    backlight_once();
    return ESP_OK;
}

esp_err_t oled_flush(void) { return flush_rows(0, H); }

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
    if (c->title) text(b, ix + 4, iy + 6, c->title, wire.fg[OLED_ROLE_DIM], ix + 2, ix + iw - 2);
    char shown[SEED_KEYS_WORD_MAX + 2];
    strcpy(shown, c->k->prefix);
    if (c->k->len < SEED_KEYS_WORD_MAX) strcat(shown, "_");
    text(b, ix + 4, iy + 52, shown, wire.fg[OLED_ROLE_TEXT], ix + 2, ix + iw - 2);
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
        const KeyStyle st = key == SEED_KEY_CANCEL ? KEY_DANGER : KEY_PLAIN;
        draw_key(b, r.x, r.y, r.w, r.h, seed_keys_key_label(c->k, key), st, on, key == c->pressed);
    }
}

esp_err_t oled_st7796_draw_seed_keys(const SeedKeys *k, const char *title, int pressed,
                                     int y0, int y1)
{
    const SeedCtx c = {k, title, pressed};
    return draw_widget(seed_fn, &c, y0, y1);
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
