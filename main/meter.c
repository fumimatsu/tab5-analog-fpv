#include "meter.h"
#include "protocol.h"

#include <string.h>

_Static_assert((uint64_t)SAMPLE_HZ * (TEST_US / 1000000U + 1U) < UINT32_MAX,
               "Widen pattern sample offsets for longer tests");

const char *rx_name(rx_result_t result)
{
    static const char *const name[] = {
        "RUN", "OK", "CANCELLED", "PARLIO", "NO CLOCK", "CLOCK LOST", "DMA SIZE",
        "DMA EOF", "DMA QUEUE", "DMA STALE", "DMA GAP", "CLOCK RATE", "SYNC",
        "DAC VALUES", "NO PATTERN", "VIDEO QUEUE"
    };
    return (unsigned)result < sizeof(name) / sizeof(name[0]) ? name[result] : "UNKNOWN";
}

void meter_init(meter_t *m, int step)
{
    memset(m, 0, sizeof(*m));
    m->step = step;
    if (step == PATTERN_STEP) pattern_init(&m->pattern);
}

bool rate_ok(uint32_t hz)
{
    return hz >= SAMPLE_HZ - SAMPLE_HZ / 200 && hz <= SAMPLE_HZ + SAMPLE_HZ / 200;
}

static uint32_t rate(uint32_t blocks, uint32_t us)
{
    return us ? (uint32_t)(((uint64_t)blocks * BLOCK_BYTES * 1000000 + us / 2) / us) : 0;
}

/* Timestamps are sampled in the ISR, never in UI code. Unsigned subtraction
 * works even if esp_timer's low word wraps in the middle of a run. */
void meter_feed(meter_t *m, uint32_t now, const uint8_t *data)
{
    rx_report_t *r = &m->report;
    if (r->result != RX_RUNNING) return;
    if (!r->blocks) {
        m->start_us = m->window_us = now;
        m->window_block = 1;
    } else {
        uint32_t gap = now - m->last_us;
        if (gap > r->max_gap_us) r->max_gap_us = gap;
        if (gap > MAX_GAP_US) { r->result = RX_GAP; return; }
    }
    m->last_us = now;
    r->blocks++;
    r->samples += BLOCK_BYTES;
    r->elapsed_us = now - m->start_us;
    const bool dynamic = m->step == PATTERN_STEP;
    const bool video = m->step == VIDEO_STEP;
    if (dynamic) {
        pattern_feed(&m->pattern, data, BLOCK_BYTES);
        r->pattern = m->pattern.stats;
        if (r->pattern.sync_errors) { r->result = RX_SYNC; return; }
        /* Keep measuring the transport through content mismatches. Every
         * mismatch remains visible and fails the strict test at the end. */
    } else if (!video) {
        flat_feed(&r->flat, expected_code[m->step], data, BLOCK_BYTES);
    }

    /* The bytes in block 1 predate the first timestamp. Exclude just that
     * block from the rate numerator. Finish on a complete, verified DMA ring. */
    bool finish = !video && r->elapsed_us >= (dynamic ? TEST_US : FLAT_US) &&
                  r->blocks % BLOCKS_PER_RING == 0;
    uint32_t span = now - m->window_us;
    if (span >= WINDOW_US || finish) {
        if (!video) r->avg_hz = rate(r->blocks - 1, r->elapsed_us);
        if (span >= WINDOW_US || !dynamic) {
            r->window_hz = rate(r->blocks - m->window_block, span);
            /* A monitor has no fixed end. Its displayed rate is the most
             * recent window and remains valid across the timer wrap. */
            if (video) r->avg_hz = r->window_hz;
            if (!r->min_hz || r->window_hz < r->min_hz) r->min_hz = r->window_hz;
            if (r->window_hz > r->max_hz) r->max_hz = r->window_hz;
            m->window_us = now;
            m->window_block = r->blocks;
            if (!rate_ok(r->window_hz)) { r->result = RX_RATE; return; }
        }
        if (!rate_ok(r->avg_hz)) { r->result = RX_RATE; return; }
        if (dynamic && r->elapsed_us >= 1000000 && !pattern_timing_good(&r->pattern, r->elapsed_us)) {
            r->result = RX_NO_PATTERN;
            return;
        }
    }
    if (finish) r->result = dynamic && !pattern_values_good(&r->pattern) ? RX_VALUES : RX_OK;
}
