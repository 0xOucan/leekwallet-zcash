/*
 * camera.h on the RP2350 touch board: OV5640 (ov5640.c), PIO + DMA capture
 * (dvp-capture.c), quirc. See camera-rp2350.h for the integration note.
 *
 * Behaviour follows src/camera.c on the S3 colour kit, setting for setting:
 * QVGA Y8, the QR exposure profile (gain ceiling, shutter cap, banding at
 * 60 Hz, centre-weighted AEC, bias -4 + 3), the zoom windows of
 * camera-tune.h, the automatic exposure search (scan-autoexp.h), the
 * per-second "scan" line, the 200x150 grayscale viewfinder and the FRAME
 * dump and stream. What differs is what the hardware forces:
 *
 *   - No decode task (camera-rp2350.h, item 3): camera_next_qr() takes a
 *     finished frame if the DMA has one, re-arms the DMA for the next, and
 *     decodes in the caller. It returns at once when no frame is ready.
 *   - One preview buffer, not two: the renderer runs in the same task that
 *     shows it, so it can never be mid-render while the panel reads it.
 *   - The exposure search measures the located code's light on a 1-in-4
 *     point sample of the raw frame taken before quirc thresholds its image
 *     in place (the S3 measured on the driver's framebuffer, which survives
 *     the decode; here nothing raw does).
 *   - PWDN exists, so the sensor is powered down between scans.
 *
 * Nothing here ever holds key material: camera pixels, quirc's state, and
 * the decoded UR part text on its way to the caller. All of it is zeroed
 * and freed by camera_stop(), and nothing decoded reaches the panel.
 */
#include "camera-rp2350.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "camera-tune.h"
#include "dvp-capture.h"
#include "esp_log.h"
#include "ov5640.h"
#include "quirc.h"
#include "scan-timing.h"
#include "viewfinder.h"

#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "pico/time.h"

static const char *TAG = "camera";

#define FRAME_W  320
#define FRAME_H  240
#define FRAME_BYTES ((size_t)FRAME_W * FRAME_H)

/* The exposure search's raw sample: every 4th pixel of every 4th row. */
#define SUB_STEP 4
#define SUB_W    (FRAME_W / SUB_STEP)
#define SUB_H    (FRAME_H / SUB_STEP)

#ifndef LEEK_CAM_XCLK_HZ
/* 150 MHz / 8 = 18.75 MHz: the S3's tuning ran at 20 MHz, and the even
   divisor keeps the duty at 50%. -DLEEK_CAM_XCLK_HZ=25000000 (/6) for more
   frames a second. */
#  define LEEK_CAM_XCLK_HZ 20000000u
#endif
#ifndef LEEK_CAM_CAPTURE_BUFS
#  define LEEK_CAM_CAPTURE_BUFS 2
#endif
#ifndef LEEK_CAM_PWDN_ON_STOP
#  define LEEK_CAM_PWDN_ON_STOP 1
#endif
#ifndef LEEK_CAM_ORIENTATION
/* hmirror only: where codes decoded on the Waveshare board (camtest,
   2026-11-26). The S3's 2 (vflip) is a half turn from it, the same
   handedness, so it reads too; 0 and 3 are mirrored, and a mirrored image
   locates and never decodes. The Scan screen's ROTATE and MIRROR buttons
   (scan-keys.h) change it. */
#  define LEEK_CAM_ORIENTATION 1
#endif
/* A frame not complete in this long is a stalled sensor: re-arm. */
#define CAPTURE_TIMEOUT_US  (1000u * 1000u)

#ifndef CAMERA_PREVIEW_EVERY
#  define CAMERA_PREVIEW_EVERY   4
#endif
#ifndef CAMERA_GAIN_CEILING_X
#  define CAMERA_GAIN_CEILING_X  4
#endif
#ifndef CAMERA_MAINS_HZ
#  define CAMERA_MAINS_HZ  60
#endif
#ifndef CAMERA_SHUTTER_CAP_LINES
#  define CAMERA_SHUTTER_CAP_LINES  96
#endif
#define CAMERA_DRIVER_VTS  984
#ifndef CAMERA_AEC_CENTRE
#  define CAMERA_AEC_CENTRE  1
#endif
#ifndef CAMERA_AEC_BIAS_OFFSET
#  define CAMERA_AEC_BIAS_OFFSET  3
#endif
#ifndef CAMERA_AUTO_EXPOSURE
#  define CAMERA_AUTO_EXPOSURE  1
#endif
#ifndef BOARD_VIEWFINDER_ROTATE
#  define BOARD_VIEWFINDER_ROTATE 0
#endif
#ifndef CAMERA_ZOOM_START
/* 2x after power-up, as on the S3: laptop screens and tablets read best. */
#  define CAMERA_ZOOM_START 1
#endif

