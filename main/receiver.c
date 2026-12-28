#include "receiver.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/pulse_cnt.h"
#include "driver/parlio_rx.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "protocol.h"
#include "stream.h"

static const char *TAG = "parlio_bench";

typedef struct {
    const uint8_t *data;
    uint32_t us, size, seq;
} block_t;

static QueueHandle_t requests, reports, blocks, initialized;
/* Only one consumer may advance the staging and snapshot cursors.
 * Keep both task stacks in main SRAM, independent of the LVGL heap. */
enum { STORE_READY = 1, STORE_RESET = 2, STORE_DRAIN = 4, ASSIST_DEPTH = 2 };
static uint32_t store_runs[2];
static TaskHandle_t transfer, assist;
static StaticTask_t store_tcb, assist_tcb;
static _Alignas(portBYTE_ALIGNMENT) StackType_t store_stack[3072], assist_stack[2048];
static StaticSemaphore_t store_ack_storage, store_lock_storage;
static SemaphoreHandle_t store_ack, store_lock;
static parlio_rx_unit_handle_t unit;
static parlio_rx_delimiter_handle_t delimiter;
static uint8_t *ring;
static pcnt_unit_handle_t clock_counter;
static meter_t meter;

static atomic_bool abort_request;
/* Written by the GDMA ISR, read by the task on the same core. */
static volatile uint32_t seq, eof, dropped, bad_eof;
static volatile bool armed;

