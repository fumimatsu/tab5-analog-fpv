#pragma once

#include "watch_wire.h"
#include <stdbool.h>
#include <stdint.h>

enum { FLAT_STEPS = 8, PATTERN_STEP = FLAT_STEPS, VIDEO_STEP };
extern const uint8_t expected_code[FLAT_STEPS];
extern const char *const step_name[FLAT_STEPS];

typedef enum {
    C5_NONE, C5_STATUS, C5_FLAT, C5_PATTERN, C5_REFUSED, C5_INVALID, C5_BEAT, C5_OUTPUT,
    C5_LEVEL, C5_MENU_IDLE, C5_WATCH, C5_WATCH_BUSY, C5_WATCH_ERROR
} c5_message_kind_t;

typedef struct {
    c5_message_kind_t kind;
    bool menu, busy, clock_ok, reboot, watch4;
    w4_report_t report;
    int step;
    char version[28], channel[3];
    int freq, signal;
    bool video, live, above_noise;
    char carrier[12], noise[12], gain[12];
    int clipping;
} c5_message_t;

typedef struct {
    char line[512];
    unsigned used, stage;
    bool overflow;
    c5_message_t status;
} c5_parser_t;

/* CDC does not preserve line boundaries. Ignore incomplete boot telemetry. */
bool c5_feed(c5_parser_t *p, uint8_t byte, c5_message_t *result);
bool c5_matches(const c5_message_t *msg, int step);