__attribute__((weak)) void camera_rp2350_bus_lock(void) { }
__attribute__((weak)) void camera_rp2350_bus_unlock(void) { }

/* ------------------------------------------------------------------ state */

static bool          running;
static volatile bool accept_any;
static bool          preview_true;
static uint8_t       orientation = LEEK_CAM_ORIENTATION;
static int8_t        exposure_bias = -4;
static uint8_t       zoom_level;
static uint8_t       zoom_wanted = CAMERA_ZOOM_START;
static bool          streaming;

static struct quirc *qr;
typedef struct {
    struct quirc_code code;
    struct quirc_data data;
} QrScratch;
static QrScratch    *scratch;
static uint8_t      *cap_buf;          /* NULL: DMA straight into quirc's image */
static uint8_t      *gray_buf;
static uint8_t      *sub_buf;
static bool          gray_fresh;
static ViewfinderStats gray_stats, gray_stats_pub;
static uint32_t      preview_tick;

static uint32_t stat_frames, stat_decodes, stat_located;
static CameraRp2350Info info;

static ScanTiming timing;
static uint64_t   timing_window_us;
static uint32_t   timing_window_frames;

static uint64_t now_us(void) { return time_us_64(); }

/* Heap in use, for the RAM figure: measured, not added up. */
static size_t heap_used(void)
{
    return (size_t)mallinfo().uordblks;
}

static void timing_add(scan_stage_t stage, uint64_t t0)
{
    const uint64_t dt = now_us() - t0;
    scan_timing_add(&timing, stage, (uint32_t)dt);
}

/* -------------------------------------------------------------- sensor io */

static bool sccb_set(uint16_t reg, uint16_t mask, uint16_t val)
{
    camera_rp2350_bus_lock();
    const bool ok = ov5640_set_reg(reg, mask, val);
    camera_rp2350_bus_unlock();
    return ok;
}

static void sensor_ae(int8_t bias)
{
    camera_rp2350_bus_lock();
    ov5640_set_ae_level(camera_tune_ae_level(bias, CAMERA_AEC_CENTRE != 0,
                                             CAMERA_AEC_BIAS_OFFSET));
    camera_rp2350_bus_unlock();
}

static bool apply_zoom(uint8_t level)
{
    const CameraZoom *z = camera_tune_zoom(level);
    camera_rp2350_bus_lock();
    const bool ok = ov5640_set_window(z);
    camera_rp2350_bus_unlock();
    ESP_LOGI(TAG, "zoom %s: window (%u,%u)-(%u,%u) VTS %u -> %s", z->label, z->sx, z->sy,
             z->ex, z->ey, z->ty, ok ? "ok" : "FAILED");
    return ok;
}

/* The S3's QR profile (camera.c, camera_start()), register for register. */
static void sensor_profile(void)
{
    sccb_set(0x3503, 0x03, 0x00);       /* AGC and AEC automatic */
    sensor_ae(exposure_bias);
    sccb_set(0x3A00, 0x04, 0x00);       /* night mode off */
    sccb_set(0x3A18, 0x3FF, camera_tune_gain_ceiling_reg(CAMERA_GAIN_CEILING_X));
    sccb_set(0x3C01, CAMERA_TUNE_BAND_3C01_MASK, camera_tune_band_3c01(CAMERA_MAINS_HZ));
    sccb_set(0x3C00, CAMERA_TUNE_BAND_3C00_MASK, camera_tune_band_3c00(CAMERA_MAINS_HZ));
    if (CAMERA_SHUTTER_CAP_LINES > 0) {
        const uint16_t cap = camera_tune_shutter_cap(CAMERA_SHUTTER_CAP_LINES, CAMERA_DRIVER_VTS);
        sccb_set(0x3A02, 0xFFFF, cap);
        sccb_set(0x3A14, 0x0FFF, cap);
    }
    if (CAMERA_AEC_CENTRE) {
        uint8_t w[8];
        camera_tune_aec_pack(CAMERA_TUNE_AEC_CENTRE, w);
        for (int i = 0; i < 8; i++) {
            sccb_set((uint16_t)(0x5688 + i), 0xFF, w[i]);
        }
    }
    sccb_set(0x5586, 0xFF, (2 + 4) << 3);       /* contrast +2 */
    /* sharpness +1 (set_sharpness(1)) */
    sccb_set(0x5308, 0x40, 0x00);
    sccb_set(0x5300, 0xFF, 0x10);
    sccb_set(0x5301, 0xFF, 0x10);
    sccb_set(0x5302, 0xFF, (1 + 3) * 8 + 1);
    sccb_set(0x5303, 0xFF, (1 + 3) * 8);
    sccb_set(0x5309, 0xFF, 0x10);
    sccb_set(0x530a, 0xFF, 0x10);
    sccb_set(0x530b, 0xFF, 0x04);
    sccb_set(0x530c, 0xFF, 0x06);
    /* denoise 1 */
    sccb_set(0x5308, 0x10, 0x10);
    sccb_set(0x5306, 0xFF, 0x00);
    /* BPC, WPC, raw gamma, lens correction on */
    sccb_set(0x5000, 0xA6, 0xA6);
    /* white balance off, manual gains at the defaults */
    sccb_set(0x5001, 0x01, 0x00);
    sccb_set(0x3406, 0xFF, 0x00);
}