esp_err_t receiver_inputs(void)
{
    gpio_config_t c = {
        .mode = GPIO_MODE_INPUT, .pin_bit_mask = 1ULL << CLK_PIN,
        .pull_up_en = GPIO_PULLUP_DISABLE, .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    for (int i = 0; i < 6; ++i) c.pin_bit_mask |= 1ULL << data_gpio[i];
    return gpio_config(&c);
}

static bool IRAM_ATTR partial(parlio_rx_unit_handle_t u, const parlio_rx_event_data_t *e, void *ctx)
{
    if (!armed) return false;
    const block_t b = {e->data, (uint32_t)esp_timer_get_time(), e->recv_bytes, seq++};
    BaseType_t wake = pdFALSE;
    if (xQueueSendFromISR(blocks, &b, &wake) != pdPASS) ++dropped;
    return wake == pdTRUE;
}

static bool IRAM_ATTR complete(parlio_rx_unit_handle_t u, const parlio_rx_event_data_t *e, void *ctx)
{
    /* IDF 5.4 invokes GDMA RX_DONE before RX_EOF on the sixteenth slot.
     * A coalesced/missing descriptor IRQ must never look like a good run. */
    if (armed) {
        ++eof;
        if (e->recv_bytes != RING_BYTES || seq != eof * BLOCKS_PER_RING) ++bad_eof;
    }
    return false;
}

static bool IRAM_ATTR timeout_cb(parlio_rx_unit_handle_t u, const parlio_rx_event_data_t *e, void *ctx)
{
    if (armed) ++bad_eof;
    return false;
}

static esp_err_t create_unit(void);

static esp_err_t setup_driver(void)
{
    const pcnt_unit_config_t pcnt = {.low_limit = -32767, .high_limit = 32767};
    const pcnt_chan_config_t signal = {.edge_gpio_num = CLK_PIN, .level_gpio_num = -1};
    pcnt_channel_handle_t channel;
    ESP_RETURN_ON_ERROR(pcnt_new_unit(&pcnt, &clock_counter), TAG, "clock counter");
    ESP_RETURN_ON_ERROR(pcnt_new_channel(clock_counter, &signal, &channel), TAG, "clock input");
    /* PCNT enables a pull-up by default. Leave the bus undriven. */
    ESP_RETURN_ON_ERROR(gpio_pullup_dis(CLK_PIN), TAG, "clock pull");
    ESP_RETURN_ON_ERROR(pcnt_channel_set_edge_action(channel, PCNT_CHANNEL_EDGE_ACTION_INCREASE,
                        PCNT_CHANNEL_EDGE_ACTION_HOLD), TAG, "count positive edges");
    ESP_RETURN_ON_ERROR(pcnt_unit_enable(clock_counter), TAG, "enable clock counter");
    /* Allocate before LVGL. No PSRAM and no copy of the entire stream. */
    ring = heap_caps_aligned_calloc(128, 1, RING_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!ring) return ESP_ERR_NO_MEM;
    /* Rising-edge sampling split some transitions across B0/B1 and B2..B5
     * on the wired prototype. Use the measured falling edge for every step. */
    const parlio_rx_soft_delimiter_config_t d = {
        .sample_edge = PARLIO_SAMPLE_EDGE_NEG, .bit_pack_order = PARLIO_BIT_PACK_ORDER_LSB,
        .eof_data_len = RING_BYTES, .timeout_ticks = 0
    };
    ESP_RETURN_ON_ERROR(parlio_new_rx_soft_delimiter(&d, &delimiter), TAG, "RX falling");
    return create_unit();
}

static esp_err_t create_unit(void)
{
    parlio_rx_unit_config_t cfg = {
        .trans_queue_depth = 1, .max_recv_size = RING_BYTES, .data_width = 8,
        .clk_src = PARLIO_CLK_SRC_EXTERNAL, .ext_clk_freq_hz = SAMPLE_HZ,
        .exp_clk_freq_hz = SAMPLE_HZ, .clk_in_gpio_num = CLK_PIN,
        .clk_out_gpio_num = -1, .valid_gpio_num = -1,
        /* Z is already acknowledged and the DAC raster is running before
         * the unit is armed. Stop RX before leaving DAC TEST. */
        .flags = {.free_clk = 1}
    };
    for (int i = 0; i < 8; ++i) cfg.data_gpio_nums[i] = i < 6 ? data_gpio[i] : -1;
    parlio_rx_unit_handle_t next;
    ESP_RETURN_ON_ERROR(parlio_new_rx_unit(&cfg, &next), TAG, "RX unit");
    const parlio_rx_event_callbacks_t cb = {
        .on_partial_receive = partial, .on_receive_done = complete, .on_timeout = timeout_cb
    };
    esp_err_t err = parlio_rx_unit_register_event_callbacks(next, &cb, NULL);
    if (err == ESP_OK) unit = next;
    else ESP_ERROR_CHECK_WITHOUT_ABORT(parlio_del_rx_unit(next));
    return err;
}

/* CPU reads can alias with this clock. PCNT is only a presence gate.
 * The reported stream frequency comes from the DMA timestamps. */
bool receiver_clock_probe(void)
{
    if (!clock_counter || pcnt_unit_clear_count(clock_counter) != ESP_OK) return false;
    int count = 0;
    uint32_t start = (uint32_t)esp_timer_get_time();
    if (pcnt_unit_start(clock_counter) != ESP_OK) return false;
    esp_rom_delay_us(250);
    if (pcnt_unit_stop(clock_counter) != ESP_OK) return false;
    uint32_t elapsed = (uint32_t)esp_timer_get_time() - start;
    if (pcnt_unit_get_count(clock_counter, &count) != ESP_OK) return false;
    printf("C5_CLOCK gpio=%d edges=%d gate_us=%" PRIu32 "\n", CLK_PIN, count, elapsed);
    return count >= 32;
}

/* Keep normal copies on core 0. During a full UI refresh the first
 * publication can sit there for several milliseconds. In that case core 1
 * can drain the queue between DMA completions. Never block capture behind
 * either copy, or let a delayed notification run against a reset stream. */
static void assist_worker(void *arg)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (xSemaphoreTake(store_lock, 0) == pdTRUE) {
            if (stream_depth() >= ASSIST_DEPTH) {
                ++store_runs[1];
                stream_transfer();
            }
            xSemaphoreGive(store_lock);
        }
    }
}

/* DRAIN and RESET arrive with DMA stopped. Acknowledge only after any
 * outstanding assist has finished and the shared cursor is released. */
static void transfer_worker(void *arg)
{
    for (;;) {
        uint32_t events;
        if (xTaskNotifyWait(0, UINT32_MAX, &events, portMAX_DELAY) != pdTRUE) continue;
        xSemaphoreTake(store_lock, portMAX_DELAY);
        if (events & (STORE_READY | STORE_DRAIN)) {
            if (events & STORE_READY) ++store_runs[0];
            stream_transfer();
        }
        if (events & STORE_RESET) {
            stream_reset();
            store_runs[0] = store_runs[1] = 0;
        }
        xSemaphoreGive(store_lock);
        if (events & (STORE_DRAIN | STORE_RESET)) xSemaphoreGive(store_ack);
    }
}

