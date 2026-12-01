/*
 * camera.h on the ESP32-P4 touch board: an OV5647 on 2-lane MIPI-CSI,
 * through Espressif's esp_video (V4L2: the CSI receiver, the ISP and the
 * sensor driver), on the shared I2C bus (p4t-i2c.h) as Waveshare's own demo
 * runs it. Modelled on ports/rp2350/drivers/camera-rp2350.c: no decode task,
 * camera_next_qr() takes the newest frame and decodes in the caller.
 *
 * The ISP is asked for RGB565 (as Waveshare's demo runs it) and, if it
 * refuses, 8-bit gray (V4L2 GREY).
 * Each frame is reduced to the 320x240 gray image the rest of the scan path
 * (quirc, the viewfinder, the Scan screen) works on, sampled from a 4:3
 * window of the sensor's frame:
 *   - zoom 1x is the widest 4:3 window, 2x its centre half, 3x a third;
 *   - mirror and flip (camera_set_orientation()) are the sampling order.
 * No sensor register is written by this file; exposure and white balance
 * are the ISP pipeline controller's (sdkconfig.p4).
 *
 * Nothing here ever holds key material: camera pixels, quirc's state and the
 * decoded UR part text on its way to the caller, all freed by camera_stop().
 */
#include "camera.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "board.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_video_device.h"
#include "esp_video_init.h"
#include "linux/videodev2.h"
#include "p4t-i2c.h"
#include "p4t-pins.h"
#include "quirc.h"
#include "viewfinder.h"

static const char *TAG = "camera";

#define FRAME_W  320
#define FRAME_H  240
#define FRAME_BYTES ((size_t)FRAME_W * FRAME_H)
#define CAP_BUFS 2
#define ZOOM_LEVELS 3

#ifndef BOARD_CAM_ORIENTATION
#  define BOARD_CAM_ORIENTATION 0
#endif

static const char *const ZOOM_LABEL[ZOOM_LEVELS] = {"1x", "2x", "3x"};

/* ------------------------------------------------------------------ state */

static bool          video_ready;      /* esp_video_init(), once per boot */
static int           fd = -1;
static uint8_t      *cap[CAP_BUFS];
static size_t        cap_len;
static uint32_t      src_w, src_h, src_fmt, src_stride;

static bool          running;
static volatile bool accept_any;
static bool          preview_true;
static uint8_t       orientation = BOARD_CAM_ORIENTATION;
static int8_t        exposure_bias = -4;
static uint8_t       zoom_level;
static bool          streaming;

static struct quirc *qr;
typedef struct {
    struct quirc_code code;
    struct quirc_data data;
} QrScratch;
static QrScratch    *scratch;
static uint8_t      *gray_buf;
static bool          gray_fresh;
static ViewfinderStats gray_stats, gray_stats_pub;

static uint32_t stat_frames, stat_decodes, stat_located;
static int64_t  log_window_us;
static uint32_t log_window_frames;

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
    if (gray_buf != NULL) {
        memset(gray_buf, 0, VIEWFINDER_GRAY_BYTES);
        free(gray_buf);
        gray_buf = NULL;
    }
    if (scratch != NULL) {
        memset(scratch, 0, sizeof *scratch);   /* the last decoded payload */
        free(scratch);
        scratch = NULL;
    }
}

static void video_close(void)
{
    if (fd >= 0) {
        int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        ioctl(fd, VIDIOC_STREAMOFF, &type);
        struct v4l2_requestbuffers req = {.count = 0, .type = type, .memory = V4L2_MEMORY_USERPTR};
        ioctl(fd, VIDIOC_REQBUFS, &req);
        close(fd);
        fd = -1;
    }
    for (int i = 0; i < CAP_BUFS; i++) {
        if (cap[i] != NULL) {
            heap_caps_free(cap[i]);
            cap[i] = NULL;
        }
    }
}