/* -------------------------------------------------------- auto exposure */

#if CAMERA_AUTO_EXPOSURE
#include "scan-autoexp.h"

static AutoExp       autoexp;
static volatile bool autoexp_knob, autoexp_zoomed;
static char          autoexp_note[24];
static bool          autoexp_note_fresh;
static AutoExpLight  autoexp_seen;
static bool          autoexp_seen_fresh;

static unsigned mains_for(bool swap)
{
    if (!swap) {
        return CAMERA_MAINS_HZ;
    }
    return CAMERA_MAINS_HZ == 50 ? 60 : 50;
}

static unsigned autoexp_cap_lines(uint8_t mul, uint8_t div)
{
    unsigned vts = CAMERA_DRIVER_VTS;
    if (camera_tune_zoom(zoom_level)->ty < vts) {
        vts = camera_tune_zoom(zoom_level)->ty;
    }
    return camera_tune_shutter_cap(CAMERA_SHUTTER_CAP_LINES * mul / (div ? div : 1u), vts);
}

static void autoexp_apply(const AutoExpApply *ap)
{
    sensor_ae(ap->bias);
    if (CAMERA_SHUTTER_CAP_LINES > 0) {
        const uint16_t cap = (uint16_t)autoexp_cap_lines(ap->shutter_mul, ap->shutter_div);
        sccb_set(0x3A02, 0xFFFF, cap);
        sccb_set(0x3A14, 0x0FFF, cap);
    }
    const unsigned hz = mains_for(ap->mains_swap);
    sccb_set(0x3C01, CAMERA_TUNE_BAND_3C01_MASK, camera_tune_band_3c01(hz));
    sccb_set(0x3C00, CAMERA_TUNE_BAND_3C00_MASK, camera_tune_band_3c00(hz));
}

static void autoexp_note_set(autoexp_event_t ev, uint8_t index)
{
    char text[sizeof autoexp_note];
    autoexp_event_text(ev, index, text, sizeof text);
    if (text[0] == '\0') {
        return;
    }
    memcpy(autoexp_note, text, sizeof autoexp_note);
    autoexp_note_fresh = true;
}

static void autoexp_frame(void)
{
    const uint32_t now_ms = (uint32_t)(now_us() / 1000u);
    AutoExpApply ap;
    if (autoexp_knob) {
        autoexp_knob = false;
        const uint8_t was = autoexp.current;
        if (autoexp_user_override(&autoexp, exposure_bias) == AUTOEXP_EV_STOP) {
            ESP_LOGI(TAG, "auto-exposure: knob turned, off for this scan (was %+d)",
                     autoexp_step(was));
            if (was != 0) {
                autoexp_current(&autoexp, &ap);
                autoexp_apply(&ap);
            }
        }
        return;
    }
    if (autoexp_zoomed) {
        autoexp_zoomed = false;
        autoexp_disturbed(&autoexp, now_ms);
    }
    const autoexp_event_t ev = autoexp_tick(&autoexp, now_ms, stat_located, stat_decodes);
    if (ev == AUTOEXP_EV_NONE) {
        return;
    }
    autoexp_current(&autoexp, &ap);
    autoexp_apply(&ap);
    ESP_LOGI(TAG, "auto-exposure: %s %+d: bias %d, shutter %u lines, banding %u Hz"
                  " | before: s:%u r:%u (%u.%u%%)%s",
             ev == AUTOEXP_EV_TRY ? "try" : (ev == AUTOEXP_EV_KEEP ? "kept" : "back to"),
             autoexp_step(ap.index), (int)ap.bias,
             CAMERA_SHUTTER_CAP_LINES > 0 ? autoexp_cap_lines(ap.shutter_mul, ap.shutter_div) : 0u,
             mains_for(ap.mains_swap),
             (unsigned)autoexp.last_located, (unsigned)autoexp.last_decoded,
             (unsigned)(autoexp.last_score / 10), (unsigned)(autoexp.last_score % 10),
             ev != AUTOEXP_EV_TRY ? ""
                 : (autoexp_search_darker(&autoexp) ? ", darker list (code bright)"
                                                    : ", brighter list"));
    autoexp_note_set(ev, ap.index);
}