static void consume(block_t b)
{
    rx_report_t *r = &meter.report;
    uint32_t age = (uint32_t)esp_timer_get_time() - b.us;
    if (age > r->max_wait_us) r->max_wait_us = age;
    if (dropped || b.seq != r->blocks) { r->result = RX_QUEUE; return; }
    if (bad_eof) { r->result = RX_EOF; return; }
    if (b.size != BLOCK_BYTES || ((uintptr_t)b.data & 3u) ||
        b.data != ring + (b.seq % BLOCKS_PER_RING) * BLOCK_BYTES) {
        r->result = RX_LAYOUT;
        return;
    }
    /* At 40 MHz reuse starts 15 * 96 us after this slot completes. Check
     * before AND after reading; discard a run if the reader ever falls behind. */
    if (age > MAX_AGE_US || seq - b.seq >= BLOCKS_PER_RING) {
        r->result = RX_STALE;
        return;
    }
    meter_feed(&meter, b.us, b.data);
    if (meter.step == VIDEO_STEP && r->result == RX_RUNNING) {
        stream_result_t step = stream_feed(b.data);
        if (step == STREAM_READY) {
            xTaskNotify(transfer, STORE_READY, eSetBits);
            if (stream_depth() >= ASSIST_DEPTH) xTaskNotifyGive(assist);
        }
        if (step == STREAM_FULL) r->result = RX_BACKLOG;
    }
    uint32_t wait = age;
    age = (uint32_t)esp_timer_get_time() - b.us;
    if (age - wait > r->max_work_us) r->max_work_us = age - wait;
    if (age > r->max_age_us) r->max_age_us = age;
    if (age > MAX_AGE_US || seq - b.seq >= BLOCKS_PER_RING) r->result = RX_STALE;
    r->rings = r->blocks / BLOCKS_PER_RING;
    if ((r->result == RX_OK || r->result == RX_VALUES) && (eof < r->rings || bad_eof))
        r->result = RX_EOF;
}

static void capture(int step)
{
    meter_init(&meter, step);
    rx_report_t *r = &meter.report;
    if (!receiver_clock_probe()) { r->result = RX_NO_CLK; return; }
    if (!unit && create_unit() != ESP_OK) { r->result = RX_DRIVER; return; }

    /* 0x2a differs from every fixed code. Write back and invalidate all cache
     * lines before giving the ring to GDMA, including the very first slot. */
    memset(ring, 0x2a, RING_BYTES);
    if (esp_cache_msync(ring, RING_BYTES, ESP_CACHE_MSYNC_FLAG_DIR_C2M |
                       ESP_CACHE_MSYNC_FLAG_INVALIDATE) != ESP_OK) { r->result = RX_DRIVER; return; }
    xQueueReset(blocks);
    seq = eof = dropped = bad_eof = 0;
    const parlio_receive_config_t config = {
        .delimiter = delimiter, .flags = {.partial_rx_en = 1, .indirect_mount = 0}
    };
    if (parlio_rx_unit_enable(unit, true) != ESP_OK) { r->result = RX_DRIVER; return; }
    armed = true;
    /* Match the IDF soft-delimiter infinite-RX sequence. With free_clk
     * enabled the driver starts GDMA before switching on the RX clock. */
    if (parlio_rx_soft_delimiter_start_stop(unit, delimiter, true) != ESP_OK ||
        parlio_rx_unit_receive(unit, ring, RING_BYTES, &config) != ESP_OK)
        r->result = RX_DRIVER;
    uint32_t next = WINDOW_US;
    while (r->result == RX_RUNNING) {
        block_t b;
        if (atomic_load(&abort_request)) { r->result = RX_CANCELLED; break; }
        if (xQueueReceive(blocks, &b, pdMS_TO_TICKS(20)) != pdPASS) {
            r->result = r->blocks ? RX_STALL : RX_NO_CLK;
            break;
        }
        consume(b);
        if (r->result == RX_RUNNING && (int32_t)(r->elapsed_us - next) >= 0) {
            xQueueOverwrite(reports, r);
            next += WINDOW_US;
        }
    }
    armed = false;
    esp_err_t stop = parlio_rx_soft_delimiter_start_stop(unit, delimiter, false);
    if (parlio_rx_unit_disable(unit) != ESP_OK || stop != ESP_OK) r->result = RX_DRIVER;
    /* Reusing the channel across steps replayed part of the previous burst.
     * Keep the allocation, but start the next measurement with a fresh unit. */
    if (parlio_del_rx_unit(unit) != ESP_OK) r->result = RX_DRIVER;
    unit = NULL;
    r->drops = dropped;
    r->bad_eof = bad_eof;
    if (dropped) r->result = RX_QUEUE;
    else if (bad_eof) r->result = RX_EOF;
    if (atomic_load(&abort_request)) r->result = RX_CANCELLED;
    /* Bounded output after GDMA stops. Never log from the ISR or inner loop. */
    for (unsigned i = 0; i < meter.pattern.example_count; ++i) {
        const pattern_example_t *e = &meter.pattern.examples[i];
        printf("C5_DIFF tick=%" PRIu32 " kind=%s x=%u want=%u got=%u count=%u bits=0x%02X\n",
               e->pos, e->ramp ? "ramp" : "bars", e->x, e->want, e->got, e->count, e->mask);
    }
}

