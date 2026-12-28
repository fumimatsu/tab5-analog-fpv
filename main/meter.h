#pragma once

#include "pattern.h"

enum {
    SAMPLE_HZ = 40000000, BLOCK_BYTES = 3840, BLOCKS_PER_RING = 16,
    RING_BYTES = BLOCK_BYTES * BLOCKS_PER_RING,
    TEST_US = 60000000, FLAT_US = 50000, WINDOW_US = 250000,
    MAX_AGE_US = 1200, MAX_GAP_US = 300
};

typedef enum {
    RX_RUNNING, RX_OK, RX_CANCELLED, RX_DRIVER, RX_NO_CLK, RX_STALL, RX_LAYOUT,
    RX_EOF, RX_QUEUE, RX_STALE, RX_GAP, RX_RATE, RX_SYNC, RX_VALUES, RX_NO_PATTERN, RX_BACKLOG
} rx_result_t;

typedef struct {
    rx_result_t result;
    uint32_t blocks, rings, elapsed_us, avg_hz, window_hz, min_hz, max_hz;
    uint32_t max_gap_us, max_age_us, drops, bad_eof;
    uint32_t max_work_us, max_wait_us;
    uint64_t samples;
    flat_t flat;
    pattern_stats_t pattern;
} rx_report_t;

typedef struct {
    rx_report_t report;
    uint32_t start_us, last_us, window_us, window_block;
    int step;
    pattern_t pattern;
} meter_t;

void meter_init(meter_t *m, int step);
void meter_feed(meter_t *m, uint32_t now_us, const uint8_t *data);
bool rate_ok(uint32_t hz);
const char *rx_name(rx_result_t result);