static void autoexp_log_suffix(char *out, size_t n)
{
    static const char *const PHASE[] = { "", " settling", " judging", " cooling",
                                         " done", " off" };
    AutoExpLight l = autoexp_seen;
    const bool code = autoexp_seen_fresh;
    if (!code) {
        autoexp_measure(sub_buf, SUB_W, SUB_H, 0, 0, SUB_W, SUB_H, &l);
    }
    autoexp_seen_fresh = false;
    int k = 0;
    out[0] = '\0';
    if (l.valid) {
        k = snprintf(out, n, " | luma %u sat %u%% %s", (unsigned)l.mean,
                     (unsigned)((l.sat_permille + 5u) / 10u), code ? "code" : "frame");
        if (k < 0 || (size_t)k >= n) {
            return;
        }
    }
    const autoexp_phase_t ph = autoexp_phase(&autoexp);
    if (autoexp.current == 0 && (ph == AUTOEXP_IDLE || ph == AUTOEXP_STOPPED)) {
        return;
    }
    snprintf(out + k, n - (size_t)k, " | ae %+d%s", autoexp_step(autoexp.current),
             (unsigned)ph < sizeof PHASE / sizeof PHASE[0] ? PHASE[ph] : "");
}

/* The located code's box, measured on the raw 1-in-4 sample. */
static void autoexp_code_light(const struct quirc_code *code)
{
    int x0 = code->corners[0].x, x1 = x0, y0 = code->corners[0].y, y1 = y0;
    for (int c = 1; c < 4; c++) {
        if (code->corners[c].x < x0) x0 = code->corners[c].x;
        if (code->corners[c].x > x1) x1 = code->corners[c].x;
        if (code->corners[c].y < y0) y0 = code->corners[c].y;
        if (code->corners[c].y > y1) y1 = code->corners[c].y;
    }
    int a, b, c, d;
    dvp_box_scale(x0, y0, x1 + 1, y1 + 1, SUB_STEP, SUB_W, SUB_H, &a, &c, &b, &d);
    AutoExpLight l;
    autoexp_measure(sub_buf, SUB_W, SUB_H, a, c, b, d, &l);
    if (l.valid) {
        autoexp_light(&autoexp, &l);
        autoexp_seen = l;
        autoexp_seen_fresh = true;
    }
}
#else
static void autoexp_log_suffix(char *out, size_t n)
{
    (void)n;
    out[0] = '\0';
}
#endif

/* ----------------------------------------------------------- frame dump */

#define STREAM_W          320
#define STREAM_H          240
#define STREAM_PERIOD_US  (400 * 1000)

static void emit_frame(const uint8_t *buf, unsigned w, unsigned x0, unsigned y0,
                       unsigned ow, unsigned oh, unsigned step)
{
    static const char B64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const size_t total = (size_t)ow * oh;
    printf("FRAME_BEGIN %u %u\n", ow, oh);
    const size_t CHUNK = 57;
#define PX(k) buf[((size_t)y0 + ((k) / ow) * step) * w + x0 + ((k) % ow) * step]
    for (size_t i = 0; i < total; i += CHUNK) {
        char line[80];
        size_t o = 0;
        for (size_t j = i; j < i + CHUNK && j < total; j += 3) {
            const uint32_t a = PX(j);
            const uint32_t b = (j + 1 < total) ? PX(j + 1) : 0;
            const uint32_t c = (j + 2 < total) ? PX(j + 2) : 0;
            const uint32_t v = (a << 16) | (b << 8) | c;
            line[o++] = B64[(v >> 18) & 0x3F];
            line[o++] = B64[(v >> 12) & 0x3F];
            line[o++] = (j + 1 < total) ? B64[(v >> 6) & 0x3F] : '=';
            line[o++] = (j + 2 < total) ? B64[v & 0x3F] : '=';
        }
        line[o] = '\0';
        printf("%s\n", line);
    }
#undef PX
    printf("FRAME_END\n");
}

/* -------------------------------------------------------- per-second log */

