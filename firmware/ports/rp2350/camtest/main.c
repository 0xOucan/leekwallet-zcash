/*
 * LeekWallet RP2350 camera test.
 *
 * The camera exactly as the wallet will drive it, through camera.h
 * (drivers/camera-rp2350.c): the OV5640 at QVGA Y8, PIO + DMA capture,
 * quirc, the 200x150 grayscale viewfinder drawn by panel-color's gray layer,
 * and the fountain-code UR assembly (ur-decoder.c) the Scan screen feeds.
 * No wallet, no keys, no flash writes, no PMIC writes.
 *
 * USB serial, every line starting LEEKCAM:
 *   LEEKCAM boot ...                       once, and the sensor line every 10 s
 *   LEEKCAM sensor id=0x5640 ...           the chip id, clocks, buffers, RAM
 *   LEEKCAM stat fps=.. sensor=.. ...      once a second
 *   LEEKCAM qr len=N type=ur:T part=n/m    a decoded code: length and kind,
 *                                          never the payload
 *   LEEKCAM ur ...                         assembly progress
 *   LEEKCAM UR complete <type> <bytes>     a whole UR assembled
 *
 * The panel: the viewfinder at the top, four rows of numbers under it. A tap
 * on the left half steps the mirror/flip bits (a mirrored image locates but
 * never decodes), on the right half the zoom (1x, 2x, 3x).
 */
#include <malloc.h>
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/stdio_usb.h"

#include "board.h"

#include "camera.h"
#include "camera-rp2350.h"
#include "memzero.h"
#include "oled.h"
#include "oled-core.h"
#include "oled-st7796.h"
#include "st7796.h"
#include "touch-ft6336.h"
#include "ur-decoder.h"
#include "viewfinder.h"

/* The Scan screen's assembly buffers (airgap.c). */
#define SCAN_FRAGMENTS_LEN 16384
#define SCAN_MIXED_LEN     (UR_DECODER_MIXED * 512)
#define QR_MAX             1100

extern char __end__, __HeapLimit, __bss_start__, __bss_end__, __data_start__, __data_end__;

static UrDecoder ur;
static uint8_t  *ur_frag, *ur_mixed;
static char      qr_text[QR_MAX];

static bool up;
static uint32_t ur_parts, ur_redundant, ur_rejected;

static size_t heap_total(void) { return (size_t)(&__HeapLimit - &__end__); }
static size_t heap_free(void)
{
    const struct mallinfo mi = mallinfo();
    return heap_total() - (size_t)mi.uordblks;
}

static void print_sensor(void)
{
    CameraRp2350Info in;
    camera_rp2350_info(&in);
    printf("LEEKCAM sensor id=0x%04x %s xclk=%lu pclk~%lu bufs=%u camera_ram=%u\n",
           (unsigned)in.sensor_id, in.sensor_id == 0x5640 ? "ok" : "FAIL",
           (unsigned long)in.xclk_hz, (unsigned long)in.pclk_hz, (unsigned)in.capture_bufs,
           (unsigned)in.ram_bytes);
}

static void print_ram(void)
{
    printf("LEEKCAM ram bss=%u data=%u heap_total=%u heap_free=%u ur_buffers=%u\n",
           (unsigned)(&__bss_end__ - &__bss_start__), (unsigned)(&__data_end__ - &__data_start__),
           (unsigned)heap_total(), (unsigned)heap_free(),
           (unsigned)(SCAN_FRAGMENTS_LEN + SCAN_MIXED_LEN + sizeof ur));
}

/* "ur:crypto-psbt/12-30/..." -> type and n/m, nothing else of the text. */
static void describe(const char *s, size_t len)
{
    if (len >= 3 && (s[0] == 'u' || s[0] == 'U') && (s[1] == 'r' || s[1] == 'R') && s[2] == ':') {
        char type[UR_TYPE_MAX + 1];
        size_t i = 3, k = 0;
        while (i < len && s[i] != '/' && k < UR_TYPE_MAX) {
            const char c = s[i++];
            type[k++] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
        }
        type[k] = '\0';
        unsigned n = 0, m = 0;
        if (i < len && s[i] == '/' && sscanf(s + i + 1, "%u-%u", &n, &m) == 2) {
            printf("LEEKCAM qr len=%u type=ur:%s part=%u/%u\n", (unsigned)len, type, n, m);
        } else {
            printf("LEEKCAM qr len=%u type=ur:%s single\n", (unsigned)len, type);
        }
        return;
    }
    /* A scheme is a kind ("zcash", "https"); anything else is just text. */
    size_t k = 0;
    while (k < len && k < 10 && ((s[k] >= 'a' && s[k] <= 'z') || (s[k] >= 'A' && s[k] <= 'Z'))) {
        k++;
    }
    if (k > 0 && k < len && s[k] == ':') {
        printf("LEEKCAM qr len=%u type=uri:%.*s\n", (unsigned)len, (int)k, s);
    } else {
        printf("LEEKCAM qr len=%u type=text\n", (unsigned)len);
    }
}

