#include "stream.h"
#include "chroma.h"
#ifdef ESP_PLATFORM
#include "video_pie.h"
#endif

#include <stdatomic.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_attr.h"

/* Each slot is one PARLIO revolution. Mirror one line only at wrap.
 * Copying a complete 44 ms window here would periodically saturate the
 * bus while the 1280x720 PPA output and LCD scan run concurrently. */
enum { SLOTS = 256, PREFIX = VIDEO_TOTAL / VIDEO_CHUNK - 1,
       HISTORY = SLOTS * VIDEO_CHUNK, OVERLAP = 384 };
_Static_assert(VIDEO_TOTAL % VIDEO_CHUNK == 0, "whole history chunks");
_Static_assert(PREFIX < SLOTS - 1 && !(SLOTS & (SLOTS - 1)), "ring size");

typedef struct {
    _Alignas(128) uint8_t data[HISTORY + OVERLAP];
    _Alignas(128) uint8_t wide[2 * (HISTORY + OVERLAP)];
    _Alignas(128) uint8_t pixels[2][VIDEO_YUV420];
    _Alignas(128) uint8_t wave[VIDEO_TOTAL];
    _Alignas(128) uint8_t wave10[VIDEO_TOTAL * 2];

    uint8_t grey[VIDEO_PIXELS];
} workspace_t;

typedef struct {
    atomic_uint busy;
    unsigned seq;
    bool valid;
    pair_stats_t pairs;
} slot_t;

/* A short SPSC queue isolates the 96 us descriptor deadline from all
 * external RAM traffic, including PSRAM copies made by the decoder. */
enum { STAGES = 5 };
typedef struct {
    _Alignas(128) uint8_t data[VIDEO_CHUNK];
    _Alignas(128) uint8_t wide[VIDEO_CHUNK * 2];
    pair_stats_t pairs;
} staging_t;
static staging_t *stage[STAGES];
static atomic_uint produced, released;
static workspace_t *pool;
static video_scratch_t *decode;
/* Keep the carrier table, line pair and colour accumulators internal while
 * the PPA and the ring writer are both accessing external RAM. */
static chroma_work_t chroma;
static video_filter_t filter;
static slot_t slots[SLOTS];
static atomic_uint latest;

static unsigned at, generation, last_seq, image, good;
static unsigned write_stage, read_stage, peak;
static uint32_t last_field, next_due;
static bool tracking;
static unsigned held_size, held_score;
/* Queue just the selected slot range. Copy one 5 MS/s chunk per producer
 * publication, finishing long before any source slot can wrap. The app
 * publishes requests. Only the transfer worker advances the cursor while
 * DMA is running. STOP and reset drain the remainder with DMA idle. */
_Static_assert(4 * (PREFIX+1) < SLOTS && PREFIX < 255, "capture copy budget");
static atomic_uint snapshot;
static unsigned snap_off, snap_size, snap_at;
static bool copy_step(void);
static uint32_t fps_time, fps_count;
static signal_t candidate;

bool stream_init(void)
{
    if (!pool)
        pool = heap_caps_aligned_alloc(128, sizeof(*pool), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!decode)
        decode = heap_caps_aligned_alloc(128, (sizeof(*decode) + 127u) & ~127u,
                                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!pool || !decode) return false;
    /* Allocate each stage separately. The LP RAM also satisfies INTERNAL
     * but cannot provide the bus bandwidth needed at 40 MS/s. */
    for (unsigned i = 0; i < STAGES; ++i) {
        if (!stage[i])
            stage[i] = heap_caps_aligned_alloc(128, sizeof(staging_t),
                                               MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT | MALLOC_CAP_DMA);
        if (!stage[i]) return false;
    }

    if (!chroma_init(&chroma)) return false;
    atomic_store(&snapshot, 0);
    snap_at = snap_size = 0;
    held_size = held_score = 0;
    return true;
}

void stream_reset(void)
{
    /* A DMA retry must not discard the best capture of this session. */
    while (copy_step()) {}
    for (unsigned i = 0; i < SLOTS; ++i) {
        atomic_store(&slots[i].busy, 0);
        slots[i].valid = false;
    }
    atomic_store(&latest, 0);
    atomic_store(&produced, 0);
    atomic_store(&released, 0);
    generation = last_seq = good = at = fps_time = 0;
    write_stage = read_stage = peak = 0;
    next_due = VIDEO_SEARCH;
    tracking = false;
    filter = (video_filter_t){0};
    candidate = SIGNAL_UNKNOWN;
}

unsigned stream_peak(void) { return peak; }

unsigned stream_depth(void)
{
    /* Sample released first so a concurrent publication can only
     * overestimate the backlog. The consumer rechecks under its lock. */
    unsigned done = atomic_load_explicit(&released, memory_order_acquire);
    return atomic_load_explicit(&produced, memory_order_acquire) - done;
}