static void timing_log_maybe(void)
{
    const uint64_t t = now_us();
    if (timing_window_us == 0) {
        timing_window_us = t;
        timing_window_frames = stat_frames;
        return;
    }
    const uint64_t dt = t - timing_window_us;
    if (dt < 1000000u) {
        return;
    }
    char stages[128];
    scan_timing_format(&timing, stages, sizeof stages);
    scan_timing_reset(&timing);
    const uint32_t fps_x10 = (uint32_t)((uint64_t)(stat_frames - timing_window_frames) *
                                        10000000u / dt);
    unsigned lines = 0, gain_x10 = 0;
    camera_rp2350_bus_lock();
    ov5640_exposure(&lines, &gain_x10);
    camera_rp2350_bus_unlock();
    char ae[64];
    autoexp_log_suffix(ae, sizeof ae);
    ESP_LOGI(TAG, "scan %s %u.%u fps | %s ms | s:%u r:%u | exp %u lines gain %u.%ux | "
                  "vsync %u to %u%s",
             camera_tune_zoom(zoom_level)->label, (unsigned)(fps_x10 / 10),
             (unsigned)(fps_x10 % 10), stages, (unsigned)stat_located,
             (unsigned)stat_decodes, lines, gain_x10 / 10, gain_x10 % 10,
             (unsigned)dvp_vsync_count(), (unsigned)info.timeouts, ae);
    timing_window_us = t;
    timing_window_frames = stat_frames;
}

/* -------------------------------------------------------------- lifecycle */

static void free_buffers(void)
{
    if (qr != NULL) {
        int w = 0, h = 0;
        uint8_t *img = quirc_begin(qr, &w, &h);
        if (img != NULL) {
            memset(img, 0, (size_t)w * (size_t)h);
        }
        quirc_destroy(qr);
        qr = NULL;
    }
    if (cap_buf != NULL) {
        memset(cap_buf, 0, FRAME_BYTES);
        free(cap_buf);
        cap_buf = NULL;
    }
    if (gray_buf != NULL) {
        memset(gray_buf, 0, VIEWFINDER_GRAY_BYTES);
        free(gray_buf);
        gray_buf = NULL;
    }
    if (sub_buf != NULL) {
        memset(sub_buf, 0, (size_t)SUB_W * SUB_H);
        free(sub_buf);
        sub_buf = NULL;
    }
    if (scratch != NULL) {
        /* The last decoded payload lives here. */
        memset(scratch, 0, sizeof *scratch);
        free(scratch);
        scratch = NULL;
    }
    info.ram_bytes = 0;
}

static void sensor_power(bool on)
{
    gpio_init(PIN_CAM_PWDN);
    gpio_set_dir(PIN_CAM_PWDN, GPIO_OUT);
    gpio_put(PIN_CAM_PWDN, on ? 0 : 1);   /* PWDN is active high */
}

static uint8_t *capture_target(void)
{
    if (cap_buf != NULL) {
        return cap_buf;
    }
    int w = 0, h = 0;
    return quirc_begin(qr, &w, &h);
}

static void power_off(void)
{
    dvp_capture_deinit();
    dvp_xclk_stop();
    if (LEEK_CAM_PWDN_ON_STOP) {
        sensor_power(false);
    }
}

bool camera_start(void)
{
    viewfinder_set_rotation(BOARD_VIEWFINDER_ROTATE);
    if (running) {
        return true;
    }
    memset(&info, 0, sizeof info);

    sensor_power(true);
    sleep_ms(5);
    info.xclk_hz = dvp_xclk_start(LEEK_CAM_XCLK_HZ);
    info.pclk_hz = ov5640_pclk_hz(info.xclk_hz);
    sleep_ms(20);   /* the sensor's SCCB wants a running XCLK first */

    camera_rp2350_bus_lock();
    ov5640_bus_init();
    uint16_t id = 0;
    for (int i = 0; i < 3 && id != OV5640_PID; i++) {
        id = ov5640_read_id();
        if (id != OV5640_PID) {
            sleep_ms(10);
        }
    }
    info.sensor_id = id;
    bool ok = id == OV5640_PID && ov5640_init_y8(camera_tune_zoom(0), orientation);
    camera_rp2350_bus_unlock();
    if (!ok) {
        ESP_LOGE(TAG, "no OV5640: id 0x%04x (want 0x5640)", (unsigned)id);
        power_off();
        return false;
    }
    sensor_profile();

    zoom_level = 0;
    if (zoom_wanted > 0 && zoom_wanted < CAMERA_ZOOM_COUNT && apply_zoom(zoom_wanted)) {
        zoom_level = zoom_wanted;
    }

    const size_t heap_before = heap_used();
    qr = quirc_new();
    scratch = calloc(1, sizeof *scratch);
    gray_buf = calloc(1, VIEWFINDER_GRAY_BYTES);
    sub_buf = calloc(1, (size_t)SUB_W * SUB_H);
    if (qr == NULL || quirc_resize(qr, FRAME_W, FRAME_H) < 0 || scratch == NULL ||
        gray_buf == NULL || sub_buf == NULL) {
        ESP_LOGE(TAG, "no memory for quirc and the preview");
        free_buffers();
        power_off();
        return false;
    }
    cap_buf = LEEK_CAM_CAPTURE_BUFS > 1 ? malloc(FRAME_BYTES) : NULL;
    info.capture_bufs = cap_buf != NULL ? 2 : 1;
    info.ram_bytes = heap_used() - heap_before;

    if (!dvp_capture_init(FRAME_W, FRAME_H)) {
        ESP_LOGE(TAG, "no free PIO state machine or DMA channel");
        free_buffers();
        power_off();
        return false;
    }

    gray_fresh = false;
    preview_tick = 0;
    memset(&gray_stats, 0, sizeof gray_stats);
    stat_frames = stat_decodes = stat_located = 0;
#if CAMERA_AUTO_EXPOSURE
    autoexp_reset(&autoexp, (uint32_t)(now_us() / 1000u), exposure_bias);
    autoexp_seen_fresh = false;
    autoexp_knob = autoexp_zoomed = false;
    autoexp_note_fresh = false;
#endif
    scan_timing_reset(&timing);
    timing_window_us = 0;
    running = true;
    dvp_capture_arm(capture_target());
    ESP_LOGI(TAG, "camera up: sensor 0x%04x, %ux%u Y8, xclk %u Hz, pclk ~%u Hz, %u capture "
                  "buffer%s, %u B",
             (unsigned)id, FRAME_W, FRAME_H, (unsigned)info.xclk_hz, (unsigned)info.pclk_hz,
             (unsigned)info.capture_bufs, info.capture_bufs > 1 ? "s" : "",
             (unsigned)info.ram_bytes);
    return true;
}

