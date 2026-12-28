#include "pattern.h"

#include <string.h>

enum { UNKNOWN, H, EQUALIZE, BROAD };
enum { NOT_CHECKED, RAMP, BARS };
enum { CODE_MASK = 63, ROW_WIDTH = 549 };
#define WORD_MASK UINT32_C(0x3f3f3f3f)

static inline uint32_t word(const uint8_t *p)
{
    uint32_t v;
#ifdef ESP_PLATFORM
    /* Each direct DMA descriptor starts on a 128-byte boundary. Both callers
     * advance by multiples of four. Without this hint RV32 GCC spills four
     * single-byte loads and stores per word onto the stack. Host fixtures
     * intentionally use arbitrary byte alignments. */
    p = __builtin_assume_aligned(p, 4);
#endif
    memcpy(&v, p, sizeof(v));
    return v & WORD_MASK;
}

static inline uint8_t fold(uint32_t v)
{
    v |= v >> 16;
    return (uint8_t)(v | (v >> 8));
}

void flat_feed(flat_t *f, uint8_t expected, const uint8_t *b, size_t len)
{
    if (!len) return;
    if (!f->samples) f->first = b[0] & CODE_MASK;
    f->samples += (uint32_t)len;
    uint32_t ref = UINT32_C(0x01010101) * expected;
    uint32_t first = UINT32_C(0x01010101) * f->first;
    uint32_t diff = 0, varied = 0;
    while (len >= 4) {
        uint32_t v = word(b);
        uint32_t d = v ^ ref;
        diff |= d;
        varied |= v ^ first;
        /* Count nonzero bytes in parallel, even on a completely swapped bus. */
        if (d) {
            uint32_t nz = ((d + UINT32_C(0x7f7f7f7f)) >> 7) & UINT32_C(0x01010101);
            f->mismatches += (nz * UINT32_C(0x01010101)) >> 24;
        }
        b += 4;
        len -= 4;
    }
    while (len--) {
        uint8_t v = *b++ & CODE_MASK;
        diff |= v ^ expected;
        varied |= v ^ f->first;
        f->mismatches += v != expected;
    }
    f->bad_bits |= fold(diff);
    f->varied_bits |= fold(varied);
}

/* C5VRX-5 DAC TEST only. UI pixels use floor(x * 208 / 50) ticks.
 * The raster is NOT the live decoder's pair-repeated stream. */
static unsigned offset(unsigned x) { return (x * 208) / 50 - 1031; }

void pattern_init(pattern_t *p)
{
    memset(p, 0, sizeof(*p));
    for (unsigned i = 0; i < ROW_WIDTH; i++) p->ramp[i] = 20 + i * 44 / ROW_WIDTH;
    memset(p->bar, 0xff, ROW_WIDTH);
    for (unsigned k = 0; k < 6; k++) {
        unsigned left = 248 + 22 * k;
        uint8_t base = k < 5 ? 32 : 20;
        for (unsigned x = offset(left); x < offset(left + 18); x++)
            p->bar[x] = x < offset(left + 9) ? base : (base | (1u << k));
    }
}

static void set_standard(pattern_t *p, signal_t s)
{
    if (p->stats.standard && s != p->stats.standard) p->stats.sync_errors++;
    else p->stats.standard = s;
}

/* Verify the whole vertical pulse train and its relation to the H grid.
 * Accept either parity at acquisition, and the C5 progressive fallback. */