stream_result_t IRAM_ATTR stream_feed(const uint8_t *raw)
{
    unsigned pos = write_stage;
    if (!at && generation - atomic_load_explicit(&released, memory_order_acquire) >= STAGES)
        return STREAM_FULL;
    video_filter_block(&filter, raw, stage[pos]->data + at, stage[pos]->wide + 2 * at);
    at += VIDEO_STRIDE;
    if (at < VIDEO_CHUNK) return STREAM_PART;
    stage[pos]->pairs = filter.pairs;
    filter.pairs = (pair_stats_t){0};
    at = 0;
    /* Separate cursors keep the five-slot ring continuous when the
     * 32-bit publication counter wraps. */
    if (++write_stage == STAGES) write_stage = 0;
    unsigned depth = ++generation - atomic_load_explicit(&released, memory_order_acquire);
    if (depth > peak) peak = depth;
    atomic_store_explicit(&produced, generation, memory_order_release);
    return STREAM_READY;
}

void stream_transfer(void)
{
    unsigned seq = atomic_load_explicit(&released, memory_order_relaxed);
    while (seq != atomic_load_explicit(&produced, memory_order_acquire)) {
        unsigned pos = read_stage;
        unsigned i = seq & (SLOTS - 1);
        slot_t *s = slots + i;
        if (!atomic_exchange_explicit(&s->busy, 1, memory_order_acquire)) {
            const uint8_t *data = stage[pos]->data, *wide = stage[pos]->wide;
            unsigned off = i * VIDEO_CHUNK;
#ifdef ESP_PLATFORM
            _Static_assert(VIDEO_CHUNK % 128 == 0, "PIE stream alignment");
            video_pie_copy128(pool->data + off, data, VIDEO_CHUNK);
            video_pie_copy128(pool->wide + 2 * off, wide, 2 * VIDEO_CHUNK);
#else
            memcpy(pool->data + off, data, VIDEO_CHUNK);
            memcpy(pool->wide + 2 * off, wide, 2 * VIDEO_CHUNK);
#endif
            if (i == 0) {
                memcpy(pool->data + HISTORY, data, OVERLAP);
                memcpy(pool->wide + 2 * HISTORY, wide, OVERLAP * 2);
            }
            s->seq = seq + 1;
            s->valid = true;
            s->pairs = stage[pos]->pairs;
            atomic_store_explicit(&s->busy, 0, memory_order_release);
            atomic_store_explicit(&latest, seq + 1, memory_order_release);
        }
        if (++read_stage == STAGES) read_stage = 0;
        atomic_store_explicit(&released, ++seq, memory_order_release);
        copy_step();
    }
}

static uint32_t period(signal_t standard)
{
    return standard == SIGNAL_PAL ? 100000 : 83417;
}

static bool copy_step(void)
{
    unsigned req = atomic_exchange_explicit(&snapshot, 0, memory_order_acquire);
    if (req) {
        snap_at = 0;
        snap_off = (req >> 8) * VIDEO_CHUNK;
        snap_size = (req & 255) * VIDEO_CHUNK;
    }
    if (snap_at >= 3 * snap_size) return false;
    unsigned off = snap_at < snap_size ? snap_at : snap_at - snap_size;
    const uint8_t *in = snap_at < snap_size ?
        pool->data + (snap_off + off) % HISTORY :
        pool->wide + (2 * snap_off + off) % (2 * HISTORY);
    uint8_t *out = snap_at < snap_size ? pool->wave : pool->wave10;
    static _Alignas(128) uint8_t part[VIDEO_CHUNK / 4];
    for (unsigned i = 0; i < VIDEO_CHUNK; i += sizeof(part)) {
        memcpy(part, in + i, sizeof(part));
        memcpy(out + off + i, part, sizeof(part));
    }
    snap_at += VIDEO_CHUNK;
    return true;
}

