#include "display_ppa.h"
#include "screen.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "driver/ppa.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#define TAG "video_ppa"
enum {
    PANEL_BYTES = PANEL_W * PANEL_H * 2, PREVIEW_BYTES = DISPLAY_W * DISPLAY_H * 2,
    SIDE_BYTES = PANEL_W * BAR * 2, SOURCE_BYTES = VIDEO_YUV420
};
/* Non-square source samples have a 5:8 width/height ratio. The PPA
 * applies it as part of scaling. Only WIDE intentionally stretches. */
_Static_assert(VIDEO_W * 5 * 3 == VIDEO_H * 8 * 4 && DISPLAY_W * 3 == DISPLAY_H * 4,
               "source and portrait preview represent the same 4:3 area");
_Static_assert(PANEL_W == LANDSCAPE_H && LANDSCAPE_W * 3 == LANDSCAPE_H * 4,
               "4:3 landscape fills the short axis");
_Static_assert(SIDE_BYTES % 128 == 0 && PREVIEW_BYTES % 128 == 0 &&
               SOURCE_BYTES % 128 == 0, "PPA requires cache-line aligned windows");

/* After the startup probe only DMA2D and PPA write the three LCD pages.
 * LVGL and PPA share FB0 in portrait. Landscape uses all three pages;
 * never overwrite the one currently being scanned or the queued one. */
esp_lcd_panel_handle_t bench_lcd_panel;
static ppa_client_handle_t ppa, fill;
static uint8_t *src; /* packed 4:2:0 for the probe and signal-loss caption */
static uint16_t *fb[3], *preview;
static unsigned next_page = 1;
static uint16_t *dashboard;
static atomic_bool restoring;
static bool dirty_side[3], no_signal;
static video_layout_t layout;
static atomic_bool tile_busy, tile_in_view;
static SemaphoreHandle_t viewport;
static atomic_uint scans, pending_page;
typedef struct {
    uint64_t active_us;
    uint32_t updates, intervals, max_gap, gap50, last;
} timing_t;
static timing_t timing[3];
/* One entry per completed field on the output task. In contrast the
 * running decode statistic also includes failed acquisition windows. */
typedef struct {
    uint64_t total;
    uint32_t peak, over;
} duration_t;
enum { COST_DECODE, COST_SCALE, COST_SUM, COST_READY, COST_DURATIONS };
static struct {
    uint32_t count;
    duration_t cost[COST_DURATIONS];
} field_time[3];
static const char *const mode_name[] = {"PANEL", "FIT", "WIDE"};
static portMUX_TYPE stats_lock = portMUX_INITIALIZER_UNLOCKED;
static unsigned flip_scan;
static bool flip_pending;
static bool dma_pages;
static uint64_t decode_total, ppa_total, wait_total;
static uint32_t decode_count, decode_peak, ppa_count, ppa_peak;
static unsigned start_scan;
static int64_t begin_us;

static uint32_t us(void) { return (uint32_t)esp_timer_get_time(); }

/* The BSP uses DMA2D to submit LVGL tiles. Skip cache maintenance only
 * for the exclusively DMA-owned LCD pages, never for the CPU shadow. */
esp_err_t tab5_display_msync(void *addr, size_t bytes, int flags)
{
    const size_t chunk = 8192;
    uint8_t *p = addr;
    if (dma_pages && bytes <= PANEL_BYTES && !(flags & ESP_CACHE_MSYNC_FLAG_TYPE_INST)) {
        for (unsigned i = 0; i <= 2; ++i) {
            uintptr_t offset = (uintptr_t)p - (uintptr_t)fb[i];
            if (offset <= PANEL_BYTES - bytes) return ESP_OK;
        }
    }
    /* Let the 96 us PARLIO ISR run between aligned cache operations. */
    if (bytes > chunk && esp_ptr_external_ram(p) && !((uintptr_t)p & 127) &&
        !(bytes & 127) && !(flags & ESP_CACHE_MSYNC_FLAG_TYPE_INST)) {
        while (bytes > chunk) {
            esp_err_t err = esp_cache_msync(p, chunk, flags);
            if (err != ESP_OK) return err;
            p += chunk;
            bytes -= chunk;
        }
    }
    return esp_cache_msync(p, bytes, flags);
}