void camera_stop(void)
{
    if (!running) {
        return;
    }
    running = false;
    streaming = false;
#if CAMERA_AUTO_EXPOSURE
    if (autoexp.current != 0) {
        ESP_LOGI(TAG, "auto-exposure: scan ended at %+d; the next starts at the user's",
                 autoexp_step(autoexp.current));
    }
#endif
    power_off();
    free_buffers();
    gray_fresh = false;
    gray_stats.primed = false;
}

/* ------------------------------------------------------------- the frame */

static bool process_frame(char *out, size_t out_size, size_t *out_len)
{
    uint32_t cap_us = 0;
    if (!dvp_capture_done(&cap_us)) {
        if (dvp_capture_age_us() > CAPTURE_TIMEOUT_US) {
            if (info.timeouts++ == 0) {
                ESP_LOGW(TAG, "no frame in %u ms (vsync %u): re-arming",
                         (unsigned)(CAPTURE_TIMEOUT_US / 1000u), (unsigned)dvp_vsync_count());
            }
            dvp_capture_arm(capture_target());
        }
        return false;
    }
    stat_frames++;
    info.capture_us = cap_us;
    scan_timing_add(&timing, SCAN_STAGE_WAIT, cap_us);

    int w = 0, h = 0;
    uint8_t *img = quirc_begin(qr, &w, &h);
    if (cap_buf != NULL) {
        const uint64_t t = now_us();
        memcpy(img, cap_buf, FRAME_BYTES);
        dvp_capture_arm(cap_buf);          /* the next frame, during the decode */
        info.copy_us = (uint32_t)(now_us() - t);
        timing_add(SCAN_STAGE_COPY, t);
    }

#ifdef LEEK_CAM_DIAG
    /* Bench diagnostic, off unless -DLEEK_CAM_DIAG=1: the sensor's colour bars for the first 10 s, then
       live; once a second, how often each data bit is set, and the byte
       range. A stuck or swapped data line shows as a bit at 0% or 100%. */
    {
        static uint64_t diag_t0, diag_last;
        static bool diag_bars_off;
        const uint64_t t = now_us();
        if (diag_t0 == 0) {
            diag_t0 = t;
            camera_rp2350_bus_lock();
            ov5640_write(0x503D, 0x80);
            camera_rp2350_bus_unlock();
            printf("LEEKCAM diag colour bars on\n");
            /* AXP2101 rails, read only: 0x80 DCDC on, 0x90/0x91 LDO on,
               0x92..0x9A LDO voltages (0.5 V + 0.1 V a step; DLDO 0x99/0x9A). */
            static const uint8_t AXP_REGS[] = {0x00, 0x80, 0x90, 0x91, 0x92, 0x93, 0x94,
                                               0x95, 0x96, 0x97, 0x98, 0x99, 0x9A};
            camera_rp2350_bus_lock();
            printf("LEEKCAM diag axp");
            for (size_t i = 0; i < sizeof AXP_REGS; i++) {
                uint8_t v = 0;
                const bool ok = i2c_write_blocking(i2c1, 0x34, &AXP_REGS[i], 1, true) == 1 &&
                                i2c_read_blocking(i2c1, 0x34, &v, 1, false) == 1;
                if (ok) printf(" %02x=%02x", AXP_REGS[i], v);
                else    printf(" %02x=??", AXP_REGS[i]);
            }
            printf("\n");
            camera_rp2350_bus_unlock();
        } else if (!diag_bars_off && t - diag_t0 > 10000000u) {
            diag_bars_off = true;
            camera_rp2350_bus_lock();
            ov5640_write(0x503D, 0x00);
            camera_rp2350_bus_unlock();
            printf("LEEKCAM diag colour bars off, live\n");
        }
        if (t - diag_last > 1000000u) {
            diag_last = t;
            uint32_t bit[8] = {0}, n = 0, sum = 0;
            uint8_t lo = 255, hi = 0;
            for (size_t i = 0; i < FRAME_BYTES; i += 7) {
                const uint8_t v = img[i];
                for (int b = 0; b < 8; b++) bit[b] += (v >> b) & 1u;
                if (v < lo) lo = v;
                if (v > hi) hi = v;
                sum += v;
                n++;
            }
            const uint8_t *r = img + (size_t)(FRAME_H / 2) * FRAME_W;
            printf("LEEKCAM diag %s mean=%u min=%u max=%u bits%%(d0..d7)=%u %u %u %u %u %u %u %u"
                   " row=%u,%u,%u,%u,%u,%u,%u,%u\n",
                   diag_bars_off ? "live" : "bars", (unsigned)(sum / n), lo, hi,
                   (unsigned)(bit[0] * 100 / n), (unsigned)(bit[1] * 100 / n),
                   (unsigned)(bit[2] * 100 / n), (unsigned)(bit[3] * 100 / n),
                   (unsigned)(bit[4] * 100 / n), (unsigned)(bit[5] * 100 / n),
                   (unsigned)(bit[6] * 100 / n), (unsigned)(bit[7] * 100 / n),
                   r[0], r[FRAME_W / 8], r[FRAME_W / 4], r[3 * FRAME_W / 8], r[FRAME_W / 2],
                   r[5 * FRAME_W / 8], r[3 * FRAME_W / 4], r[7 * FRAME_W / 8]);
        }
    }
#endif
    dvp_subsample(img, FRAME_W, FRAME_H, SUB_STEP, sub_buf);
    timing_log_maybe();

    if (streaming) {
        static uint64_t last_stream_us;
        const uint64_t t = now_us();
        if (t - last_stream_us > STREAM_PERIOD_US) {
            last_stream_us = t;
            emit_frame(img, FRAME_W, (FRAME_W - STREAM_W) / 2, (FRAME_H - STREAM_H) / 2,
                       STREAM_W, STREAM_H, 1);
        }
    }

    if (CAMERA_PREVIEW_EVERY > 0 && ++preview_tick % CAMERA_PREVIEW_EVERY == 0) {
        const uint64_t t = now_us();
        viewfinder_render_gray(img, FRAME_W, FRAME_H, gray_buf, &gray_stats, preview_true);
        gray_stats_pub = gray_stats;
        gray_fresh = true;
        info.preview_us = (uint32_t)(now_us() - t);
        timing_add(SCAN_STAGE_PREVIEW, t);
    }

    const uint64_t t_ident = now_us();
    quirc_end(qr);
    info.identify_us = (uint32_t)(now_us() - t_ident);
    timing_add(SCAN_STAGE_IDENTIFY, t_ident);

    bool got = false;
    const int n = quirc_count(qr);
    stat_located += (uint32_t)n;
    const uint64_t t_dec = now_us();
    for (int i = 0; i < n && !got; i++) {
        quirc_extract(qr, i, &scratch->code);
#if CAMERA_AUTO_EXPOSURE
        if (i == 0) {
            autoexp_code_light(&scratch->code);
        }
#endif
        if (quirc_decode(&scratch->code, &scratch->data) != QUIRC_SUCCESS) {
            continue;   /* blur, glare, a half-refreshed screen */
        }
        stat_decodes++;
        const size_t len = (size_t)scratch->data.payload_len;
        const uint8_t *p = scratch->data.payload;
        if (len + 1 > out_size) {
            continue;
        }
        /* Only UR goes up unless the Scan screen asked for any (camera.c). */
        if (!accept_any &&
            (len < 3 || (p[0] != 'u' && p[0] != 'U') || (p[1] != 'r' && p[1] != 'R') ||
             p[2] != ':')) {
            continue;
        }
        memcpy(out, p, len);
        out[len] = '\0';
        if (out_len != NULL) {
            *out_len = len;
        }
        got = true;
    }
    if (n > 0) {
        info.decode_us = (uint32_t)(now_us() - t_dec);
        timing_add(SCAN_STAGE_DECODE, t_dec);
    }
    /* Not in quirc's data any longer than the caller needs it in `out`. */
    memset(&scratch->data, 0, sizeof scratch->data);

    if (cap_buf == NULL) {
        dvp_capture_arm(img);   /* one buffer: quirc is done with its image */
    }
#if CAMERA_AUTO_EXPOSURE
    autoexp_frame();
#endif
    info.frames = stat_frames;
    return got;
}

