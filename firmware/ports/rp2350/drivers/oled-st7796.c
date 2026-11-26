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
 * One addition for touch: when row 7 is a hint line, it is drawn as the two
 * buttons touch-ui.c reacts to, labelled from the hint ("X:BACK ... OK:SEL"
 * gives BACK and SEL). The screens themselves are unchanged.
 */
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

/* ------------------------------------------------------- footer buttons */

#define FOOT_Y0     (H - H / OLED_PAGES)       /* 280: row 7 */
#define BTN_TOP     (FOOT_Y0 + 3)
#define BTN_BOTTOM  (H - 3)
#define BTN_GAP     12

typedef struct { int x0, x1; const char *label; bool primary; } Button;

static void draw_label_row(uint16_t *row, int y, const Button *b, uint16_t fg)
{
    /* The labels in the panel's own font, like the text above them. */
    const PanelFont *font = &panel_font_spleen16x32;
    const int len = (int)strlen(b->label);
    const int text_w = len * font->w;
    const int tx = b->x0 + ((b->x1 - b->x0) - text_w) / 2;
    const int ty = BTN_TOP + ((BTN_BOTTOM - BTN_TOP) - font->h) / 2;
    const int gy = y - ty;
    if (gy < 0 || gy >= font->h) return;
    for (int c = 0; c < len; c++) {
        const unsigned char *bits = panel_font_row(font, (unsigned char)b->label[c], gy);
        for (int gx = 0; gx < font->w; gx++) {
            if (!((bits[gx >> 3] >> (7 - (gx & 7))) & 1)) continue;
            const int x = tx + c * font->w + gx;
            if (x >= b->x0 && x < b->x1) row[x] = fg;
        }
    }
}

static void draw_footer_row(uint16_t *row, int y, const Button btn[2])
{
    for (int x = 0; x < W; x++) row[x] = wire.bg;
    if (y < BTN_TOP || y >= BTN_BOTTOM) return;
    const bool edge_y = (y == BTN_TOP || y == BTN_BOTTOM - 1);
    for (int i = 0; i < 2; i++) {
        const Button *b = &btn[i];
        if (!b->label[0]) continue;
        const uint16_t fill = b->primary ? wire.select_bg : wire.bg;
        const uint16_t edge = b->primary ? wire.select_bg : wire.rule;
        const uint16_t text = b->primary ? wire.select_fg : wire.fg[OLED_ROLE_TEXT];
        for (int x = b->x0; x < b->x1; x++) {
            const bool edge_x = (x == b->x0 || x == b->x1 - 1);
            row[x] = (edge_x || edge_y) ? edge : fill;
        }
        draw_label_row(row, y, b, text);
    }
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

esp_err_t oled_flush(void)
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

    const TouchScreen ts = {.glyphs = f.glyphs, .qr_shown = f.qr != NULL || f.picture != NULL,
                            .lock_key = BOARD_HAS_LOCK_KEY};
    char left[TOUCH_UI_LABEL_MAX + 1], right[TOUCH_UI_LABEL_MAX + 1];
    const bool footer = touch_ui_footer(&ts, left, right);
    const Button btn[2] = {
        {BTN_GAP, W / 2 - BTN_GAP / 2, left, false},
        {W / 2 + BTN_GAP / 2, W - BTN_GAP, right, true},
    };

    for (int y = 0; y < H; y += BAND_ROWS) {
        const int rows = (H - y < BAND_ROWS) ? H - y : BAND_ROWS;
        panel_color_render(&f, &wire, W, H, y, rows, band);
        if (footer) {
            for (int r = 0; r < rows; r++) {
                if (y + r >= FOOT_Y0) draw_footer_row(band + (size_t)r * W, y + r, btn);
            }
        }
        st7796_write_rows((uint16_t)y, (uint16_t)rows, band);
    }
    if (!backlight_on) {
        st7796_backlight(1000);
        backlight_on = true;
    }
    return ESP_OK;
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