/* Count completed transfers, never taps, re-scans or caption redraws.
 * Reset the time anchor on layout change and loss of lock. */
static void IRAM_ATTR completed(video_layout_t mode)
{
    uint32_t now = (uint32_t)esp_timer_get_time();
    portENTER_CRITICAL_ISR(&stats_lock);
    timing_t *t = &timing[mode];
    if (t->last) {
        uint32_t gap = now - t->last;
        t->active_us += gap;
        ++t->intervals;
        if (gap > t->max_gap) t->max_gap = gap;
        if (gap > 50000) ++t->gap50;
    }
    t->last = now;
    ++t->updates;
    portEXIT_CRITICAL_ISR(&stats_lock);
}

/* The driver also calls this synchronously on page selection. Restore
 * and LVGL never overlap, and only LVGL can acknowledge a tile flush. */
static bool IRAM_ATTR color_done(esp_lcd_panel_handle_t panel,
                                 esp_lcd_dpi_panel_event_data_t *e, void *ctx)
{
    BaseType_t wake = pdFALSE;
    if (atomic_exchange(&restoring, false)) return false;
    if (atomic_load(&tile_busy)) {
        if (atomic_exchange(&tile_in_view, false))
            xSemaphoreGiveFromISR(viewport, &wake);
        lv_display_flush_ready(ctx);
        atomic_store(&tile_busy, false);
    }
    return wake == pdTRUE;
}

/* IDF 5.4.2 arms the next DMA list before on_refresh_done. A submitted
 * page is counted only at that boundary. Nothing is printed in the ISR. */
static bool IRAM_ATTR scan_done(esp_lcd_panel_handle_t panel,
                                esp_lcd_dpi_panel_event_data_t *e, void *ctx)
{
    atomic_fetch_add(&scans, 1);
    unsigned mode = atomic_exchange(&pending_page, VIEW_PANEL);
    if (mode != VIEW_PANEL) completed((video_layout_t)mode);
    return false;
}

static esp_err_t wait_restore(void)
{
    if (!atomic_load(&restoring)) return ESP_OK;
    uint32_t start = us();
    while (atomic_load(&restoring)) {
        if (us() - start > 100000) return ESP_ERR_TIMEOUT;
        vTaskDelay(1);
    }
    return ESP_OK;
}

/* A status label outside the live video rectangle can update while the
 * PPA runs. Only tiles overlapping video need to wait for that job. */
static void panel_flush(lv_display_t *display, const lv_area_t *a, uint8_t *data)
{
    if (layout != VIEW_PANEL) {
        lv_display_flush_ready(display);
        return;
    }
    if (wait_restore() != ESP_OK) {
        lv_display_flush_ready(display);
        ESP_LOGE(TAG, "UI restore timeout");
        return;
    }
    /* Keep only the UI in the shadow. The next fresh video frame fills
     * the viewport. No CPU page copies on a change of orientation. */
    unsigned width = a->x2 - a->x1 + 1;
    uint16_t *p = dashboard + a->y1 * PANEL_W + a->x1;
    for (int i = 0; i <= a->y2 - a->y1; ++i)
        memcpy(p + i * PANEL_W, data + i * width * 2, width * 2);
    bool overlaps = a->y2 >= PREVIEW_Y && a->y1 < PREVIEW_Y + DISPLAY_H &&
                    a->x2 >= PREVIEW_X && a->x1 < PREVIEW_X + DISPLAY_W;
    if (overlaps) xSemaphoreTake(viewport, portMAX_DELAY);
    atomic_store(&tile_in_view, overlaps);
    atomic_store(&tile_busy, true);
    esp_err_t err = esp_lcd_panel_draw_bitmap(bench_lcd_panel, a->x1, a->y1,
                                              a->x2+1, a->y2+1, data);
    if (err != ESP_OK) {
        atomic_store(&tile_busy, false);
        if (atomic_exchange(&tile_in_view, false)) xSemaphoreGive(viewport);
        lv_display_flush_ready(display);
        ESP_LOGE(TAG, "LVGL tile failed: %s", esp_err_to_name(err));
    }
}