static bool video_init_once(void)
{
    if (video_ready) {
        return true;
    }
    if (!p4t_i2c_init()) {
        return false;
    }
    esp_video_init_csi_config_t csi = {
        .sccb_config = {
            .init_sccb = false,                /* the touch panel's bus */
            .i2c_handle = p4t_i2c_bus(),
            .freq = P4T_I2C_HZ,
        },
        .reset_pin = -1,
        .pwdn_pin = -1,
    };
    const esp_video_init_config_t cfg = {.csi = &csi};
    p4t_i2c_lock();
    const esp_err_t e = esp_video_init(&cfg);
    p4t_i2c_unlock();
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "esp_video_init: %s", esp_err_to_name(e));
        return false;
    }
    video_ready = true;
    return true;
}

static void fourcc(uint32_t f, char out[5])
{
    for (int i = 0; i < 4; i++) {
        const char c = (char)((f >> (8 * i)) & 0xff);
        out[i] = c >= 32 && c < 127 ? c : '?';
    }
    out[4] = '\0';
}

/* As Waveshare's demo does it: the device's own size, only the pixel
   format changed, and S_FMT skipped when it is already that format. */
static bool set_format(uint32_t pixfmt)
{
    struct v4l2_format f = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};
    if (ioctl(fd, VIDIOC_G_FMT, &f) != 0) {
        ESP_LOGE(TAG, "G_FMT: errno %d", errno);
        return false;
    }
    char have[5], want[5];
    fourcc(f.fmt.pix.pixelformat, have);
    fourcc(pixfmt, want);
    ESP_LOGI(TAG, "device format %s %ux%u; asking for %s", have,
             (unsigned)f.fmt.pix.width, (unsigned)f.fmt.pix.height, want);
    if (f.fmt.pix.pixelformat != pixfmt) {
        struct v4l2_format nf = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};
        nf.fmt.pix.width = f.fmt.pix.width;
        nf.fmt.pix.height = f.fmt.pix.height;
        nf.fmt.pix.pixelformat = pixfmt;
        if (ioctl(fd, VIDIOC_S_FMT, &nf) != 0) {
            ESP_LOGW(TAG, "S_FMT %s: errno %d", want, errno);
            return false;
        }
    }
    src_w = f.fmt.pix.width;
    src_h = f.fmt.pix.height;
    src_fmt = pixfmt;
    src_stride = src_w * (pixfmt == V4L2_PIX_FMT_GREY ? 1 : 2);
    return true;
}

static bool video_open(void)
{
    fd = open(ESP_VIDEO_MIPI_CSI_DEVICE_NAME, O_RDONLY);
    if (fd < 0) {
        ESP_LOGE(TAG, "open %s: errno %d", ESP_VIDEO_MIPI_CSI_DEVICE_NAME, errno);
        return false;
    }
    struct v4l2_capability capab = {0};
    if (ioctl(fd, VIDIOC_QUERYCAP, &capab) == 0) {
        ESP_LOGI(TAG, "video: driver %s, card %s", capab.driver, capab.card);
    }
    /* RGB565 first: what Waveshare's demo runs this sensor at. */
    if (!set_format(V4L2_PIX_FMT_RGB565) && !set_format(V4L2_PIX_FMT_GREY)) {
        ESP_LOGE(TAG, "the ISP takes neither RGB565 nor GREY");
        return false;
    }

    /* The P4's largest cache line (L2, 128 B), so a cache sync of a
       buffer never touches its neighbour. */
    const size_t align = 128;
    cap_len = ((size_t)src_stride * src_h + align - 1) / align * align;

    struct v4l2_requestbuffers req = {
        .count = CAP_BUFS, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_USERPTR};
    if (ioctl(fd, VIDIOC_REQBUFS, &req) != 0 || req.count != CAP_BUFS) {
        ESP_LOGE(TAG, "REQBUFS failed");
        return false;
    }
    for (int i = 0; i < CAP_BUFS; i++) {
        cap[i] = heap_caps_aligned_calloc(align, 1, cap_len, MALLOC_CAP_SPIRAM);
        if (cap[i] == NULL) {
            ESP_LOGE(TAG, "no PSRAM for %u-byte capture buffers", (unsigned)cap_len);
            return false;
        }
        struct v4l2_buffer b = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
                                .memory = V4L2_MEMORY_USERPTR,
                                .index = (uint32_t)i};
        if (ioctl(fd, VIDIOC_QUERYBUF, &b) != 0) {
            ESP_LOGE(TAG, "QUERYBUF failed");
            return false;
        }
        b.m.userptr = (unsigned long)cap[i];
        b.length = cap_len;
        if (ioctl(fd, VIDIOC_QBUF, &b) != 0) {
            ESP_LOGE(TAG, "QBUF failed");
            return false;
        }
    }
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(fd, VIDIOC_STREAMON, &type) != 0) {
        ESP_LOGE(TAG, "STREAMON failed");
        return false;
    }
    return true;
}

