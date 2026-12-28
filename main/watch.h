#pragma once

#include "protocol.h"
#include "watch_wire.h"

enum {
    WATCH_HISTORY = 64,
    KEY_WATCH = 0x200, KEY_MONITOR, KEY_HOME, KEY_EDIT, KEY_CANCEL, KEY_SAVE, KEY_DEFAULTS,
    KEY_C5_RESTART, KEY_WF, KEY_PIN = 0x220, KEY_SLOT = 0x230, KEY_CHANNEL = 0x240,
    KEY_WF_PAGE = 0x280, KEY_WF_TUNE = 0x300,
    WF_ROWS = 24, WF_SAVED = 0, WF_ALL = 7, WF_FRESH_MS = 10000, WF_HITS = 3,
    WF_EMPTY = 255
};
typedef enum { WATCH_AUTO, WATCH_MONITOR, WATCH_FIXED, WATCH_WATERFALL } watch_mode_t;
typedef struct {
    uint8_t page, offset, head, used;
    uint8_t row[WF_ROWS][W4_CHANNELS], partial[W4_CHANNELS];
    uint32_t started, elapsed, completed, lines, batches, updated;
} waterfall_t;
typedef struct {
    uint32_t at;
    uint8_t level, hits;
    bool valid;
} watch_reading_t;
typedef enum { WATCH_IDLE, WATCH_SEND, WATCH_LOCK, WATCH_ERROR, WATCH_TIMEOUT } watch_action_t;
typedef enum { CFG_OK, CFG_DEFAULTS, CFG_STORAGE, CFG_INVALID, CFG_SAVED } watch_config_t;
typedef struct {
    uint8_t id[W4_SLOTS], draft[W4_SLOTS], cursor;
    watch_config_t config;
    bool editing;
    bool enabled, pending, tuning, seen, busy;
    watch_mode_t mode;
    int pin, selected, target;
    uint8_t seq, retries, deferrals, eligible, step, level[W4_SLOTS], streak[W4_SLOTS];
    uint8_t history[W4_SLOTS][WATCH_HISTORY];
    uint32_t rounds, retransmits, last_round, interval, deadline, tune_time, started, now;
    uint32_t busy_waits, cooldown[W4_SLOTS], transitions;
    unsigned length;
    char packet[W4_PACKET];
    /* Snapshot the outstanding request, even when a touch changes pages. */
    uint8_t sent[W4_SLOTS];
    bool discard;
    waterfall_t wf;
    /* Same gain for all WATCH4 sweeps. Key by channel ID, never by
     * display position. A tune ACK is not a level observation. */
    watch_reading_t recent[W4_CHANNELS];
} watch_t;

void watch_defaults(uint8_t *id);
int watch_mhz(unsigned id);
void watch_name(unsigned id, char name[3]);
bool watch_valid(const uint8_t *id);
bool watch_configure(watch_t *w, int key);
bool watch_key(int key);
unsigned wf_width(unsigned page);
unsigned wf_channel(const watch_t *w, unsigned column);
uint8_t wf_sample(const waterfall_t *wf, unsigned column, unsigned age);
const watch_reading_t *watch_recent(const watch_t *w, unsigned id);
unsigned watch_channel(const watch_t *w, int slot);
int watch_resume_key(const watch_t *w);
bool watch_choose(watch_t *w, int key);
void watch_begin(watch_t *w, const uint8_t *id, int key);
watch_action_t watch_poll(watch_t *w, uint32_t now, const c5_message_t *message);
bool watch_release(watch_t *w, uint32_t now, bool lock, uint32_t last_frame);
void watch_resume(watch_t *w, uint32_t now);