bool camera_next_qr(char *out, size_t out_size, size_t *out_len)
{
    if (!running || out == NULL || out_size == 0) {
        return false;
    }
    return process_frame(out, out_size, out_len);
}

/* ------------------------------------------------------------- settings */

void camera_set_accept_any(bool on) { accept_any = on; }
void camera_set_preview_true_exposure(bool on) { preview_true = on; }
bool camera_preview_true_exposure(void) { return preview_true; }

void camera_set_orientation(uint8_t mode)
{
    orientation = (uint8_t)(mode & 0x03);
    if (running) {
        camera_rp2350_bus_lock();
        ov5640_set_orientation(orientation);
        camera_rp2350_bus_unlock();
    }
}

uint8_t camera_orientation(void) { return orientation; }
uint8_t camera_rp2350_default_orientation(void) { return LEEK_CAM_ORIENTATION; }

void camera_set_exposure_bias(int8_t level)
{
    exposure_bias = (int8_t)(level < -5 ? -5 : (level > 0 ? 0 : level));
    if (running) {
        sensor_ae(exposure_bias);
#if CAMERA_AUTO_EXPOSURE
        autoexp_knob = true;
#endif
    }
}

int8_t camera_exposure_bias(void) { return exposure_bias; }

bool camera_auto_exposure_note(char *out, size_t out_size)
{
#if CAMERA_AUTO_EXPOSURE
    if (out == NULL || out_size == 0 || !autoexp_note_fresh) {
        return false;
    }
    autoexp_note_fresh = false;
    snprintf(out, out_size, "%s", autoexp_note);
    return true;
#else
    (void)out;
    (void)out_size;
    return false;
#endif
}