bool camera_start(void)
{
    if (running) {
        return true;
    }
    if (!video_init_once()) {
        return false;
    }
    qr = quirc_new();
    scratch = calloc(1, sizeof *scratch);
    gray_buf = calloc(1, VIEWFINDER_GRAY_BYTES);
    if (qr == NULL || quirc_resize(qr, FRAME_W, FRAME_H) < 0 || scratch == NULL ||
        gray_buf == NULL) {
        ESP_LOGE(TAG, "no memory for quirc and the preview");
        free_buffers();
        return false;
    }
    if (!video_open()) {
        video_close();
        free_buffers();
        return false;
    }
    gray_fresh = false;
    memset(&gray_stats, 0, sizeof gray_stats);
    stat_frames = stat_decodes = stat_located = 0;
    log_window_us = esp_timer_get_time();
    log_window_frames = 0;
    running = true;
    ESP_LOGI(TAG, "camera up: OV5647 %ux%u %s -> %ux%u gray, zoom %s", (unsigned)src_w,
             (unsigned)src_h, src_fmt == V4L2_PIX_FMT_GREY ? "GREY" : "RGB565", FRAME_W,
             FRAME_H, ZOOM_LABEL[zoom_level]);
    return true;
}

void camera_stop(void)
{
    if (!running) {
        return;
    }
    running = false;
    streaming = false;
    video_close();
    free_buffers();
    gray_fresh = false;
    gray_stats.primed = false;
}

/* ------------------------------------------------------------- the frame */

/* The sensor frame, reduced to FRAME_W x FRAME_H gray at the zoom and in
   the orientation asked for: nearest sample from a 4:3 window. */
static void reduce(const uint8_t *src, uint8_t *dst)
{
    uint32_t ww = src_w, wh = src_w * 3 / 4;
    if (wh > src_h) {
        wh = src_h;
        ww = src_h * 4 / 3;
    }
    ww /= (uint32_t)(zoom_level + 1);
    wh /= (uint32_t)(zoom_level + 1);
    const uint32_t x0 = (src_w - ww) / 2, y0 = (src_h - wh) / 2;
    const uint32_t sx = (ww << 16) / FRAME_W, sy = (wh << 16) / FRAME_H;
    const bool mirror = orientation & 1, flip = orientation & 2;

    for (int y = 0; y < FRAME_H; y++) {
        const int ty = flip ? FRAME_H - 1 - y : y;
        const uint32_t row = y0 + (((uint32_t)ty * sy) >> 16);
        const uint8_t *line = src + (size_t)row * src_stride;
        uint8_t *out = dst + (size_t)y * FRAME_W;
        uint32_t fx = (uint32_t)x0 << 16;
        if (src_fmt == V4L2_PIX_FMT_GREY) {
            for (int x = 0; x < FRAME_W; x++, fx += sx) {
                out[mirror ? FRAME_W - 1 - x : x] = line[fx >> 16];
            }
        } else {
            for (int x = 0; x < FRAME_W; x++, fx += sx) {
                const uint8_t *p = line + (fx >> 16) * 2;
                const uint16_t v = (uint16_t)(p[0] | (p[1] << 8));   /* little endian */
                const uint32_t r = (v >> 11) << 3, g = ((v >> 5) & 0x3f) << 2, b = (v & 0x1f) << 3;
                out[mirror ? FRAME_W - 1 - x : x] = (uint8_t)((r * 77 + g * 150 + b * 29) >> 8);
            }
        }
    }
}