static void ur_restart(void)
{
    memzero(ur_frag, SCAN_FRAGMENTS_LEN);
    memzero(ur_mixed, SCAN_MIXED_LEN);
    ur_decoder_reset(&ur);
    ur_parts = ur_redundant = ur_rejected = 0;
}

static void handle(const char *s, size_t len)
{
    /* The same code every frame: one line a second for it, not five. */
    static size_t last_len;
    static char last_head[24];
    static uint64_t last_at;
    const uint64_t now = time_us_64();
    char head[24];
    snprintf(head, sizeof head, "%.*s", (int)(len < 23 ? len : 23), s);
    if (len != last_len || strcmp(head, last_head) != 0 || now - last_at > 1000000u) {
        describe(s, len);
        last_len = len;
        memcpy(last_head, head, sizeof head);
        last_at = now;
    }
    memzero(head, sizeof head);
    if (!(len >= 3 && (s[0] == 'u' || s[0] == 'U'))) {
        return;
    }
    const UrPartResult r = ur_decoder_receive(&ur, s, len);
    if (r == UR_PART_REJECTED) {
        if (ur_rejected++ % 20 == 0) {
            printf("LEEKCAM ur rejected (%s)\n", ur.why ? ur.why : "?");
        }
        if (ur.why && strcmp(ur.why, "another message") == 0 && ur_rejected >= 3) {
            printf("LEEKCAM ur sender switched messages, starting over\n");
            ur_restart();
            (void)ur_decoder_receive(&ur, s, len);
        }
        return;
    }
    ur_parts++;
    if (r == UR_PART_REDUNDANT) {
        ur_redundant++;
        return;
    }
    if (r == UR_PART_ACCEPTED) {
        printf("LEEKCAM ur progress %u/%u left=%u parts=%u redundant=%u\n",
               (unsigned)(ur.seq_len - ur_decoder_remaining(&ur)), (unsigned)ur.seq_len,
               (unsigned)ur_decoder_remaining(&ur), (unsigned)ur_parts, (unsigned)ur_redundant);
        return;
    }
    size_t mlen = 0;
    (void)ur_decoder_message(&ur, &mlen);
    printf("LEEKCAM UR complete %s %u (parts=%u redundant=%u seq=%u)\n", ur.type,
           (unsigned)mlen, (unsigned)ur_parts, (unsigned)ur_redundant, (unsigned)ur.seq_len);
    ur_restart();
}

/* Panel rows: the viewfinder on 0..149, the numbers on text rows 4..7
   (panel rows 160..319). */
#define VF_Y1    VIEWFINDER_GRAY_H
#define TEXT_Y0  160

static void put_row(uint8_t page, char *l)
{
    l[OLED_CHARS_PER_LINE] = '\0';   /* one row, never a wrap */
    oled_draw_string(page, 0, l);
}

static void draw_text(const CameraRp2350Info *in, uint32_t fps10, uint32_t draw_us)
{
    char l[48];   /* the panel clips at 21 columns */
    uint32_t frames = 0, read = 0, seen = 0;
    camera_stats(&frames, &read, &seen);
    oled_clear_page(4);
    oled_clear_page(5);
    oled_clear_page(6);
    oled_clear_page(7);
    if (!up) {
        snprintf(l, sizeof l, "No camera %04x", (unsigned)in->sensor_id);
        put_row(4, l);
    } else {
        snprintf(l, sizeof l, "%s %lu.%lufps s%lu r%lu", camera_zoom_label(),
                 (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10), (unsigned long)seen,
                 (unsigned long)read);
        put_row(4, l);
        snprintf(l, sizeof l, "id %ums dec %ums", (unsigned)(in->identify_us / 1000),
                 (unsigned)(in->decode_us / 1000));
        put_row(5, l);
        if (ur.started) {
            snprintf(l, sizeof l, "UR %u/%u parts %u",
                     (unsigned)(ur.seq_len - ur_decoder_remaining(&ur)), (unsigned)ur.seq_len,
                     (unsigned)ur_parts);
        } else {
            snprintf(l, sizeof l, "draw %ums or %u", (unsigned)(draw_us / 1000),
                     (unsigned)camera_orientation());
        }
        put_row(6, l);
    }
    snprintf(l, sizeof l, "Tap L flip  R zoom");
    put_row(7, l);
}