bool camera_next_zoom(void)
{
    if (!running) {
        return false;
    }
    const uint8_t next = camera_tune_zoom_next(zoom_level);
#if CAMERA_AUTO_EXPOSURE
    autoexp_zoomed = true;
#endif
    if (apply_zoom(next)) {
        zoom_level = zoom_wanted = next;
        return true;
    }
    (void)apply_zoom(0);
    zoom_level = zoom_wanted = 0;
    return false;
}

uint8_t camera_zoom(void) { return zoom_level; }
const char *camera_zoom_label(void) { return camera_tune_zoom(zoom_level)->label; }
uint16_t camera_frame_width(void) { return FRAME_W; }

void camera_dump_frame(void)
{
    if (!running) {
        return;
    }
    /* A bench command: wait for one whole fresh frame, then print it. */
    uint8_t *dst = capture_target();
    dvp_capture_arm(dst);
    const uint64_t t0 = now_us();
    while (!dvp_capture_done(NULL)) {
        if (now_us() - t0 > CAPTURE_TIMEOUT_US) {
            dvp_capture_arm(dst);
            return;
        }
        sleep_ms(1);
    }
    emit_frame(dst, FRAME_W, 0, 0, FRAME_W, FRAME_H, 1);
    dvp_capture_arm(dst);
}

void camera_set_stream(bool on) { streaming = on && running; }
bool camera_streaming(void) { return streaming; }

const uint8_t *camera_preview_take(void) { return NULL; }

const uint8_t *camera_preview_gray_take(ViewfinderStats *stats)
{
    if (!gray_fresh || gray_buf == NULL) {
        return NULL;
    }
    gray_fresh = false;
    if (stats != NULL) {
        *stats = gray_stats_pub;
    }
    return gray_buf;
}

void camera_stats(uint32_t *frames, uint32_t *decodes, uint32_t *located)
{
    if (frames != NULL)  { *frames = stat_frames; }
    if (decodes != NULL) { *decodes = stat_decodes; }
    if (located != NULL) { *located = stat_located; }
}

void camera_note_draw_us(uint32_t us)
{
    if (running) {
        scan_timing_add(&timing, SCAN_STAGE_DRAW, us);
    }
}

void camera_rp2350_info(CameraRp2350Info *out)
{
    if (out == NULL) {
        return;
    }
    *out = info;
    out->frames = stat_frames;
    out->vsyncs = running ? dvp_vsync_count() : 0;
}