bool stream_update(bench_t *b, uint32_t now)
{
    monitor_stats_t *m = &b->monitor;
    if (m->locked && now - m->last_frame > 220) {
        m->locked = false;
        ++m->lost;
        good = 0;
        tracking = false;
        candidate = SIGNAL_UNKNOWN;
    }
    if (!fps_time || now - fps_time >= 1000) {
        if (fps_time) m->fps10 = (m->displayed - fps_count) * 10000u / (now - fps_time);
        fps_count = m->displayed;
        fps_time = now;
    }
    unsigned seq = atomic_load_explicit(&latest, memory_order_acquire);
    uint32_t end = seq * VIDEO_CHUNK;
    if (seq == last_seq || (int32_t)(end - next_due) < 0) return false;
    unsigned i = (seq - 1) & (SLOTS - 1);
    unsigned taken = 0;
    while (taken <= PREFIX) {
        slot_t *s = &slots[(i - taken) & (SLOTS - 1)];
        if (atomic_exchange_explicit(&s->busy, 1, memory_order_acquire)) break;
        if (!s->valid || s->seq != seq - taken) {
            atomic_store_explicit(&s->busy, 0, memory_order_release);
            break;
        }
        ++taken;
    }
    if (!taken) return false;
    unsigned count = taken * VIDEO_CHUNK;
    unsigned off = ((i + 1 - taken) & (SLOTS - 1)) * VIDEO_CHUNK;
    m->skipped += (end - next_due) / (tracking ? period(candidate) : VIDEO_SEARCH);
    next_due = end + VIDEO_SEARCH;
    last_seq = seq;
    m->windows++;
    m->pairs = (pair_stats_t){0};
    unsigned lookback = candidate == SIGNAL_PAL ? 13 : 11;
    for (unsigned j = 0; j < taken && j < lookback; ++j) {
        const pair_stats_t *p = &slots[(i-j) & (SLOTS-1)].pairs;
        m->pairs.trials += p->trials;
        m->pairs.even += p->even;
        m->pairs.odd += p->odd;
        m->pairs.even_bits |= p->even_bits;
        m->pairs.odd_bits |= p->odd_bits;
    }
    m->pair_phase = video_pair_phase(&m->pairs);
    /* In lock, start ten lines ahead of the next expected V train. The
     * decoder still verifies V, H, row count, sync depth and blanking on
     * each field. Search the entire history after any rejected window. */
    unsigned span = count;
    if (tracking) {
        unsigned interval = period(candidate);
        unsigned age = end - (last_field + interval);
        /* After a late frame, search the newest complete field. Keep a
         * margin for half-line phase and the last row's guard samples. */
        if (age >= 2 * interval + 384 && age < VIDEO_TOTAL)
            age -= interval;
        unsigned predicted = age + 3200;
        if (predicted >= 82000 && predicted < span) span = predicted & ~3u;
    }
    unsigned start = (off + count - span) % HISTORY;
    video_view_t grey = {pool->data, start, HISTORY};
    video_view_t wide = {pool->wide, start * 2, HISTORY * 2};
    bool valid = tracking && video_track_view(decode, grey, span, &m->signal);
    if (!valid) valid = video_sync_view(decode, grey, span, &m->signal);
    bool usable = valid && (b->mode != VIEW_LIVE || m->pair_phase >= 0);
    if (usable)
        video_render_field(&chroma, decode->row10, wide, pool->pixels[image ^ 1], &m->signal);
    /* Prefer a complete field. If sync was never acquired, retain the
     * window with the most line-spaced edges during an observed carrier.
     * This is diagnostic only: the threshold for display is unchanged. */
    unsigned periodic = 0;
    for (unsigned i = 1; i < m->signal.h; ++i) {
        unsigned gap = decode->edges[i] - decode->edges[i-1];
        if (gap >= 308 && gap <= 329) ++periodic;
    }
    unsigned score = periodic + (count == VIDEO_TOTAL ? 1024 : 0);
    if (m->last_carrier && now - m->last_carrier <= 3500) score += 2048;
    if (m->last_beat && m->rf_video) score += 4096;
    /* Once a complete field is saved, improve only for a confirmed
     * lock or a reliable burst. Changing edge counts alone must not
     * repeatedly schedule a large PSRAM copy. */
    if (usable) score = 8192 + (count == VIDEO_TOTAL) + 2*(good >= 2) +
                        4*m->signal.color + 8*(m->signal.color && m->signal.coherence >= 65);
    if (!held_size || score > held_score) {
        atomic_store_explicit(&snapshot, ((off / VIDEO_CHUNK) << 8) | taken, memory_order_release);
        held_size = count;
        held_score = score;
        m->wave_window = m->windows;
    }
    while (taken) {
        --taken;
        atomic_store_explicit(&slots[(i - taken) & (SLOTS - 1)].busy, 0, memory_order_release);
    }
    if (!usable) {
        good = 0;
        tracking = false;
        return false;
    }
    /* A window can contain a field already shown (especially for PAL).
     * Use the source sample clock, independent of scheduler jitter. Only
     * differences matter, so a 32-bit sample counter may wrap. */
    uint32_t field = end - span + m->signal.field_start;
    if (candidate == m->signal.standard) {
        uint32_t step = period(candidate);
        int32_t elapsed = (int32_t)(field - last_field);
        if (elapsed < (int32_t)(step / 2)) {
            ++m->repeats;
            return false;
        }
        if (m->locked) m->missed += (elapsed + step / 2) / step - 1;
    } else {
        candidate = m->signal.standard;
        good = 0;
    }
    /* Consume the next field as soon as it fits, rather than letting a
     * free-running window beat against the source by nearly one field. */
    next_due = field + 2 * period(candidate) + 384;
    tracking = true;
    last_field = field;
    if (!m->locked && ++good < 2) return false;
    m->locked = true;
    m->decoded++;
    m->frame_color = m->signal.color;
    if (m->frame_color) ++m->colors;
    m->last_frame = now;
    image ^= 1;
    return true;
}

const uint8_t *stream_source(void) { return pool->pixels[image]; }

const uint8_t *stream_image(void)
{
    video_unpack(pool->grey, stream_source());
    return pool->grey;
}

const uint8_t *stream_wave(unsigned *count)
{
    while (copy_step()) {}
    *count = held_size;
    return held_size ? pool->wave : NULL;
}

const uint8_t *stream_wave10(unsigned *count)
{
    while (copy_step()) {}
    *count = held_size * 2;
    return held_size ? pool->wave10 : NULL;
}
