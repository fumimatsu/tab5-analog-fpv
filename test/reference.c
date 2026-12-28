/* Compile only for the host, against an unmodified C5VRX-5 UI/raster.
 * No reference implementation is linked into the P4 firmware. */
#include "check.h"
#include "meter.h"
#include "protocol.h"
#include "menu_ui.h"

#include <inttypes.h>
#include <string.h>

static uint8_t frame[1700000 + BLOCK_BYTES];
static unsigned length;
static menu_raster_t raster;
static uint8_t status_overlay[549];

static bool append(void *ctx, const uint8_t *data, unsigned n)
{
    (void)ctx;
    CHECK(length + n < sizeof(frame) - BLOCK_BYTES);
    memcpy(frame + length, data, n);
    length += n;
    return true;
}

static void generate(video_standard_t std, bool interlaced)
{
    length = 0;
    menu_raster_init(&raster, std, interlaced);
    menu_view_t v = {
        .exp_open = true, .exp_active = true, .exp_cursor = EXP_DAC, .clock_d10 = true,
        .cursor = MENU_EXPERIMENTAL, .cal_sub = -1, .channel = "R1", .freq_mhz = 5658,
        .band_name = "RACEBAND R", .band_letters = "RABEFL", .band_count = 6,
        .firmware = "5.0.633", .filter_mode = "AUTO", .filter_active = "NORMAL"
    };
    /* exp_failed draws the same status label, but leaves row 11 uncovered.
     * Capture the original white pixels without modifying the sender code. */
    v.exp_failed = true;
    menu_ui_render(raster.ui, &v);
    memcpy(status_overlay, &raster.ui[11][1031], sizeof(status_overlay));
    v.exp_failed = false;
    menu_ui_render(raster.ui, &v);
    CHECK(menu_raster_emit(&raster, std, interlaced, append, NULL));
    for (unsigned i = 0; i < length; i++) frame[i] |= (uint8_t)((i * 37u) & 0xc0);
    memcpy(frame + length, frame, BLOCK_BYTES);
}

static void good(video_standard_t std, bool interlaced, unsigned offset)
{
    meter_t m;
    meter_init(&m, PATTERN_STEP);
    rx_report_t *r = &m.report;
    uint32_t start = UINT32_MAX - 600000;
    for (unsigned i = 0; r->result == RX_RUNNING && i < 630000; ++i) {
        meter_feed(&m, start + i * 96u, frame + offset);
        offset = (offset + BLOCK_BYTES) % length;
    }
    printf("%s %c %s %" PRIu64 " samples %" PRIu32 " us %" PRIu32 " Hz "
           "hsync=%" PRIu32 " fields=%" PRIu32 " ramp=%" PRIu32 " bars=%" PRIu32
           " sync_err=%" PRIu32 " value_err=%" PRIu32 "\n",
           std == VIDEO_STD_NTSC ? "NTSC" : "PAL", interlaced ? 'i' : 'p',
           rx_name(r->result), r->samples, r->elapsed_us, r->avg_hz,
           r->pattern.hsync, r->pattern.fields, r->pattern.ramps, r->pattern.bars,
           r->pattern.sync_errors, r->pattern.value_errors);
    CHECK(r->result == RX_OK && r->avg_hz == 40000000u);
    CHECK(r->elapsed_us >= TEST_US && r->samples >= UINT64_C(2400000000));
    CHECK(r->pattern.standard == (std == VIDEO_STD_NTSC ? SIGNAL_NTSC : SIGNAL_PAL));
    CHECK(r->min_hz == SAMPLE_HZ && r->max_hz == SAMPLE_HZ);

    /* All byte phases and split pulses, including a boundary in a ramp. */
    for (unsigned skip = 0; skip < 12; skip++) {
        pattern_t p;
        pattern_init(&p);
        unsigned pos = (skip * 67813) % length;
        uint32_t n = 0;
        while (n < 3 * length) {
            unsigned count = (n + skip * 1033u) % 3807u + 1;
            pattern_feed(&p, frame + pos, count);
            pos = (pos + count) % length;
            n += count;
        }
        if (p.stats.sync_errors || p.stats.value_errors)
            fprintf(stderr, "phase=%u sync=%u value=%u ramps=%u bars=%u\n",
                    skip, p.stats.sync_errors, p.stats.value_errors, p.stats.ramps, p.stats.bars);
        CHECK(!p.stats.sync_errors && !p.stats.value_errors && p.stats.ramps && p.stats.bars);
    }
}