static esp_err_t idle(void)
{
    uint32_t then = us();
    while (atomic_load(&restoring) || atomic_load(&tile_busy) ||
           (flip_pending && atomic_load(&scans) == flip_scan)) {
        if (us() - then > 60000) return ESP_ERR_TIMEOUT;
        vTaskDelay(1);
    }
    flip_pending = false;
    return ESP_OK;
}

static esp_err_t select_page(unsigned page, bool video)
{
    /* Slot selection is made by the driver's zero-copy framebuffer path.
     * If an interrupt races this call, wait one additional refresh before
     * reuse. Both producer and LCD interrupt are on the same core. */
    ESP_RETURN_ON_ERROR(esp_lcd_panel_draw_bitmap(bench_lcd_panel, 0, 0, PANEL_W, PANEL_H,
                                                 fb[page]), TAG, "switch page");
    if (video) atomic_store(&pending_page, layout);
    flip_scan = atomic_load(&scans);
    flip_pending = true;
    return ESP_OK;
}

esp_err_t display_set_layout(video_layout_t requested)
{
    if (requested == layout) return ESP_OK;
    ESP_RETURN_ON_ERROR(idle(), TAG, "DPI not idle");
    if (requested == VIEW_PANEL) {
        ESP_RETURN_ON_ERROR(select_page(0, false), TAG, "select UI");
        /* Reconstruct the UI by DMA while the next field is decoded.
         * The rendering task and the next LVGL tile both wait for it. */
        atomic_store(&restoring, true);
        esp_err_t err = esp_lcd_panel_draw_bitmap(bench_lcd_panel, 0, 0, PANEL_W, PANEL_H, dashboard);
        if (err != ESP_OK) atomic_store(&restoring, false);
        ESP_RETURN_ON_ERROR(err, TAG, "restore UI");
        next_page = 1;
    } else if (layout == VIEW_PANEL) {
        dirty_side[0] = true;
    }
    layout = requested;
    timing[layout].last = 0;
    no_signal = false;
    return ESP_OK;
}

/* Only the last, stopped frame needs a separate LVGL image. */
uint16_t *display_portrait_buffer(void) { return preview; }

/* Neutral chroma converts the Y8 field to grey RGB565 in the same PPA
 * pass as scaling and rotation. No CPU RGB staging surface. */
