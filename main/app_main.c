#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "bsp/m5stack_tab5.h"
#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "soc/hp_sys_clkrst_reg.h"
#include "soc/soc.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "usb/cdc_acm_host.h"
#include "usb/usb_host.h"

#include "bench.h"
#include "display_ppa.h"
#include "receiver.h"
#include "stream.h"
#include "ui.h"

static const char *TAG = "tab5_rx";
static bench_t bench;
static cdc_acm_dev_hdl_t device;
static QueueHandle_t messages;
static c5_parser_t parser;
static atomic_bool disconnected, overflow;
static bool powered, capturing;
static unsigned run_number;
static bool root_stopped;
/* A bounded diagnostic trace in volatile PSRAM. No console output inside
 * the USB callback. Read only after the CDC handle has been closed. */
enum { TRACE_SIZE = 32768 };
static uint8_t *usb_trace;
static atomic_uint usb_bytes, usb_packets;

/* Checked E2.P3 write + E1.P2/E2.P3 latch read-back, staged by prepare_bsp.py. */
extern esp_err_t bench_usb_power(bool on);

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void usb_event(const cdc_acm_host_dev_event_data_t *e, void *ctx)
{
    if (e->type == CDC_ACM_HOST_DEVICE_DISCONNECTED || e->type == CDC_ACM_HOST_ERROR)
        atomic_store(&disconnected, true);
}

static bool receive(const uint8_t *data, size_t size, void *ctx)
{
    c5_message_t msg;
    atomic_fetch_add(&usb_packets, 1);
    unsigned pos = atomic_load(&usb_bytes);
    for (size_t i = 0; i < size; ++i) {
        if (usb_trace) usb_trace[(pos + i) % TRACE_SIZE] = data[i];
        if (c5_feed(&parser, data[i], &msg) && xQueueSend(messages, &msg, 0) != pdPASS)
            atomic_store(&overflow, true);
    }
    atomic_store(&usb_bytes, pos + size);
    return true;
}

static esp_err_t usb_init(void)
{
    messages = xQueueCreate(12, sizeof(c5_message_t));
    if (!messages) return ESP_ERR_NO_MEM;
    ESP_RETURN_ON_ERROR(bsp_usb_host_start(BSP_USB_HOST_POWER_MODE_USB_DEV, false), TAG, "USB host");
    const cdc_acm_host_driver_config_t driver = {
        .driver_task_stack_size = 8192, .driver_task_priority = 12, .xCoreID = 0
    };
    return cdc_acm_host_install(&driver);
}

static void try_open(void)
{
    if (now_ms() - bench.powered_at < C5_ENUM_MS) return;
    if (root_stopped) {
        esp_err_t err = usb_host_lib_set_root_port_power(true);
        printf("C5_ENUM start=%s\n", esp_err_to_name(err));
        if (err != ESP_OK) { bench_fail(&bench, USB_LOST); return; }
        root_stopped = false;
    }
    const cdc_acm_host_device_config_t cfg = {
        /* Use exactly one full-speed bulk IN packet per transfer. */
        .connection_timeout_ms = 200, .out_buffer_size = 64, .in_buffer_size = 64,
        .event_cb = usb_event, .data_cb = receive
    };
    cdc_acm_dev_hdl_t opened = NULL;
    if (cdc_acm_host_open(0x303a, 0x1001, 1, &cfg, &opened) == ESP_OK) {
        device = opened;
        bench.usb = true;
        printf("C5_USB connected=1 vid=303a pid=1001 data=1\n");
    }
}

static void trace_dump(void)
{
    if (device || bench_active(&bench) || !usb_trace) {
        puts("TRACE_END busy_or_unavailable");
        return;
    }
    unsigned n = atomic_load(&usb_bytes);
    unsigned start = n > TRACE_SIZE ? n - TRACE_SIZE : 0;
    printf("TRACE_BEGIN bytes=%u offset=%u\n", n, start);
    char scratch[193];
    unsigned used = 0;
    for (unsigned i = start; i < n; i++) {
        uint8_t c = usb_trace[i % TRACE_SIZE];
        if (c != '\r' && c != '\n') scratch[used++] = c >= 32 && c < 127 ? c : '.';
        if (used && (used == sizeof(scratch)-1 || c == '\r' || c == '\n' || i+1 == n)) {
            scratch[used] = 0;
            printf("C5_RAW %s\n", scratch);
            used = 0;
        }
    }
    puts("TRACE_END");
}

static bool send_key(char key)
{
    if (!device || atomic_load(&disconnected)) return false;
    bool tune = bench.mode == VIEW_LIVE && bench.phase == TUNING && bench.target_e &&
                bench.identified && bench.configured && (key == 'b' || key == 'c');
    bool menu = bench.identified && bench.owns_menu && (key == 'Z' || key == 'e');
    if (key != 'T' && !menu && !tune) return false;
    if (tune) printf("C5_TUNE from=%s expect=%s\n", bench.channel, bench.expected);
    if (key == 'T' && !capturing) {
        receiver_clock_probe();
        printf("C5_PROBE usb_rx=%u packets=%u\n", atomic_load(&usb_bytes), atomic_load(&usb_packets));
    }
    /* Exactly one byte. Only explicit channel changes persist on the C5. */
    return cdc_acm_host_data_tx_blocking(device, (const uint8_t *)&key, 1, 350) == ESP_OK;
}