static void rx_worker(void *arg)
{
    esp_err_t err = setup_driver();
    xQueueSend(initialized, &err, portMAX_DELAY);
    if (err != ESP_OK) { vTaskDelete(NULL); return; }
    for (;;) {
        int step;
        if (xQueueReceive(requests, &step, portMAX_DELAY) == pdPASS) {
            capture(step);
            /* No new publications after capture(). Finish the last stores
             * before the app on the other core can discard the old stream
             * or export a snapshot. */
            if (step == VIDEO_STEP &&
                (xTaskNotify(transfer, STORE_DRAIN, eSetBits) != pdPASS ||
                 xSemaphoreTake(store_ack, pdMS_TO_TICKS(200)) != pdTRUE))
                meter.report.result = RX_DRIVER;
            if (step == VIDEO_STEP && meter.report.result != RX_DRIVER)
                printf("TAB5_STORE core0=%" PRIu32 " core1=%" PRIu32 " peak=%u\n",
                       store_runs[0], store_runs[1], stream_peak());
            xQueueOverwrite(reports, &meter.report);
        }
    }
}

esp_err_t receiver_init(void)
{
    initialized = xQueueCreate(1, sizeof(esp_err_t));
    requests = xQueueCreate(1, sizeof(int));
    reports = xQueueCreate(1, sizeof(rx_report_t));
    /* Twelve queued completions are 1,152 us. Keep the same 1,200 us
     * before/after deadline and 1,440 us slot-reuse guard for both modes. */
    blocks = xQueueCreate(12, sizeof(block_t));
    if (!initialized || !requests || !reports || !blocks) return ESP_ERR_NO_MEM;
    /* GDMA interrupt allocation follows this task's core. */
    if (xTaskCreatePinnedToCore(rx_worker, "c5_dma", 6144, NULL, 22, NULL, 1) != pdPASS)
        return ESP_ERR_NO_MEM;
    esp_err_t err;
    if (xQueueReceive(initialized, &err, pdMS_TO_TICKS(2000)) != pdPASS) return ESP_ERR_TIMEOUT;
    vQueueDelete(initialized);
    if (err != ESP_OK) return err;
    store_ack = xSemaphoreCreateBinaryStatic(&store_ack_storage);
    store_lock = xSemaphoreCreateMutexStatic(&store_lock_storage);
    if (!store_ack || !store_lock) return ESP_ERR_NO_MEM;
    transfer = xTaskCreateStaticPinnedToCore(transfer_worker, "c5_store", sizeof(store_stack),
                                             NULL, 18, store_stack, &store_tcb, 0);
    assist = xTaskCreateStaticPinnedToCore(assist_worker, "c5_assist", sizeof(assist_stack),
                                           NULL, 17, assist_stack, &assist_tcb, 1);
    return transfer && assist ? ESP_OK : ESP_ERR_NO_MEM;
}

bool receiver_start(int step)
{
    if (step < 0 || step > VIDEO_STEP) return false;
    if (step == VIDEO_STEP) {
        if (xTaskNotify(transfer, STORE_RESET, eSetBits) != pdPASS ||
            xSemaphoreTake(store_ack, pdMS_TO_TICKS(200)) != pdTRUE) return false;
    }
    xQueueReset(reports);
    atomic_store(&abort_request, false);
    return xQueueSend(requests, &step, 0) == pdPASS;
}

void receiver_cancel(void) { atomic_store(&abort_request, true); }
bool receiver_poll(rx_report_t *report) { return xQueueReceive(reports, report, 0) == pdPASS; }