static void pulse(pattern_t *p, uint32_t width)
{
    pattern_stats_t *s = &p->stats;
    uint32_t distance = p->start - p->previous;
    uint8_t kind;
    switch (width) {
    case 188: kind = H; break;
    case 92:  set_standard(p, SIGNAL_NTSC); kind = EQUALIZE; break;
    case 94:  set_standard(p, SIGNAL_PAL);  kind = EQUALIZE; break;
    case 1080: case 1084: set_standard(p, SIGNAL_NTSC); kind = BROAD; break;
    case 1092: set_standard(p, SIGNAL_PAL); kind = BROAD; break;
    default: s->sync_errors++; return;
    }
    if (p->have_previous) {
        bool half = distance == 1268 || distance == 1272 || distance == 1280;
        bool full = distance == 2540 || distance == 2544 || distance == 2560;
        if ((!half && !full) || (kind == H && p->previous_kind == H && !full) ||
            (kind != H && p->previous_kind != H && !half)) s->sync_errors++;
        else set_standard(p, distance == 1280 || distance == 2560 ? SIGNAL_PAL : SIGNAL_NTSC);
    }
    bool pal = s->standard == SIGNAL_PAL;
    if (kind == H) {
        s->hsync++;
        if (p->previous_kind == EQUALIZE) {
            unsigned n = pal ? 5 : 6;
            if (p->locked && (p->pre != n || p->broad != n || p->post != n))
                s->sync_errors++;
            p->locked = true;
            p->h_in_field = 0;
            p->line = pal ? (distance == 1280 ? 7 : 8) : 9;
            s->fields++;
        } else if (p->previous_kind == BROAD) {
            s->sync_errors++;
        }
        if (p->locked) {
            const unsigned repeat = pal ? 5 : 4;
            int row = (int)p->line - (pal ? 28 : 29);
            if (row >= 0) {
                unsigned y = (unsigned)row / repeat;
                if ((y >= 11 && y < 21) || (y >= 24 && y < 33)) {
                    p->check_kind = y < 21 ? RAMP : BARS;
                    p->row_error = false;
                    p->status_row = y == 11;
                    p->check_start = p->start + (pal ? 1683 : 1659);
                }
            }
            p->line++;
            p->h_in_field++;
        }
    } else {
        if (p->previous_kind == H) {
            if (p->locked && (pal ? p->h_in_field != 305 :
                              (p->h_in_field != 253 && p->h_in_field != 254)))
                s->sync_errors++;
            p->pre = p->broad = p->post = 0;
        }
        if (kind == BROAD) {
            if (p->post) s->sync_errors++;
            p->broad++;
        } else if (p->broad) {
            p->post++;
        } else {
            p->pre++;
        }
    }
    p->previous_kind = kind;
    p->previous = p->start;
    p->have_previous = true;
}

/* In 5.0.633, the last row of the white EXP label overlaps the first
 * row of the ramp until card_dac repaints it. Diagnostic only: each of
 * these samples still counts as a strict error. Checked by reference.c. */
static inline bool exp_pixel(unsigned x)
{
    return (x >= 400 && x < 441) || (x >= 449 && x < 462) ||
           (x >= 483 && x < 495) || (x >= 504 && x < 516);
}

/* The reference and the DMA block can have different alignments. Compare only
 * overlapping slices. No pointer into an old DMA slot survives a callback. */
static void check_row(pattern_t *p, const uint8_t *b, uint32_t from, uint32_t to)
{
    if (!p->check_kind || to <= p->check_start) return;
    uint32_t first = from > p->check_start ? from : p->check_start;
    uint32_t end = p->check_start + ROW_WIDTH;
    uint32_t last = to < end ? to : end;
    if (first >= last) return;
    const uint8_t *ref = p->check_kind == RAMP ? p->ramp : p->bar;
    b += first - from;
    ref += first - p->check_start;
    /* Accumulate locally. The source can repaint every pixel in a burst of
     * rows, so the worst case must fit the same DMA deadline as a clean row. */
    uint32_t bad = 0, black = 0, panel = 0, exp = 0, mask = 0, other = 0, checked = 0;
    for (uint32_t i = first; i < last; ++i) {
        unsigned want = *ref++, got = *b++ & CODE_MASK;
        if (want == 0xff) continue;
        ++checked;
        if (got != want) {
            ++bad;
            mask |= got ^ want;
            if (got == 20) ++black;
            else if (got == 23) ++panel;
            else if (got == 60 && p->status_row && exp_pixel(i - p->check_start)) ++exp;
            else {
                if (!other && p->example_count < EXAMPLES) {
                    p->examples[p->example_count] = (pattern_example_t){
                        .pos = i, .x = i - p->check_start, .want = want,
                        .got = got, .ramp = p->check_kind == RAMP
                    };
                }
                other |= got ^ want;
            }
        }
    }
    pattern_stats_t *s = &p->stats;
    s->checked_values += checked;
    if (bad) {
        s->value_errors += bad;
        s->black_errors += black;
        s->panel_errors += panel;
        s->exp_errors += exp;
        s->bad_bits |= mask;
        s->other_bad_bits |= other;
        if (other && p->example_count < EXAMPLES) {
            pattern_example_t *e = &p->examples[p->example_count++];
            e->count = bad - black - panel - exp;
            e->mask = other;
        }
        if (!p->row_error) {
            ++s->mismatch_rows;
            p->row_error = true;
            if (!s->mismatch_groups || p->check_start - p->last_mismatch > 8192) {
                ++s->mismatch_groups;
                p->group_start = p->check_start;
            }
            p->last_mismatch = p->check_start;
            uint32_t span = p->check_start - p->group_start + ROW_WIDTH;
            if (span > s->longest_group) s->longest_group = span;
        }
    }
    if (last == end) {
        if (p->check_kind == RAMP) p->stats.ramps++;
        else p->stats.bars++;
        p->check_kind = NOT_CHECKED;
    }
}