/* Only SAVE writes these four bytes. Never erase the device's other NVS
 * namespaces, including after a page/version mismatch on a reused Tab5. */
static uint8_t stations[W4_SLOTS];
static watch_config_t config_state;
static bool config_ready;

static void read_stations(void)
{
    watch_defaults(stations);
    esp_err_t err = nvs_flash_init();
    config_ready = err == ESP_OK;
    nvs_handle_t handle;
    if (config_ready) err = nvs_open("tab5_watch", NVS_READONLY, &handle);
    if (err == ESP_OK) {
        uint8_t saved[W4_SLOTS];
        size_t n = sizeof(saved);
        err = nvs_get_blob(handle, "channels", saved, &n);
        nvs_close(handle);
        if (err == ESP_OK && n == sizeof(saved) && watch_valid(saved))
            memcpy(stations, saved, n);
        else if (err == ESP_OK || err == ESP_ERR_NVS_INVALID_LENGTH)
            err = ESP_ERR_INVALID_RESPONSE;
    }
    config_state = err == ESP_OK ? CFG_OK : err == ESP_ERR_NVS_NOT_FOUND ? CFG_DEFAULTS :
                   err == ESP_ERR_INVALID_RESPONSE ? CFG_INVALID : CFG_STORAGE;
    printf("TAB5_SLOTS state=%d ids=%u,%u,%u,%u nvs=%s\n", config_state,
           stations[0], stations[1], stations[2], stations[3], esp_err_to_name(err));
    memcpy(bench.watch.id, stations, sizeof(stations));
    bench.watch.config = config_state;
    bench.watch.selected = bench.watch.pin = -1;
}