static void log_maybe(void)
{
    const int64_t t = esp_timer_get_time();
    if (t - log_window_us < 1000000) {
        return;
    }
    const uint32_t n = stat_frames - log_window_frames;
    ESP_LOGI(TAG, "scan %s %u fps | located %u decoded %u | luma %u", ZOOM_LABEL[zoom_level],
             (unsigned)(n * 1000000ull / (uint64_t)(t - log_window_us)), (unsigned)stat_located,
             (unsigned)stat_decodes, (unsigned)gray_stats.mean);
    log_window_us = t;
    log_window_frames = stat_frames;
}

static bool process_frame(char *out, size_t out_size, size_t *out_len)
{
    struct v4l2_buffer b = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_USERPTR};
    if (ioctl(fd, VIDIOC_DQBUF, &b) != 0 || b.index >= CAP_BUFS) {
        return false;
    }
    stat_frames++;
    uint8_t *src = cap[b.index];
    /* Written by DMA: what the CPU cache holds of it is stale. */
    esp_cache_msync(src, cap_len, ESP_CACHE_MSYNC_FLAG_DIR_M2C);

    int w = 0, h = 0;
    uint8_t *img = quirc_begin(qr, &w, &h);
    reduce(src, img);
    b.m.userptr = (unsigned long)src;
    b.length = cap_len;
    ioctl(fd, VIDIOC_QBUF, &b);                /* the next frame, during the decode */

    if (streaming) {
        /* No serial frame stream on this board yet. */
    }
    viewfinder_render_gray(img, FRAME_W, FRAME_H, gray_buf, &gray_stats, preview_true);
    gray_stats_pub = gray_stats;
    gray_fresh = true;

    quirc_end(qr);
    bool got = false;
    const int n = quirc_count(qr);
    stat_located += (uint32_t)n;
    for (int i = 0; i < n && !got; i++) {
        quirc_extract(qr, i, &scratch->code);
        if (quirc_decode(&scratch->code, &scratch->data) != QUIRC_SUCCESS) {
            continue;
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
    memset(&scratch->data, 0, sizeof scratch->data);
    log_maybe();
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

void camera_set_orientation(uint8_t mode) { orientation = (uint8_t)(mode & 0x03); }
uint8_t camera_orientation(void) { return orientation; }

/* Exposure is the ISP's; the bias is kept for the UI's sake. */
void camera_set_exposure_bias(int8_t level)
{
    exposure_bias = (int8_t)(level < -5 ? -5 : (level > 0 ? 0 : level));
}
int8_t camera_exposure_bias(void) { return exposure_bias; }

bool camera_auto_exposure_note(char *out, size_t out_size)
{
    (void)out;
    (void)out_size;
    return false;
}

bool camera_next_zoom(void)
{
    if (!running) {
        return false;
    }
    zoom_level = (uint8_t)((zoom_level + 1) % ZOOM_LEVELS);
    ESP_LOGI(TAG, "zoom %s", ZOOM_LABEL[zoom_level]);
    return true;
}

uint8_t camera_zoom(void) { return zoom_level; }
const char *camera_zoom_label(void) { return ZOOM_LABEL[zoom_level]; }
uint16_t camera_frame_width(void) { return FRAME_W; }

void camera_dump_frame(void) { }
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

void camera_note_draw_us(uint32_t us) { (void)us; }