void pattern_feed(pattern_t *p, const uint8_t *b, size_t len)
{
    const uint32_t from = p->pos;
    const uint32_t to = from + (uint32_t)len;
    uint32_t pos = from;
    /* An initial zero run has an unknown beginning. Ignore its trailing
     * edge, even if the run spans several short DMA fragments. */
    bool low = p->low || (!from && len && !(b[0] & CODE_MASK));
    while (pos < to) {
        /* All non-sync values are >=20. Test four lanes at a time; because each
         * code <=63, subtracting 20 sets a high bit iff some lane was <20. */
        if (low) {
            while (to - pos >= 4 && !word(b + (pos - from))) pos += 4;
        } else {
            while (to - pos >= 4 &&
                   !((word(b + (pos - from)) - UINT32_C(0x14141414)) & UINT32_C(0x80808080)))
                pos += 4;
        }
        if (pos == to) break;
        /* Return the fast path to word alignment after each transition. */
        do {
            uint8_t code = b[pos - from] & CODE_MASK;
            if (!code && !low) {
                if (p->check_kind) {
                    check_row(p, b, from, pos);
                    if (p->check_kind) {
                        p->stats.sync_errors++;
                        p->check_kind = NOT_CHECKED;
                    }
                }
                p->start = pos;
                p->have_start = true;
                low = true;
            } else if (code) {
                if (low && p->have_start) pulse(p, pos - p->start);
                /* Illegal levels are counted over the whole stream. If seen
                 * inside the test patch, check_row also records one mismatch. */
                if (code < 20) ++p->stats.illegal_codes;
                low = false;
            }
            ++pos;
        } while (pos != to && ((pos - from) & 3));
        /* A value mismatch must never skip the remaining pulses in a block. */
        if (p->stats.sync_errors > 32) break;
    }
    if (p->check_kind) check_row(p, b, from, to);
    p->low = low;
    p->pos = to;
}

uint32_t pattern_other_errors(const pattern_stats_t *s)
{
    return s->value_errors - s->black_errors - s->panel_errors - s->exp_errors;
}

bool pattern_values_good(const pattern_stats_t *s)
{
    return !s->value_errors && !s->illegal_codes;
}

bool pattern_good(const pattern_stats_t *s, uint32_t us)
{
    return pattern_values_good(s) && pattern_timing_good(s, us);
}

bool pattern_timing_good(const pattern_stats_t *s, uint32_t us)
{
    if (us < 1000000 || !s->standard || s->sync_errors) return false;
    bool pal = s->standard == SIGNAL_PAL;
    /* Include the unknown acquisition phase and the two partial end fields. */
    uint64_t field_units = (uint64_t)us * (pal ? 50 : 60);
    uint32_t low = (uint32_t)(field_units * 99 / 100000000);
    uint32_t high = (uint32_t)(field_units * 101 / 100000000);
    return s->fields + 2 >= low && s->fields <= high + 2 &&
           s->hsync >= (low - 2) * (pal ? 305 : 253) &&
           s->hsync <= (high + 2) * (pal ? 305 : 254) &&
           s->ramps >= (low - 2) * (pal ? 50 : 40) &&
           s->ramps <= (high + 2) * (pal ? 50 : 40) &&
           s->bars >= (low - 2) * (pal ? 45 : 36) &&
           s->bars <= (high + 2) * (pal ? 45 : 36);
}

const char *pattern_name(signal_t standard)
{
    return standard == SIGNAL_NTSC ? "NTSC" : standard == SIGNAL_PAL ? "PAL" : "--";
}