static esp_err_t scale(video_layout_t mode, uint16_t *target, const uint8_t *packed)
{
    bool panel = mode == VIEW_PANEL;
    bool direct = panel && target != preview;
    unsigned width = panel ? DISPLAY_W : mode == VIEW_WIDE ? PANEL_H : LANDSCAPE_W;
    ppa_srm_oper_config_t op = {
        .in = {.buffer = packed, .pic_w = VIDEO_W, .pic_h = VIDEO_H,
               .block_w = VIDEO_W, .block_h = VIDEO_H, .srm_cm = PPA_SRM_COLOR_MODE_YUV420,
               .yuv_range = PPA_COLOR_RANGE_FULL, .yuv_std = PPA_COLOR_CONV_STD_RGB_YUV_BT601},
        .out = {.buffer = target ? target : fb[0], .buffer_size = panel && !direct ? PREVIEW_BYTES : PANEL_BYTES,
                .pic_w = panel && !direct ? DISPLAY_W : PANEL_W, .pic_h = panel && !direct ? DISPLAY_H : PANEL_H,
                .block_offset_x = direct ? PREVIEW_X : 0,
                .block_offset_y = direct ? PREVIEW_Y : mode == VIEW_FIT ? BAR : 0,
                .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
        .rotation_angle = panel ? PPA_SRM_ROTATION_ANGLE_0 : PPA_SRM_ROTATION_ANGLE_270,
        .scale_x = (float)width / VIDEO_W,
        .scale_y = (float)(panel ? DISPLAY_H : LANDSCAPE_H) / VIDEO_H,
        .mode = PPA_TRANS_MODE_BLOCKING
    };
    return ppa_do_scale_rotate_mirror(ppa, &op);
}

static esp_err_t black_bars(unsigned i)
{
    /* No half-megabyte CPU memset while PARLIO owns its short ring. */
    ppa_fill_oper_config_t op = {
        .out = {.buffer = fb[i], .buffer_size = PANEL_BYTES, .pic_w = PANEL_W,
                .pic_h = PANEL_H, .fill_cm = PPA_FILL_COLOR_MODE_RGB565},
        .fill_block_w = PANEL_W, .fill_block_h = BAR,
        .mode = PPA_TRANS_MODE_BLOCKING
    };
    ESP_RETURN_ON_ERROR(ppa_do_fill(fill, &op), TAG, "left");
    op.out.block_offset_y = PANEL_H - BAR;
    ESP_RETURN_ON_ERROR(ppa_do_fill(fill, &op), TAG, "right");
    dirty_side[i] = false;
    return ESP_OK;
}

static void record_field(const video_timing_t *clock, uint32_t scale_us)
{
    /* SUM measures work on this field. READY also includes variations
     * in dispatch, waiting for the preceding page and changing layout. */
    uint32_t dt[COST_DURATIONS] = {
        [COST_DECODE] = clock->decode_us, [COST_SCALE] = scale_us,
        [COST_SUM] = clock->decode_us + scale_us, [COST_READY] = us() - clock->start_us
    };
    ++field_time[layout].count;
    for (unsigned i = 0; i < COST_DURATIONS; ++i) {
        duration_t *p = &field_time[layout].cost[i];
        p->total += dt[i];
        if (p->peak < dt[i]) p->peak = dt[i];
        if (dt[i] > 16000) ++p->over;
    }
}

esp_err_t display_render(const uint8_t *packed, uint16_t *portrait, const video_timing_t *clock)
{
    bool count = clock != NULL;
    uint32_t start = us();
    bool full = layout != VIEW_PANEL;
    if (layout == VIEW_FIT && dirty_side[next_page])
        ESP_RETURN_ON_ERROR(black_bars(next_page), TAG, "clear bars");
    bool direct = !full && !portrait;
    if (direct) ESP_RETURN_ON_ERROR(wait_restore(), TAG, "UI pending");
    if (direct && xSemaphoreTake(viewport, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    uint32_t then = us();
    esp_err_t err = scale(layout, full ? fb[next_page] : portrait, packed);
    if (direct) xSemaphoreGive(viewport);
    ESP_RETURN_ON_ERROR(err, TAG, "SRM");
    uint32_t scaled = us();
    if (full) {
        /* While PPA works on the spare page, the preceding flip can
         * complete. Wait only before queuing another page selection. */
        ESP_RETURN_ON_ERROR(idle(), TAG, "frame timeout");
        dirty_side[next_page] = layout == VIEW_WIDE;
        ESP_RETURN_ON_ERROR(select_page(next_page, count), TAG, "present");
        next_page = (next_page + 1) % 3;
    }
    no_signal = false;
    if (count && direct) completed(VIEW_PANEL);
    if (count) {
        uint32_t t = scaled - then;
        record_field(clock, t);
        portENTER_CRITICAL(&stats_lock);
        if (t > ppa_peak) ppa_peak = t;
        ppa_total += t;
        wait_total += (then - start) + (us() - scaled);
        ++ppa_count;
        portEXIT_CRITICAL(&stats_lock);
    }
    return ESP_OK;
}

/* No decoded image is retained on screen across a signal outage. This
 * offline caption occupies the entire same path, including PPA rotation. */
esp_err_t display_wait_signal(void)
{
    if (layout == VIEW_PANEL) {
        timing[VIEW_PANEL].last = 0;
        return ESP_OK;
    }
    if (no_signal) return ESP_OK;
    static const uint8_t glyphs[][7] = {
        {17,25,25,21,19,19,17}, {14,17,17,17,17,17,14}, {0},
        {15,16,16,14,1,1,30}, {17,17,10,4,4,4,4}, {17,25,25,21,19,19,17},
        {14,17,16,16,16,17,14}
    };
    for (unsigned i = 0; i < SOURCE_BYTES; i += 3) video_pair(src + i, 0, 0);
    enum { GLYPH_X = 4, GLYPH_Y = 2, LETTERS = sizeof(glyphs)/sizeof(glyphs[0]),
           LEFT = (VIDEO_W - (7*LETTERS - 2)*GLYPH_X)/2, TOP = (VIDEO_H - 7*GLYPH_Y)/2 };
    for (unsigned g = 0; g < LETTERS; ++g)
        for (unsigned y = 0; y < 7*GLYPH_Y; ++y)
            for (unsigned x = 0; x < 5*GLYPH_X; ++x)
                if (glyphs[g][y/GLYPH_Y] & (16 >> (x/GLYPH_X)))
                    src[video_y((TOP+y)*VIDEO_W + LEFT + g*7*GLYPH_X + x)] = 192;
    ESP_RETURN_ON_ERROR(display_render(src, NULL, NULL), TAG, "NO SYNC");
    timing[layout].last = 0;
    no_signal = true;
    return ESP_OK;
}

void display_counters_reset(void)
{
    decode_total = ppa_total = wait_total = 0;
    decode_count = decode_peak = ppa_count = ppa_peak = 0;
    memset(timing, 0, sizeof(timing));
    memset(field_time, 0, sizeof(field_time));
    start_scan = atomic_load(&scans);
    begin_us = esp_timer_get_time();
}

void display_profile_decode(uint32_t t)
{
    decode_total += t;
    ++decode_count;
    if (t > decode_peak) decode_peak = t;
}

void display_log(unsigned run, video_layout_t current)
{
    timing_t snapshot[3];
    portENTER_CRITICAL(&stats_lock);
    memcpy(snapshot, timing, sizeof(snapshot));
    uint32_t n = ppa_count, peak = ppa_peak;
    uint64_t total = ppa_total, waited = wait_total;
    portEXIT_CRITICAL(&stats_lock);
    const timing_t *panel = &snapshot[VIEW_PANEL], *fit = &snapshot[VIEW_FIT];
    const timing_t *wide = &snapshot[VIEW_WIDE];
    printf("TAB5_DRAW run=%u layout=%s us=%" PRId64 " scans=%u panel=%u flips=%u max_gap_us=%u "
           "gap50=%u panel_gap_us=%u panel_gap50=%u ppa=%u ppa_avg_us=%u ppa_max_us=%u "
           "decode_avg_us=%u decode_max_us=%u wait_us=%u\n",
           run, mode_name[current],
           esp_timer_get_time() - begin_us, (unsigned)(atomic_load(&scans) - start_scan),
           (unsigned)panel->updates, (unsigned)(fit->updates + wide->updates),
           (unsigned)(fit->max_gap > wide->max_gap ? fit->max_gap : wide->max_gap),
           (unsigned)(fit->gap50 + wide->gap50), (unsigned)panel->max_gap, (unsigned)panel->gap50,
           (unsigned)n, (unsigned)(n ? total / n : 0), (unsigned)peak,
           (unsigned)(decode_count ? decode_total / decode_count : 0), (unsigned)decode_peak,
           (unsigned)(n ? waited / n : 0));
}

/* Called after the last video job and page flip, including later STATUS
 * requests. Exclude startup, signal search and time spent switching views. */
uint32_t display_report_rates(unsigned run)
{
    uint64_t intervals = 0, active_us = 0;
    for (unsigned i = VIEW_PANEL; i <= VIEW_WIDE; ++i) {
        const timing_t *t = &timing[i];
        if (!t->updates) continue;
        uint32_t count = field_time[i].count;
        if (count) {
            static const char *const prefix[COST_DURATIONS] = {
                [COST_DECODE] = "", [COST_SCALE] = "ppa_", [COST_SUM] = "sum_", [COST_READY] = "ready_"
            };
            printf("TAB5_FIELD run=%u layout=%s n=%" PRIu32, run, mode_name[i], count);
            for (unsigned j = 0; j < COST_DURATIONS; ++j) {
                const duration_t *p = &field_time[i].cost[j];
                printf(" %savg_us=%" PRIu32 " %smax_us=%" PRIu32 " %sover16=%" PRIu32,
                       prefix[j], (uint32_t)(p->total / count), prefix[j], p->peak, prefix[j], p->over);
            }
            putchar('\n');
        }
        uint64_t dt = t->active_us;
        uint32_t fps100 = dt ? ((uint64_t)t->intervals * 100000000 + dt / 2) / dt : 0;
        printf("TAB5_RATE run=%u layout=%s updates=%" PRIu32 " intervals=%" PRIu32
               " active_us=%" PRIu64 " fps100=%" PRIu32 " max_gap_us=%" PRIu32 " gap50=%" PRIu32 "\n",
               run, mode_name[i], t->updates, t->intervals, dt, fps100, t->max_gap, t->gap50);
        active_us += dt;
        intervals += t->intervals;
    }
    return active_us ? (intervals * 10000000 + active_us / 2) / active_us : 0;
}

static esp_err_t check_image(video_layout_t mode, uint16_t *dst)
{
    static const uint8_t levels[4] = {24, 80, 160, 232};
    const unsigned w = mode == VIEW_PANEL ? DISPLAY_W : PANEL_W;
    const unsigned h = mode == VIEW_PANEL ? DISPLAY_H :
                       mode == VIEW_WIDE ? PANEL_H : LANDSCAPE_W;
    const unsigned top = mode == VIEW_FIT ? BAR : 0;
    const bool viewport_probe = mode == VIEW_PANEL && dst != preview;
    const unsigned stride = viewport_probe ? PANEL_W : w;
    for (unsigned y = 0; y < VIDEO_H; ++y)
        for (unsigned x = 0; x < VIDEO_W; x += 2) {
            uint8_t y8 = levels[2 * (y >= VIDEO_H/2) + (x >= VIDEO_W/2)];
            video_pair(src + (y * VIDEO_W + x) / 2 * 3, y8, y8);
        }
    /* Saturated bars test the order of both chroma lines in every layout. */
    for (unsigned i = 0; i < 2; ++i) {
        unsigned cx = (i ? 3 : 1) * VIDEO_W / 4, cy = (i ? 3 : 1) * VIDEO_H / 4;
        for (unsigned y = cy - 8; y < cy + 8; ++y)
            for (unsigned x = cx - 8; x < cx + 8; x += 2) {
                uint8_t *p = src + (y * VIDEO_W + x) / 2 * 3;
                p[0] = i ? ((y & 1) ? 107 : 255) : ((y & 1) ? 255 : 85);
                p[1] = p[2] = i ? 29 : 76;
            }
    }
    /* Equal greys in each quadrant cannot detect reversed Y samples.
     * Exercise the leftmost dark pixel of both chroma line parities. */
    if (mode == VIEW_PANEL) {
        for (unsigned y = 0; y < 4; ++y) {
            uint8_t *p = src + y * VIDEO_W * 3 / 2;
            video_pair(p, 24, 232);
            video_pair(p + 3, 232, 232);
        }
    }
    ESP_RETURN_ON_ERROR(scale(mode, dst, src), TAG, "probe");
    ESP_RETURN_ON_ERROR(esp_cache_msync(dst, dst == preview ? PREVIEW_BYTES : PANEL_BYTES,
                                      ESP_CACHE_MSYNC_FLAG_DIR_M2C), TAG, "probe cache");
    if (viewport_probe) dst += PREVIEW_Y * PANEL_W + PREVIEW_X;
    if (mode == VIEW_PANEL) {
        /* Check the centre of the three bright input samples. A fixed
         * output coordinate would move outside the patch at 1.25x. */
        unsigned centre = (2 * w + VIDEO_W/2) / VIDEO_W;
        for (unsigned y = 0; y < 4; y += 2) {
            unsigned dark = (dst[y*stride] >> 5) & 63, bright = (dst[y*stride+centre] >> 5) & 63;
            if (dark >= 24 || bright <= 40) {
                ESP_LOGE(TAG, "packed pair y=%u dark=%u bright=%u", y, dark, bright);
                return ESP_ERR_INVALID_RESPONSE;
            }
        }
    }
    if (top && (dst[0] || dst[top*w-1] || dst[(top+h)*w] || dst[PANEL_W*PANEL_H-1]))
        return ESP_ERR_INVALID_RESPONSE;
    for (unsigned i = 0; i < 2; ++i) {
        unsigned x = ((mode == VIEW_PANEL) == (i == 0)) ? w/4 : 3*w/4;
        unsigned y = top + (i ? 3*h/4 : h/4);
        unsigned color = dst[y*stride+x];
        int red = (color >> 11) * 8, green = ((color >> 5) & 63) * 4, blue = (color & 31) * 8;
        if (green > 30 || (i ? blue : red) < 225 || (i ? red : blue) > 30) {
            ESP_LOGE(TAG, "mode=%d patch=%u rgb565=%04x", mode, i, color);
            return ESP_ERR_INVALID_RESPONSE;
        }
    }
    static const unsigned rotated[] = {2, 0, 3, 1};
    for (unsigned i = 0; i < 4; ++i) {
        unsigned c = dst[(top + ((i & 2) ? h-10 : 10))*stride + ((i & 1) ? w-10 : 10)];
        int want = levels[mode == VIEW_PANEL ? i : rotated[i]];
        int r = (c >> 11) * 8, g = ((c >> 5) & 63) * 4, b = (c & 31) * 8;
        if (abs(r-want) > 10 || abs(g-want) > 10 || abs(b-want) > 10) {
            ESP_LOGE(TAG, "mode=%d corner=%u rgb565=%04x expected=%d", mode, i, c, want);
            return ESP_ERR_INVALID_RESPONSE;
        }
    }
    return ESP_OK;
}

esp_err_t display_ppa_init(lv_display_t *display)
{
    ESP_RETURN_ON_FALSE(bench_lcd_panel && lv_display_get_horizontal_resolution(display) == PANEL_W &&
                        lv_display_get_vertical_resolution(display) == PANEL_H &&
                        lv_display_get_color_format(display) == LV_COLOR_FORMAT_RGB565,
                        ESP_ERR_INVALID_STATE, TAG, "need 720x1280 RGB565");
    ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_get_frame_buffer(bench_lcd_panel, 3,
                        (void **)&fb[0], (void **)&fb[1], (void **)&fb[2]), TAG, "FB");
    int caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    src = heap_caps_aligned_alloc(128, SOURCE_BYTES, caps);
    preview = heap_caps_aligned_alloc(128, PREVIEW_BYTES, caps);
    dashboard = heap_caps_aligned_alloc(128, PANEL_BYTES, caps);
    viewport = xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(src && preview && dashboard && viewport, ESP_ERR_NO_MEM, TAG, "display buffers");
    xSemaphoreGive(viewport);
    memset(dashboard, 0, PANEL_BYTES);

    ppa_client_config_t config = {
        .oper_type = PPA_OPERATION_SRM, .max_pending_trans_num = 1,
        .data_burst_length = PPA_DATA_BURST_LENGTH_128
    };
    ESP_RETURN_ON_ERROR(ppa_register_client(&config, &ppa), TAG, "SRM client");
    config.oper_type = PPA_OPERATION_FILL;
    ESP_RETURN_ON_ERROR(ppa_register_client(&config, &fill), TAG, "fill client");
    ESP_RETURN_ON_ERROR(check_image(VIEW_PANEL, preview), TAG, "preview");
    ESP_RETURN_ON_ERROR(check_image(VIEW_PANEL, fb[2]), TAG, "live viewport");
    ESP_RETURN_ON_ERROR(check_image(VIEW_FIT, fb[1]), TAG, "4:3");
    ESP_RETURN_ON_ERROR(check_image(VIEW_WIDE, fb[2]), TAG, "wide");
    ESP_RETURN_ON_ERROR(black_bars(2), TAG, "clear after wide");
    ESP_RETURN_ON_ERROR(check_image(VIEW_FIT, fb[2]), TAG, "wide to 4:3");
    for (unsigned i = 0; i <= 2; ++i) {
        ESP_RETURN_ON_ERROR(tab5_display_msync(fb[i], PANEL_BYTES, ESP_CACHE_MSYNC_FLAG_DIR_C2M |
                            ESP_CACHE_MSYNC_FLAG_INVALIDATE), TAG, "release video pages");
    }
    dma_pages = true;
    esp_lcd_dpi_panel_event_callbacks_t cbs = {
        .on_color_trans_done = color_done, .on_refresh_done = scan_done
    };
    ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_register_event_callbacks(bench_lcd_panel, &cbs,
                        display), TAG, "DPI events");
    lv_display_set_flush_cb(display, panel_flush);
    lv_timer_set_period(lv_display_get_refr_timer(display), 10);
    ESP_LOGI(TAG, "PPA probe PASS source=512x240 panel=640x480 fit=960x720 wide=1280x720 clockwise=90 packed=UYY/VYY red+blue");
    return ESP_OK;
}