int main(void)
{
    stdio_init_all();
    /* Give the host a moment to open the port; the lines repeat anyway. */
    for (int i = 0; i < 30 && !stdio_usb_connected(); i++) {
        sleep_ms(100);
    }
    oled_init();
    const bool touch = touch_ft6336_init();
    oled_clear();
    oled_draw_string(4, 0, "Camera starting");
    oled_flush();
    printf("LEEKCAM boot touch=%s heap_total=%u heap_free=%u\n", touch ? "ok" : "MISSING",
           (unsigned)heap_total(), (unsigned)heap_free());

    ur_frag = calloc(1, SCAN_FRAGMENTS_LEN);
    ur_mixed = calloc(1, SCAN_MIXED_LEN);
    if (ur_frag == NULL || ur_mixed == NULL) {
        printf("LEEKCAM no memory for the UR buffers\n");
    }
    ur_decoder_init(&ur, ur_frag, SCAN_FRAGMENTS_LEN, ur_mixed, SCAN_MIXED_LEN);

    camera_set_accept_any(true);   /* report every code, not only ur: */
    const uint64_t t_start = time_us_64();
    up = camera_start();
    printf("LEEKCAM start %s in %u ms\n", up ? "ok" : "FAILED",
           (unsigned)((time_us_64() - t_start) / 1000));
    print_sensor();
    print_ram();

    oled_clear();
    CameraRp2350Info in;
    camera_rp2350_info(&in);
    draw_text(&in, 0, 0);
    oled_flush();

    uint64_t sec_at = time_us_64(), sensor_at = sec_at, retry_at = sec_at;
    uint32_t sec_frames = 0, sec_vsync = 0, draw_us = 0, draws = 0;
    bool was_down = false;
    int down_x = 0;
    for (;;) {
        size_t len = 0;
        for (int i = 0; i < 4 && camera_next_qr(qr_text, sizeof qr_text, &len); i++) {
            handle(qr_text, len);
            memzero(qr_text, sizeof qr_text);
        }

        ViewfinderStats st;
        const uint8_t *gray = camera_preview_gray_take(&st);
        if (gray != NULL) {
            const uint64_t t = time_us_64();
            oled_show_panel_gray(gray, (ST7796_WIDTH - VIEWFINDER_GRAY_W) / 2, 0,
                                 VIEWFINDER_GRAY_W, VIEWFINDER_GRAY_H);
            oled_st7796_flush_rows(0, VF_Y1);
            draw_us = (uint32_t)(time_us_64() - t);
            draws++;
            camera_note_draw_us(draw_us);
        }

        int x = 0, y = 0;
        const bool down = touch && touch_ft6336_read(&x, &y);
        if (down && !was_down) {
            down_x = x;
        }
        if (!down && was_down && up) {
            if (down_x < ST7796_WIDTH / 2) {
                camera_set_orientation((uint8_t)((camera_orientation() + 1) & 3));
                printf("LEEKCAM orientation %u (hmirror %u vflip %u)\n",
                       (unsigned)camera_orientation(), camera_orientation() & 1u,
                       (camera_orientation() >> 1) & 1u);
            } else {
                const bool ok = camera_next_zoom();
                printf("LEEKCAM zoom %s%s\n", camera_zoom_label(), ok ? "" : " (refused)");
            }
        }
        was_down = down;

        const uint64_t now = time_us_64();
        if (now - sec_at >= 1000000u) {
            camera_rp2350_info(&in);
            const uint64_t dt = now - sec_at;
            const uint32_t fps10 = (uint32_t)((uint64_t)(in.frames - sec_frames) * 10000000u / dt);
            const uint32_t sfps10 = (uint32_t)((uint64_t)(in.vsyncs - sec_vsync) * 10000000u / dt);
            uint32_t frames = 0, read = 0, seen = 0;
            camera_stats(&frames, &read, &seen);
            printf("LEEKCAM stat fps=%lu.%lu sensor=%lu.%lu capture_us=%lu copy_us=%lu "
                   "quirc_identify_us=%lu quirc_decode_us=%lu preview_us=%lu draw_us=%lu "
                   "located=%lu decoded=%lu timeouts=%lu heap_free=%u orient=%u zoom=%s\n",
                   (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10),
                   (unsigned long)(sfps10 / 10), (unsigned long)(sfps10 % 10),
                   (unsigned long)in.capture_us, (unsigned long)in.copy_us,
                   (unsigned long)in.identify_us, (unsigned long)in.decode_us,
                   (unsigned long)in.preview_us, (unsigned long)draw_us, (unsigned long)seen,
                   (unsigned long)read, (unsigned long)in.timeouts, (unsigned)heap_free(),
                   (unsigned)camera_orientation(), camera_zoom_label());
            draw_text(&in, fps10, draw_us);
            oled_st7796_flush_rows(TEXT_Y0, ST7796_HEIGHT);
            sec_at = now;
            sec_frames = in.frames;
            sec_vsync = in.vsyncs;
            (void)draws;
        }
        if (now - sensor_at >= 10000000u) {
            print_sensor();
            print_ram();
            sensor_at = now;
        }
        if (!up && now - retry_at >= 5000000u) {
            retry_at = now;
            up = camera_start();
            printf("LEEKCAM start %s (retry)\n", up ? "ok" : "FAILED");
            print_sensor();
        }
        if (!up) {
            sleep_ms(20);
        }
    }
}
