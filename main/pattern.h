#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { SIGNAL_UNKNOWN, SIGNAL_NTSC, SIGNAL_PAL } signal_t;

typedef struct {
    signal_t standard;
    uint32_t hsync, fields, ramps, bars;
    uint32_t sync_errors, value_errors, illegal_codes, mismatch_rows;
    uint32_t black_errors, panel_errors, exp_errors;
    uint32_t mismatch_groups, longest_group, checked_values;
    uint8_t other_bad_bits;
    uint8_t bad_bits;
} pattern_stats_t;

/* At most one example per DMA fragment of a mismatching row. Keep this
 * separate from the report copied to the display while capture is active. */
enum { EXAMPLES = 12 };
typedef struct {
    uint32_t pos;
    uint16_t x, count;
    uint8_t want, got, mask;
    bool ramp;
} pattern_example_t;

typedef struct {
    pattern_stats_t stats;
    pattern_example_t examples[EXAMPLES];
    unsigned example_count;
    uint32_t pos, start, previous, check_start, last_mismatch, group_start;
    uint16_t line, h_in_field;
    uint8_t previous_kind, pre, broad, post, check_kind;
    bool low, have_start, have_previous, locked, row_error, status_row;
    uint8_t ramp[549], bar[549];
} pattern_t;

typedef struct {
    uint32_t samples, mismatches;
    uint8_t first, bad_bits, varied_bits;
} flat_t;

/* Input is the driver's one-byte-per-tick stream. Bits 7:6 are unconnected. */
void flat_feed(flat_t *flat, uint8_t expected, const uint8_t *bytes, size_t len);
void pattern_init(pattern_t *p);
void pattern_feed(pattern_t *p, const uint8_t *bytes, size_t len);
bool pattern_timing_good(const pattern_stats_t *s, uint32_t elapsed_us);
bool pattern_values_good(const pattern_stats_t *s);
uint32_t pattern_other_errors(const pattern_stats_t *s);
bool pattern_good(const pattern_stats_t *s, uint32_t elapsed_us);
const char *pattern_name(signal_t standard);
