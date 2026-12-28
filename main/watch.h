#pragma once

#include "protocol.h"
#include "watch_wire.h"

enum {
    WATCH_HISTORY = 64,
    KEY_WATCH = 0x200, KEY_MONITOR, KEY_HOME, KEY_EDIT, KEY_CANCEL, KEY_SAVE, KEY_DEFAULTS,
    KEY_C5_RESTART, KEY_PIN = 0x220, KEY_SLOT = 0x230, KEY_CHANNEL = 0x240
};
typedef enum { WATCH_AUTO, WATCH_MONITOR, WATCH_FIXED } watch_mode_t;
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
} watch_t;

void watch_defaults(uint8_t *id);
int watch_mhz(unsigned id);
void watch_name(unsigned id, char name[3]);
bool watch_valid(const uint8_t *id);
bool watch_configure(watch_t *w, int key);
bool watch_choose(watch_t *w, int key);
void watch_begin(watch_t *w, const uint8_t *id, int key);
watch_action_t watch_poll(watch_t *w, uint32_t now, const c5_message_t *message);
bool watch_release(watch_t *w, uint32_t now, bool lock, uint32_t last_frame);
void watch_resume(watch_t *w, uint32_t now);