static void damaged(void)
{
    /* Locate a full ramp in the source, flip one low bit of one DAC tick. */
    uint32_t x;
    for (x = 5000; x + 549 < length; x++) {
        unsigned i;
        for (i = 0; i < 549; i++)
            if ((frame[x+i] & 63) != 20 + i * 44 / 549) break;
        if (i == 549) break;
    }
    CHECK(x + 549 < length);
    pattern_t p;
    pattern_init(&p);
    pattern_feed(&p, frame, length);
    CHECK(p.stats.ramps && !p.stats.value_errors);
    frame[x + 123] ^= 1;
    pattern_feed(&p, frame, length);
    CHECK(p.stats.value_errors == 1 && p.stats.bad_bits == 1);
    CHECK(p.stats.mismatch_rows == 1 && !p.stats.black_errors && !p.stats.panel_errors);
    CHECK(p.stats.other_bad_bits == 1 && p.stats.checked_values > 1);
    CHECK(p.example_count == 1 && p.examples[0].x == 123 && p.examples[0].ramp);
    CHECK(p.examples[0].count == 1 && p.examples[0].mask == 1);
    CHECK(p.examples[0].pos == length + x + 123 && p.examples[0].got == (frame[x + 123] & 63));
    frame[x + 123] ^= 1;
    uint8_t saved = frame[x + 123];
    frame[x + 123] = 9;
    pattern_feed(&p, frame, length);
    CHECK(p.stats.value_errors == 2 && p.stats.illegal_codes == 1 && !pattern_values_good(&p.stats));
    frame[x + 123] = saved;
    pattern_init(&p);
    pattern_feed(&p, frame, length);
    pattern_feed(&p, frame + 1, length - 1);
    CHECK(p.stats.sync_errors);

    /* White next to the EXP label must not be classified as part of it.
     * Even the right x coordinate is wrong on any other UI row. */
    unsigned y12 = x;
    for (int row = 0; row < (p.stats.standard == SIGNAL_PAL ? 5 : 4); ++row) {
        /* Compare only B0..B5. The fixture deliberately varies bits 6 and 7. */
        unsigned next;
        for (next = y12 + 2540; next <= y12 + 2560; next += 4) {
            CHECK(next + 549 < length);
            unsigned i;
            for (i = 0; i < 549; ++i)
                if ((frame[next + i] ^ frame[x + i]) & 63) break;
            if (i == 549) break;
        }
        CHECK(next <= y12 + 2560);
        y12 = next;
    }
    uint8_t beside = frame[x + 399], below = frame[y12 + 400];
    frame[x + 399] = frame[y12 + 400] = 60;
    pattern_init(&p);
    pattern_feed(&p, frame, length);
    CHECK(!p.stats.exp_errors && pattern_other_errors(&p.stats) == 2);
    frame[x + 399] = beside;
    frame[y12 + 400] = below;
    /* Repeated partial repaints must neither break H/V synchronization nor
     * pass the strict comparison. Cover the clear, panel and the EXP label. */
    memset(frame + x, 20, 250);
    memcpy(frame + x + 250, status_overlay + 250, 299);
    pattern_init(&p);
    pattern_feed(&p, frame, length);
    CHECK(p.stats.exp_errors == 70 && !pattern_other_errors(&p.stats));
    CHECK(!pattern_values_good(&p.stats));
    meter_t m;
    meter_init(&m, PATTERN_STEP);
    unsigned pos = 0;
    for (unsigned i = 0; m.report.result == RX_RUNNING && i < 630000; ++i) {
        meter_feed(&m, i * 96u, frame + pos);
        pos = (pos + BLOCK_BYTES) % length;
    }
    CHECK(m.report.elapsed_us >= TEST_US && m.report.result == RX_VALUES);
    CHECK(m.report.pattern.value_errors > 1024 && !m.report.pattern.illegal_codes);
    pattern_stats_t *s = &m.report.pattern;
    CHECK(s->black_errors && s->panel_errors && !s->other_bad_bits);
    CHECK(s->exp_errors && !pattern_other_errors(s));
    CHECK(s->value_errors == s->black_errors + s->panel_errors + s->exp_errors);
    CHECK(s->mismatch_rows && s->mismatch_rows == s->mismatch_groups);
    CHECK(s->longest_group == 549 && s->checked_values > s->value_errors);
    CHECK(pattern_timing_good(&m.report.pattern, m.report.elapsed_us));
    CHECK(!pattern_good(&m.report.pattern, m.report.elapsed_us));
}

int main(void)
{
    for (int i = 0; i < 4; i++) {
        video_standard_t std = i < 2 ? VIDEO_STD_NTSC : VIDEO_STD_PAL;
        generate(std, !(i & 1));
        good(std, !(i & 1), i * 92337u);
        damaged();
    }
    puts("OK - C5VRX-5 DAC raster, 4 clean + 4 repainted 60 s streams, split blocks, bit error and slip");
    return 0;
}
