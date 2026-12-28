#pragma once

#include "meter.h"
#include "protocol.h"
#include "video.h"
#include "watch.h"

typedef enum { TEST_WIRING, VIEW_LIVE, VIEW_DAC } bench_mode_t;
typedef enum { VIEW_PANEL, VIEW_FIT, VIEW_WIDE } video_layout_t;
enum { LIVE_RF_SAMPLES = 24, LIVE_RF_TIMEOUT_MS = 6000 };

typedef struct {
    video_measure_t signal;
    pair_stats_t pairs;
    uint32_t windows, decoded, displayed, skipped, retries, last_frame, fps10;
    uint32_t lost, bad_eof, drops, last_beat, last_carrier, wave_window;
    uint32_t repeats, missed, average10, colors;
    int pair_phase, strength;
    uint8_t rf[LIVE_RF_SAMPLES], rf_count;
    bool locked, rf_video, menu_expired, frame_color;
    rx_result_t last_error;
} monitor_stats_t;

typedef enum {
    IDLE, CONNECT, IDENTIFY, OPENING, CHECK_MENU, WAIT_STEP, SETTLE, MEASURE,
    VERIFY_END, TUNING, VIDEO_SOURCE, WATCHING, POWER_WAIT, PASSED, FAILED, STOPPED
} phase_t;
typedef enum {
    NONE, USB_MISSING, USB_LOST, USB_TX, USB_OVERFLOW, STATUS_TIMEOUT, WRONG_CLOCK,
    REBOOT_C5, C5_BUSY, NOT_IN_MENU, WRONG_STEP, STEP_TIMEOUT, RX_FAULT, WIRING,
    WORKER_TIMEOUT, POWER_ERROR, STARTUP_ERROR, TUNE_FAILED, WRONG_SOURCE, DISPLAY_ERROR,
    WATCH_FIRMWARE, WATCH_FAILED, WATCH_NO_REPLY
} fault_t;

typedef enum {
    NO_ACTION = 0, ARM_RX = 1, SEND_WATCH, POWER_ON_C5, ASK_STATUS = 'T', ADVANCE_DAC = 'Z',
    NEXT_BAND = 'b', NEXT_CHANNEL = 'c'
} action_t;
typedef struct {
    phase_t phase;
    fault_t fault;
    int step, completed;
    uint32_t deadline, next_poll;
    uint32_t powered_at;
    fault_t recovery_cause; /* Nonzero until a sustained healthy session. */
    bool usb, identified, configured, owns_menu, status_requested, stream_verified;
    char version[28];
    uint8_t failed_bits;
    flat_t rows[FLAT_STEPS];
    uint32_t flat_hz[FLAT_STEPS];
    rx_report_t rx;
    bench_mode_t mode;
    video_layout_t layout;
    monitor_stats_t monitor;
    watch_t watch;
    char channel[3], expected[3];
    int freq, target_e, tune_steps;
    unsigned consecutive_failures;
} bench_t;

enum { C5_OFF_MS = 2000, C5_ENUM_MS = 5500, C5_REARM_MS = 60000 };

void bench_begin(bench_t *b, uint32_t now_ms);
int bench_boot_key(const bench_t *b);
void bench_prepare(bench_t *b, int key, const uint8_t *ids, watch_config_t config,
                   uint32_t now, uint32_t off_ms, fault_t recovery_cause);
bool bench_can_restart(const bench_t *b);
int bench_restart_key(const bench_t *b, bool manual);
const char *fault_label(fault_t fault);
void bench_fail(bench_t *b, fault_t reason);
bool bench_active(const bench_t *b);
bool bench_view(bench_t *b, int key);
action_t bench_tick(bench_t *b, uint32_t now_ms, const c5_message_t *msg, const rx_report_t *rx);
const char *phase_name(phase_t phase);
const char *fault_name(const bench_t *b);
