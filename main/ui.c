#include "ui.h"
#include "screen.h"
#include "display_ppa.h"
#include "touch_guard.h"

#include <stdatomic.h>
#include "bsp/m5stack_tab5.h"
#include "esp_heap_caps.h"
#include "esp_lvgl_port.h"

static atomic_int tap;
static bool ready;
static video_layout_t layout;

static void tapped(int key)
{
    /* The LVGL task is the only producer. A second touch must not
     * replace a pending STOP while a USB operation is in progress. */
    if (atomic_load(&tap) != 'X') atomic_store(&tap, key);
}
int ui_input(void) { return atomic_exchange(&tap, 0); }

static lv_indev_read_cb_t read_panel;

static void read_touch(lv_indev_t *dev, lv_indev_data_t *data)
{
    static touch_guard_t guard;
    read_panel(dev, data);
    touch_result_t valid = touch_sample(&guard, lv_tick_get(),
                                        data->state == LV_INDEV_STATE_PRESSED,
                                        data->point.x, data->point.y, PANEL_W, PANEL_H);
    if (valid == TOUCH_CANCEL) lv_indev_reset(dev, NULL);
    if (valid != TOUCH_DOWN) data->state = LV_INDEV_STATE_RELEASED;
}

esp_err_t ui_init(void)
{
    bsp_display_cfg_t cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        /* Partial refresh only. Leave internal DMA RAM for PARLIO and CDC. */
        .buffer_size = BSP_LCD_H_RES * 20, .double_buffer = false,
        .flags = {.buff_dma = true, .buff_spiram = false, .sw_rotate = false}
    };
    cfg.lvgl_port_cfg.task_affinity = 0;
    lv_display_t *display = bsp_display_start_with_config(&cfg);
    if (!display || !bsp_display_lock(1000)) return ESP_FAIL;
    /* The channel editor is only built while idle. Keep all LVGL pools
     * in PSRAM so opening it cannot consume the PARLIO staging buffers. */
    uint8_t *mem = heap_caps_malloc(5 * 65536, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    for (unsigned i = 0; i < 5; ++i) {
        if (!mem || !lv_mem_add_pool(mem + i*65536, 65536)) {
            bsp_display_unlock();
            return ESP_ERR_NO_MEM;
        }
    }
    esp_err_t ppa = display_ppa_init(display);
    if (ppa != ESP_OK) {
        bsp_display_unlock();
        return ppa;
    }
    lv_indev_t *input = bsp_display_get_input_dev();
    if (!input || !(read_panel = lv_indev_get_read_cb(input))) {
        bsp_display_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    lv_indev_set_read_cb(input, read_touch);
    lv_timer_set_period(lv_indev_get_read_timer(input), 16);
    screen_build(tapped);
    ready = true;
    bsp_display_unlock();
    return bsp_display_brightness_set(18);
}

esp_err_t ui_show_frame(const uint8_t *packed, const video_timing_t *timing)
{
    if (!ready) return ESP_ERR_INVALID_STATE;
    /* During live video PPA owns the viewport, including portrait.
     * Keep a separate RGB565 image only for a stopped LVGL screen. */
    uint16_t *out = !timing && layout == VIEW_PANEL ? display_portrait_buffer() : NULL;
    esp_err_t err = display_render(packed, out, timing);
    if (err != ESP_OK || !out) return err;
    if (!bsp_display_lock(150)) return ESP_ERR_TIMEOUT;
    screen_frame(out);
    bsp_display_unlock();
    return ESP_OK;
}

video_layout_t ui_layout(void) { return layout; }

esp_err_t ui_set_layout(video_layout_t requested)
{
    if (!ready || !bsp_display_lock(150)) return ESP_ERR_TIMEOUT;
    esp_err_t err = display_set_layout(requested);
    if (err == ESP_OK) {
        layout = requested;
        /* The touch shield has no pixels. The display driver restores
         * the dashboard from LVGL tiles when returning to portrait. */
        lv_display_t *display = lv_display_get_default();
        lv_display_enable_invalidation(display, false);
        screen_landscape(layout != VIEW_PANEL);
        lv_display_enable_invalidation(display, true);
    }
    bsp_display_unlock();
    return err;
}

void ui_refresh(const bench_t *b, bool powered)
{
    if (!ready || layout != VIEW_PANEL || !bsp_display_lock(40)) return;
    screen_refresh(b, powered);
    bsp_display_unlock();
}