static void save_stations(watch_t *w)
{
    if (powered || capturing || !w->editing || !watch_valid(w->draft)) return;
    nvs_handle_t handle;
    esp_err_t err = config_ready ? nvs_open("tab5_watch", NVS_READWRITE, &handle) : ESP_ERR_INVALID_STATE;
    if (err == ESP_OK) {
        err = nvs_set_blob(handle, "channels", w->draft, W4_SLOTS);
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    if (err == ESP_OK) {
        memcpy(stations, w->draft, W4_SLOTS);
        *w = (watch_t){.pin = -1, .selected = -1};
        memcpy(w->id, stations, W4_SLOTS);
        bench.phase = IDLE;
        bench.fault = NONE;
    }
    w->config = config_state = err == ESP_OK ? CFG_SAVED : CFG_STORAGE;
    printf("TAB5_SAVE state=%d ids=%u,%u,%u,%u nvs=%s\n", config_state,
           stations[0], stations[1], stations[2], stations[3], esp_err_to_name(err));
}

static bool send_watch(void)
{
    const watch_t *w = &bench.watch;
    if (!device || capturing || !w->enabled || !w->pending || !w->length ||
        !bench.identified || !bench.configured || bench.phase != WATCHING ||
        strcmp(bench.version, W4_VERSION) || atomic_load(&disconnected)) return false;
    return cdc_acm_host_data_tx_blocking(device, (const uint8_t *)w->packet, w->length, 350) == ESP_OK;
}

static void log_row(int i)
{
    const flat_t *row = &bench.rows[i];
    printf("C5_PIN step=%s tx=0x%02X rx_first=0x%02X xor=0x%02X varied=0x%02X "
           "bad=%" PRIu32 " samples=%" PRIu32 " hz=%" PRIu32 " result=%s\n",
           step_name[i], expected_code[i], row->first, row->bad_bits, row->varied_bits,
           row->mismatches, row->samples, bench.flat_hz[i], row->bad_bits ? "NG" : "OK");
}

static void monitor_log(void)
{
    const monitor_stats_t *m = &bench.monitor;
    const video_measure_t *s = &m->signal;
    const pair_stats_t *p = &m->pairs;
    uint32_t age = m->last_frame ? now_ms() - m->last_frame : 0;
    printf("TAB5_VIDEO run=%u mode=%s channel=%s mhz=%d live=%d strength=%d lock=%d "
           "std=%s h=%u v=%u lines=%u missing=%u line100=%u low=%u mid=%u cut=%u "
           "tip=%u blank=%u white=%u phase=%d even=%" PRIu32 " odd=%" PRIu32
           " pairs=%" PRIu32 " bits=%02X/%02X windows=%" PRIu32 " decoded=%" PRIu32
           " displayed=%" PRIu32 " fps10=%" PRIu32 " age_ms=%" PRIu32
           " skip=%" PRIu32 " lost=%" PRIu32 " retries=%" PRIu32
           " last=%s drops=%" PRIu32 " eof=%" PRIu32 " repeat=%" PRIu32 " miss=%" PRIu32
           " color=%d burst10=%u coherence=%u colors=%" PRIu32 "\n",
           run_number, bench.mode == VIEW_LIVE ? "LIVE" : "DAC",
           bench.channel[0] ? bench.channel : "--", bench.freq,
           m->last_beat ? (int)m->rf_video : -1, m->strength, m->locked && capturing,
           pattern_name(s->standard), s->h, s->broad, s->rows, s->missing,
           s->period_x100, s->low, s->high, s->cut, s->tip, s->blank, s->peak, m->pair_phase,
           p->even, p->odd, p->trials, p->even_bits, p->odd_bits, m->windows, m->decoded, m->displayed,
           m->fps10, age, m->skipped, m->lost, m->retries,
           m->last_error ? rx_name(m->last_error) : "NONE", m->drops, m->bad_eof, m->repeats, m->missed,
           s->color, s->burst10, s->coherence, m->colors);
}

/* Exports are opt-in over USB-C and only after capture stops. Neither raw
 * video nor frames are persisted to flash. Each line carries its offset. */
static void export_capture(int key)
{
    bool wave = key == 'W' || key == 'H';
    unsigned size = 0;
    const uint8_t *src = NULL;
    if (bench.mode != TEST_WIRING && !bench_active(&bench) && !capturing && !powered) {
        if (wave && bench.monitor.windows)
            src = key == 'H' ? stream_wave10(&size) : stream_wave(&size);
        else if (!wave && bench.monitor.decoded && (!bench.watch.enabled || bench.watch.seen)) {
            src = key == 'Y' ? stream_source() : stream_image();
            size = key == 'Y' ? VIDEO_YUV420 : VIDEO_PIXELS;
        }
    }
    printf("CAP_BEGIN type=%s bytes=%u run=%u window=%" PRIu32 "%s\n",
           key == 'H' ? "WAVE10" : wave ? "WAVE5" : key == 'Y' ? "UYYVYY" : "Y8",
           size, run_number, wave ? bench.monitor.wave_window : 0,
           wave ? "" : " width=512 height=240 sar=5/8");
    static const char hex[] = "0123456789abcdef";
    for (unsigned i = 0; i < size; i += 128) {
        char data[257];
        unsigned n = size - i < 128 ? size - i : 128;
        for (unsigned j = 0; j < n; ++j) {
            unsigned v = src[i+j];
            data[2*j] = hex[v >> 4];
            data[2*j+1] = hex[v & 15];
        }
        data[2*n] = 0;
        printf("CAP %06x %s\n", i, data);
        if ((i & 8191) == 0) vTaskDelay(1);
    }
    puts("CAP_END");
}

static void log_status(void)
{
    if (bench.mode != TEST_WIRING) {
        monitor_log();
        display_log(run_number, ui_layout());
        if (bench.watch.enabled) {
            watch_t *w = &bench.watch;
            printf("TAB5_WATCH mode=%d rounds=%" PRIu32 " interval=%" PRIu32 " selected=%d "
                   "pending=%d transitions=%" PRIu32 " retries=%" PRIu32 " waits=%" PRIu32 " levels=%d,%d,%d,%d\n",
                   w->mode, w->rounds, w->interval, w->selected, w->pending, w->transitions, w->retransmits,
                   w->busy_waits, w->level[0], w->level[1], w->level[2], w->level[3]);
            if (w->mode == WATCH_WATERFALL)
                printf("TAB5_WF page=%u lines=%u ms=%u partial=%u pin=%d\n",
                       w->wf.page,(unsigned)w->wf.lines,(unsigned)w->wf.elapsed,w->wf.offset,w->pin);
        }
    }
    const rx_report_t *r = &bench.rx;
    const pattern_stats_t *p = &r->pattern;
    printf("TAB5_RX run=%u phase=\"%s\" fault=\"%s\" step=%d rows=%d xor=0x%02X power=%d "
           "us=%" PRIu32 " samples=%" PRIu64 " hz=%" PRIu32 " win_hz=%" PRIu32
           " min_hz=%" PRIu32 " max_hz=%" PRIu32 " rings=%" PRIu32 " drop=%" PRIu32
           " bad_eof=%" PRIu32 " gap_us=%" PRIu32 " age_us=%" PRIu32 " std=%s"
           " h=%" PRIu32 " fields=%" PRIu32 " ramps=%" PRIu32 " bars=%" PRIu32
           " sync_err=%" PRIu32 " value_err=%" PRIu32 " black=%" PRIu32 " panel=%" PRIu32
           " exp=%" PRIu32 " illegal=%" PRIu32 " mismatch_rows=%" PRIu32 " bad_bits=0x%02X"
           " work_us=%" PRIu32 " wait_us=%" PRIu32 "\n",
           run_number, phase_name(bench.phase), fault_name(&bench), bench.step, bench.completed,
           bench.failed_bits, powered, r->elapsed_us, r->samples, r->avg_hz, r->window_hz,
           r->min_hz, r->max_hz, r->rings, r->drops, r->bad_eof, r->max_gap_us, r->max_age_us,
           pattern_name(p->standard), p->hsync, p->fields, p->ramps, p->bars,
           p->sync_errors, p->value_errors, p->black_errors, p->panel_errors, p->exp_errors,
           p->illegal_codes, p->mismatch_rows, p->bad_bits, r->max_work_us, r->max_wait_us);
}

/* USB-C is the P4 console. Require a complete command to start a powered test. */
static int console_command(void)
{
    static char line[16];
    static size_t used;
    for (unsigned n = 0; n < 64; n++) {
        int c = getchar();
        if (c == EOF) { clearerr(stdin); break; }
        if (c == '\n' || c == '\r') {
            if (!used) continue;
            line[used] = 0;
            used = 0;
            if (!strcmp(line, "START")) return 'S';
            if (!strcmp(line, "LIVE")) return 'L';
            if (!strcmp(line, "LIVE E1")) return '1';
            if (!strcmp(line, "LIVE E2")) return '2';
            if (!strcmp(line, "RASTER")) return 'R';
            if (!strcmp(line, "FULL")) return 'f';
            if (!strcmp(line, "WIDE")) return 'w';
            if (!strcmp(line, "PANEL")) return 'p';
            if (!strcmp(line, "WATCH") || !strcmp(line, "AUTO")) return KEY_WATCH;
            if (!strcmp(line, "MONITOR")) return KEY_MONITOR;
            if (!strcmp(line, "WF")) return KEY_WF;
            if (!strcmp(line, "WF 4")) return KEY_WF_PAGE;
            if (!strcmp(line, "WF ALL")) return KEY_WF_PAGE+WF_ALL;
            if (strlen(line) == 4 && !strncmp(line,"WF ",3)) {
                const char *bands = "RABEFL";
                const char *p = strchr(bands,line[3]);
                if (p) return KEY_WF_PAGE+1+(int)(p-bands);
            }
            if (!strcmp(line, "HOME")) return KEY_HOME;
            if (strlen(line) == 3 && line[0] == 'C' && line[1] == 'H' && line[2] >= '1' && line[2] <= '4')
                return KEY_PIN + line[2] - '1';
            if (!strcmp(line, "SNAP")) return 'F';
            if (!strcmp(line, "WAVE")) return 'W';
            if (!strcmp(line, "WAVE10")) return 'H';
            if (!strcmp(line, "YUV")) return 'Y';
            if (!strcmp(line, "STOP")) return 'X';
            if (!strcmp(line, "C5RESTART")) return KEY_C5_RESTART;
            if (!strcmp(line, "TRACE")) return 'D';
            if (!strcmp(line, "RF")) return 'I';
            if (!strcmp(line, "?") || !strcmp(line, "STATUS")) return '?';
        } else if (used < sizeof(line) - 1) {
            line[used++] = (char)c;
        }
    }
    return 0;
}

/* Only one PPA job in flight. Both tasks run on CPU0. While the worker
 * waits for a scan or SRM interrupt the app decodes into the other packed
 * buffer. Join before rotating that buffer back, changing layout or
 * showing a caption. The RX task on CPU1 never waits on this queue. */
typedef struct {
    const uint8_t *packed;
    video_timing_t timing;
} render_job_t;

static QueueHandle_t jobs, results;
static bool drawing;

static void render_task(void *arg)
{
    for (;;) {
        render_job_t job;
        if (xQueueReceive(jobs, &job, portMAX_DELAY) == pdTRUE) {
            esp_err_t err = ui_show_frame(job.packed, &job.timing);
            xQueueSend(results, &err, portMAX_DELAY);
        }
    }
}

static bool render_init(void)
{
    if (jobs) return true;
    jobs = xQueueCreate(1, sizeof(render_job_t));
    results = xQueueCreate(1, sizeof(esp_err_t));
    return jobs && results &&
        xTaskCreatePinnedToCore(render_task, "video_out", 4096, NULL, 3, NULL, 0) == pdPASS;
}

static bool render_join(bool wait)
{
    if (!drawing) return true;
    esp_err_t err;
    if (xQueueReceive(results, &err, wait ? pdMS_TO_TICKS(500) : 0) != pdTRUE) {
        if (!wait) return true;
        if (bench.fault != POWER_ERROR) bench_fail(&bench, WORKER_TIMEOUT);
        return false;
    }
    drawing = false;
    if (err == ESP_OK) {
        ++bench.monitor.displayed;
        return true;
    }
    if (bench.fault != POWER_ERROR && bench.fault != WORKER_TIMEOUT) bench_fail(&bench, DISPLAY_ERROR);
    return false;
}

static void power_on(void)
{
    /* Nothing else may be using the old USB handle or the DMA buffers. */
    if (device || powered || capturing || drawing) {
        bench_fail(&bench, WORKER_TIMEOUT);
        return;
    }
    if (!root_stopped) {
        esp_err_t err = usb_host_lib_set_root_port_power(false);
        printf("C5_ENUM stop=%s\n", esp_err_to_name(err));
        if (err != ESP_OK) { bench_fail(&bench, USB_LOST); return; }
        root_stopped = true;
    }
    xQueueReset(messages);
    atomic_store(&usb_bytes, 0);
    atomic_store(&usb_packets, 0);
    memset(&parser, 0, sizeof(parser));
    atomic_store(&disconnected, false);
    atomic_store(&overflow, false);
    if (receiver_inputs() != ESP_OK || bench_usb_power(true) != ESP_OK)
        bench_fail(&bench, POWER_ERROR);
    else {
        powered = true;
        bench.powered_at = bench.watch.now = now_ms();
        bench.deadline = bench.powered_at + 12000;
        printf("TAB5_C5_POWER run=%u on=1 ms=%" PRIu32 "\n", run_number, bench.powered_at);
    }
}

static void start(int key, uint32_t last_stop, fault_t cause, const char *source)
{
    uint32_t now = now_ms();
    uint32_t off_ms = run_number ? now - last_stop : C5_OFF_MS;
    ++run_number;
    bench_prepare(&bench, key, stations, config_state, now, off_ms, cause);
    printf("TAB5_START run=%u source=%s cause=\"%s\" wait_ms=%" PRIu32
           " watch=%d mode=%d pin=%d\n", run_number, source, fault_label(cause),
           bench.phase == POWER_WAIT ? bench.deadline-now : 0,
           bench.watch.enabled, bench.watch.mode, bench.watch.pin);
    display_counters_reset();
    if (bench.mode != TEST_WIRING && (!stream_init() || !render_init())) {
        bench_fail(&bench, STARTUP_ERROR);
        return;
    }
    if (bench.phase == CONNECT) power_on();
}

static void log_compare(void)
{
    const pattern_stats_t *s = &bench.rx.pattern;
    printf("C5_COMPARE checked=%" PRIu32 " diff=%" PRIu32 " black=%" PRIu32
           " panel=%" PRIu32 " exp=%" PRIu32 " other=%" PRIu32 " other_bits=0x%02X illegal=%" PRIu32
           " rows=%" PRIu32 " groups=%" PRIu32 " longest_ticks=%" PRIu32 "\n",
           s->checked_values, s->value_errors, s->black_errors, s->panel_errors,
           s->exp_errors, pattern_other_errors(s), s->other_bad_bits,
           s->illegal_codes, s->mismatch_rows, s->mismatch_groups, s->longest_group);
}

static void log_result(void)
{
    if (bench.mode != TEST_WIRING) {
        if (!drawing && bench.fault != DISPLAY_ERROR && bench.fault != WORKER_TIMEOUT)
            bench.monitor.average10 = display_report_rates(run_number);
        printf("TAB5_RESULT run=%u result=%s reason=\"%s\" power=%s mode=%s frames=%" PRIu32 "\n",
               run_number, phase_name(bench.phase),
               bench.phase == STOPPED && bench.monitor.menu_expired ? "MENU IDLE" : fault_name(&bench),
               bench.fault == POWER_ERROR ? "unknown" : "off",
               bench.mode == VIEW_LIVE ? "LIVE" : "DAC", bench.monitor.displayed);
        return;
    }
    if (bench.step == PATTERN_STEP && bench.rx.pattern.standard) log_compare();
    const char *wiring = bench.failed_bits ? "FAIL" :
                         bench.completed == FLAT_STEPS ? "PASS" : "INCOMPLETE";
    const char *compare = !bench.stream_verified ? "INCOMPLETE" :
                          pattern_values_good(&bench.rx.pattern) ? "PASS" : "FAIL";
    printf("TAB5_RESULT run=%u result=%s reason=\"%s\" power=%s "
           "wiring=%s stream=%s compare=%s\n", run_number, phase_name(bench.phase),
           fault_name(&bench), bench.fault == POWER_ERROR ? "unknown" : "off",
           wiring, bench.stream_verified ? "PASS" : "INCOMPLETE", compare);
}

static void stop_capture(void)
{
    if (capturing) {
        receiver_cancel();
        uint32_t start_ms = now_ms();
        rx_report_t last;
        while (now_ms() - start_ms < 500) {
            if (receiver_poll(&last) && last.result != RX_RUNNING) {
                bench.rx = last;
                capturing = false;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        if (capturing) bench_fail(&bench, WORKER_TIMEOUT);
    }
}

static void resume_watch(uint32_t now)
{
    stop_capture();
    if (!render_join(true) || !bench_active(&bench)) return;
    if (ui_layout() != VIEW_PANEL && ui_set_layout(VIEW_PANEL) != ESP_OK) {
        bench_fail(&bench, DISPLAY_ERROR);
        return;
    }
    bench.layout = VIEW_PANEL;
    watch_t *w = &bench.watch;
    monitor_stats_t *m = &bench.monitor;
    printf("TAB5_RETURN slot=%d seen=%d age_ms=%" PRIu32 " mode=%d\n",
           w->selected, w->seen, w->seen ? now-m->last_frame : 0, w->mode);
    watch_resume(w, now);
    bench.phase = WATCHING;
    bench.channel[0] = bench.expected[0] = 0;
    bench.freq = 0;
    /* A return to scanning is not a successful capture. Only measured()
     * can clear the failure streak after one second of continuous input. */
    m->last_beat = m->last_carrier = m->last_frame = 0;
    m->rf_count = 0;
    m->locked = m->rf_video = m->frame_color = false;
    m->fps10 = 0;
    m->strength = 0;
    m->pairs = (pair_stats_t){0};
    m->signal = (video_measure_t){0};
    m->pair_phase = -1;
    /* No previous station's wave may be exported under the new name. */
    if (!stream_init()) bench_fail(&bench, STARTUP_ERROR);
}

static void finish(void)
{
    stop_capture();
    if (device) {
        if (bench.owns_menu && !atomic_load(&disconnected)) {
            bool sent = send_key('e');
            if (sent) vTaskDelay(pdMS_TO_TICKS(300));
            else if (bench.phase == PASSED) bench_fail(&bench, USB_TX);
        }
        if (atomic_load(&disconnected) && bench.phase == PASSED) bench_fail(&bench, USB_LOST);
        if (cdc_acm_host_close(device) != ESP_OK)
            bench_fail(&bench, WORKER_TIMEOUT);
        device = NULL;
    }
    bench.usb = bench.owns_menu = false;
    if (bench_usb_power(false) == ESP_OK) {
        powered = false;
        printf("TAB5_C5_POWER run=%u on=0 ms=%" PRIu32 "\n", run_number, now_ms());
    } else bench_fail(&bench, POWER_ERROR);
    bool joined = render_join(true);
    if (joined) {
        esp_err_t err = ESP_OK;
        if (ui_layout() != VIEW_PANEL) {
            display_log(run_number, ui_layout());
            err = ui_set_layout(VIEW_PANEL);
        }
        if (err == ESP_OK && bench.phase == STOPPED && !bench.watch.enabled && bench.monitor.displayed)
            err = ui_show_frame(stream_source(), NULL);
        if (err != ESP_OK && bench.fault != POWER_ERROR && bench.fault != WORKER_TIMEOUT)
            bench_fail(&bench, DISPLAY_ERROR);
    }
    bench.layout = VIEW_PANEL;
    log_result();
}

static void service(void)
{
    if (bench.phase == POWER_WAIT) {
        /* The closed USB session may still have a disconnect flag. Reset
         * its state only once, with all old callbacks detached. */
        if (bench_tick(&bench, now_ms(), NULL, NULL) == POWER_ON_C5) power_on();
        return;
    }
    if (bench.phase == CONNECT) try_open();
    if (atomic_load(&overflow)) { bench_fail(&bench, USB_OVERFLOW); return; }
    if (atomic_load(&disconnected)) { bench_fail(&bench, USB_LOST); return; }
    c5_message_t msg;
    rx_report_t r;
    bool message = xQueueReceive(messages, &msg, 0) == pdPASS;
    bool report = !message && capturing && receiver_poll(&r);
    if (report && r.result != RX_RUNNING) {
        capturing = false;
        if (bench.mode != TEST_WIRING)
            printf("TAB5_RX_END reason=%s us=%" PRIu32 " gap=%" PRIu32 " age=%" PRIu32
                   " wait=%" PRIu32 " work=%" PRIu32 " window=%" PRIu32 " held=%" PRIu32 "\n",
                   rx_name(r.result), r.elapsed_us, r.max_gap_us, r.max_age_us, r.max_wait_us,
                   r.max_work_us, bench.monitor.windows, bench.monitor.wave_window);
    }
    if (message && msg.kind == C5_STATUS) {
        printf("C5_STATUS version=%s menu=%d busy=%d d10_ready=%d reboot=%d channel=%s mhz=%d\n",
               msg.version, msg.menu, msg.busy, msg.clock_ok, msg.reboot, msg.channel, msg.freq);
    }
    if (message && msg.kind == C5_LEVEL && bench.mode == VIEW_LIVE) {
        printf("C5_LEVEL carrier_dbm=%s noise_dbm=%s above_noise=%d gains=%s clipped_pm=%d "
               "windows=%" PRIu32 "\n", msg.carrier, msg.noise, msg.above_noise,
               msg.gain, msg.clipping, bench.monitor.windows);
    }
    int previous_rows = bench.completed;
    if (message && msg.kind == C5_WATCH_BUSY) puts("C5_WATCH_BUSY");
    if (message && msg.kind == C5_WATCH && msg.report.count == 1)
        printf("C5_WATCH_TUNE seq=%u id=%u freq=%u\n", msg.report.seq,
               msg.report.item[0].id, msg.report.item[0].mhz);
    action_t action = bench_tick(&bench, now_ms(), message ? &msg : NULL, report ? &r : NULL);
    if (previous_rows < bench.completed) log_row(previous_rows);
    if (action == ARM_RX) {
        capturing = receiver_start(bench.step);
        if (!capturing) bench_fail(&bench, WORKER_TIMEOUT);
    } else if (action == SEND_WATCH) {
        if (bench.watch.retries)
            printf("TAB5_WATCH_RETRY seq=%d count=%d\n", bench.watch.seq, bench.watch.retries);
        if (!send_watch()) bench_fail(&bench, USB_TX);
    } else if (action != NO_ACTION && !send_key((char)action)) {
        bench_fail(&bench, USB_TX);
    }
    render_job_t job = {0};
    bool decoded = false;
    if (capturing && bench.phase == MEASURE && bench.mode != TEST_WIRING) {
        uint32_t now = now_ms();
        uint32_t before = bench.monitor.windows;
        job.timing.start_us = (uint32_t)esp_timer_get_time();
        decoded = stream_update(&bench, now);
        if (before != bench.monitor.windows) {
            job.timing.decode_us = (uint32_t)esp_timer_get_time() - job.timing.start_us;
            display_profile_decode(job.timing.decode_us);
        }
    }
    if (bench.watch.enabled && bench.phase == MEASURE) {
        watch_t *w = &bench.watch;
        bool first = !w->seen && bench.monitor.locked;
        uint32_t now = now_ms();
        if (watch_release(w, now, bench.monitor.locked, bench.monitor.last_frame)) {
            resume_watch(now);
            return;
        }
        if (first) printf("TAB5_FOUND slot=%d channel=%s ms=%" PRIu32 " color=%d\n",
                          w->selected, bench.channel, now-w->tune_time, bench.monitor.frame_color);
    }
    if (!bench_active(&bench) || bench.mode == TEST_WIRING) return;
    if (!render_join(decoded || !bench.monitor.locked)) return;
    /* Present the new layout on the next fresh frame. Never scale and
     * submit the same field twice because of a tap. */
    if (bench.layout != ui_layout() && (decoded || !bench.monitor.locked)) {
        uint32_t layout_start = (uint32_t)esp_timer_get_time();
        if (ui_set_layout(bench.layout) != ESP_OK) {
            bench_fail(&bench, DISPLAY_ERROR);
            return;
        }
        printf("TAB5_VIEW mode=%s switch_us=%" PRIu32 "\n", bench.layout == VIEW_PANEL ? "PANEL" :
               bench.layout == VIEW_FIT ? "FIT" : "WIDE", (uint32_t)esp_timer_get_time()-layout_start);
    }
    if (decoded) {
        job.packed = stream_source();
        drawing = xQueueSend(jobs, &job, 0) == pdTRUE;
        if (!drawing) bench_fail(&bench, DISPLAY_ERROR);
    } else if (!bench.monitor.locked && display_wait_signal() != ESP_OK)
        bench_fail(&bench, DISPLAY_ERROR);
}

void app_main(void)
{
    /* Establish high impedance before the display, USB host, or VBUS. */
    ESP_ERROR_CHECK(receiver_inputs());
#if CONFIG_IDF_TARGET_ESP32P4 && ESP_IDF_VERSION == ESP_IDF_VERSION_VAL(5, 4, 2)
    /* IDF 5.4.2 gates the P4 cache clocks on startup. Restore just their
     * reset defaults before starting frequent DMA wake-ups. IDF 5.4.4
     * keeps them on (WFI exit hang, also fixed by Espressif a378b52). */
    const uint32_t cache_clocks =
        HP_SYS_CLKRST_REG_L1CACHE_CPU_CLK_FORCE_ON | HP_SYS_CLKRST_REG_L1CACHE_D_CPU_CLK_FORCE_ON |
        HP_SYS_CLKRST_REG_L1CACHE_I0_CPU_CLK_FORCE_ON | HP_SYS_CLKRST_REG_L1CACHE_I1_CPU_CLK_FORCE_ON |
        HP_SYS_CLKRST_REG_L1CACHE_MEM_CLK_FORCE_ON | HP_SYS_CLKRST_REG_L1CACHE_D_MEM_CLK_FORCE_ON |
        HP_SYS_CLKRST_REG_L1CACHE_I0_MEM_CLK_FORCE_ON | HP_SYS_CLKRST_REG_L1CACHE_I1_MEM_CLK_FORCE_ON |
        HP_SYS_CLKRST_REG_L2CACHE_MEM_CLK_FORCE_ON;
    uint32_t initial = REG_READ(HP_SYS_CLKRST_CLK_FORCE_ON_CTRL0_REG);
    REG_SET_BIT(HP_SYS_CLKRST_CLK_FORCE_ON_CTRL0_REG, cache_clocks);
    uint32_t active = REG_READ(HP_SYS_CLKRST_CLK_FORCE_ON_CTRL0_REG);
    printf("TAB5_CACHE previous=%" PRIx32 " active=%" PRIx32 " required=%" PRIx32 "\n",
           initial & cache_clocks, active & cache_clocks, cache_clocks);
#endif
    ESP_ERROR_CHECK(bsp_i2c_init());
    bsp_io_expander_pi4ioe_init(bsp_i2c_get_handle());
    esp_err_t power = bench_usb_power(false);
    esp_err_t rx = receiver_init();
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_err_t screen = ui_init();
    esp_err_t host = usb_init();
    usb_trace = heap_caps_malloc(TRACE_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ESP_ERROR_CHECK(receiver_inputs());
    if (power != ESP_OK) bench_fail(&bench, POWER_ERROR);
    else if (rx != ESP_OK || host != ESP_OK || screen != ESP_OK) bench_fail(&bench, STARTUP_ERROR);
    read_stations();
    setvbuf(stdin, NULL, _IONBF, 0);
    printf("TAB5_BOOT version=%s rx=%s lcd=%s usb=%s power=%s clk=16 b0_to_b5=2,47,3,48,4,45 "
           "edge=falling commands=START,WATCH,MONITOR,WF,CH1..4,HOME,LIVE,RASTER,STOP,C5RESTART,STATUS,TRACE,SNAP,YUV,WAVE,WAVE10,RF,FULL,WIDE,PANEL\n",
           esp_app_get_description()->version,
           esp_err_to_name(rx), esp_err_to_name(screen), esp_err_to_name(host), esp_err_to_name(power));
    printf("TAB5_RAM internal_free=%u dma_largest=%u\n",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
    uint32_t last_draw = 0, last_log = 0, last_stop = 0;
    int boot = bench_boot_key(&bench);
    if (boot) {
        start(boot, last_stop, NONE, "BOOT");
        if (!bench_active(&bench)) {
            finish();
            last_stop = now_ms();
        }
    }
    ui_refresh(&bench, powered);
    log_status();
    for (;;) {
        int key = ui_input();
        int serial = console_command();
        bool running = bench_active(&bench);
        phase_t old = bench.phase;
        bool was_locked = bench.monitor.locked;
        video_layout_t old_layout = ui_layout();
        if (serial == 'I') {
            /* T is a read-only report. Never re-probe D10 during DMA. */
            static uint32_t last_query;
            if (key != 'X' && capturing && bench.phase == MEASURE &&
                bench.mode == VIEW_LIVE && bench.identified && bench.configured &&
                now_ms() - last_query >= 2000) {
                last_query = now_ms();
                if (!send_key('T')) bench_fail(&bench, USB_TX);
            } else puts("RF_BUSY");
        } else if (serial == 'D') {
            trace_dump();
        } else if (serial == 'F' || serial == 'W' || serial == 'H' || serial == 'Y') {
            export_capture(serial);
        } else if (serial == '?') {
            for (int i = 0; i < bench.completed; ++i) log_row(i);
            if (run_number && !bench_active(&bench)) log_result();
            log_status();
        } else if (serial == 'X' || !key) key = serial;
        bool locked = bench.fault == POWER_ERROR || bench.fault == STARTUP_ERROR ||
                      bench.fault == WORKER_TIMEOUT;
        bool idle = !running && !locked && !powered;
        bool restart = false;
        if (idle && (bench.watch.editing || key == KEY_EDIT)) {
            if (watch_configure(&bench.watch, key)) save_stations(&bench.watch);
        } else if (idle && key == KEY_HOME) {
            bench = (bench_t){.step = -1};
            memcpy(bench.watch.id, stations, W4_SLOTS);
            bench.watch.pin = bench.watch.selected = -1;
            bench.watch.config = config_state;
        } else if ((key == 'S' || key == 'L' || key == 'R' || key == '1' || key == '2' || watch_key(key)) &&
                   idle) {
            start(key, last_stop, NONE, "USER");
            running = true;
        } else if (running && (key == 'X' ||
                   (key == KEY_C5_RESTART && bench_can_restart(&bench)))) {
            restart = key == KEY_C5_RESTART;
            bench.phase = STOPPED;
        } else if (key && running && bench.watch.enabled && watch_choose(&bench.watch, key)) {
            printf("TAB5_MODE mode=%d pin=%d\n", bench.watch.mode, bench.watch.pin);
        } else if (key) {
            bench_view(&bench, key);
        }
        uint32_t batches = bench.watch.wf.batches;
        if (bench_active(&bench)) service();
        bool fresh_group = bench.watch.mode == WATCH_WATERFALL &&
            bench.watch.wf.page == WF_ALL && batches != bench.watch.wf.batches;
        if (fresh_group) {
            const waterfall_t *wf = &bench.watch.wf;
            unsigned first = (wf->offset+W4_CHANNELS-W4_SLOTS)%W4_CHANNELS;
            const watch_reading_t *v = &bench.watch.recent[first];
            printf("TAB5_GROUP first=%u done=%u ms=%u levels=%u,%u,%u,%u hits=%u,%u,%u,%u\n",
                   first,first+W4_SLOTS,(unsigned)(wf->offset ? wf->updated-wf->started : wf->elapsed),
                   v[0].level,v[1].level,v[2].level,v[3].level,
                   v[0].hits,v[1].hits,v[2].hits,v[3].hits);
        }
        if (running && !bench_active(&bench)) {
            finish();
            last_stop = now_ms();
            int next = bench_restart_key(&bench, restart);
            if (next && !powered && !capturing && !device && !drawing) {
                start(next, last_stop, bench.fault, restart ? "MANUAL" : "RECOVERY");
                if (!bench_active(&bench)) {
                    finish();
                    last_stop = now_ms();
                }
            }
        }
        uint32_t now = now_ms();
        if (key || fresh_group || old != bench.phase || old_layout != ui_layout() || was_locked != bench.monitor.locked ||
            (bench_active(&bench) && now - last_draw >= 250)) {
            ui_refresh(&bench, powered);
            last_draw = now;
        }
        if ((old != bench.phase && (bench.phase == CONNECT || bench.phase == POWER_WAIT ||
                                    !bench_active(&bench))) ||
            (bench_active(&bench) && now - last_log >= 1000)) {
            log_status();
            last_log = now;
        }
        vTaskDelay(pdMS_TO_TICKS((capturing && bench.mode != TEST_WIRING) || bench.phase == WATCHING ? 1 : 10));
    }
}
