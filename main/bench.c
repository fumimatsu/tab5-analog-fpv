#include "bench.h"

#include <string.h>

bool bench_active(const bench_t *b) { return b->phase > IDLE && b->phase < PASSED; }

const char *phase_name(phase_t p)
{
    static const char *const names[] = {
        "READY", "USB HOST", "C5 STATUS", "DAC TEST", "CHECK MENU", "WAIT ACK",
        "SETTLE", "RECEIVE", "FINAL CHECK", "TUNING", "VIDEO SOURCE", "WATCH", "C5 RESTART", "PASS", "FAIL", "STOPPED"
    };
    return names[p];
}

const char *fault_label(fault_t fault)
{
    static const char *const names[] = {
        "", "NO USB", "USB LOST", "USB WRITE", "USB OVERFLOW", "NO STATUS",
        "D10 CONFIG", "C5 REBOOT", "C5 BUSY", "DAC MENU", "STEP ORDER",
        "STEP TIMEOUT", "RX", "DATA WIRING", "RX TIMEOUT", "USB POWER", "INIT",
        "CHANNEL", "C5 SOURCE", "DISPLAY", "C5 WATCH FW", "WATCH LINK", "NO W4 REPLY"
    };
    return names[fault];
}

const char *fault_name(const bench_t *b)
{
    return b->fault == RX_FAULT ? rx_name(b->rx.result) : fault_label(b->fault);
}

bool bench_view(bench_t *b, int key)
{
    if (b->mode == TEST_WIRING || b->phase != MEASURE) return false;
    video_layout_t next;
    switch (key) {
    case 'p': next = VIEW_PANEL; break;
    case 'f': next = VIEW_FIT; break;
    case 'w': next = VIEW_WIDE; break;
    case 'z':
        if (b->layout == VIEW_PANEL) return false;
        next = b->layout == VIEW_WIDE ? VIEW_FIT : VIEW_WIDE;
        break;
    default: return false;
    }
    if (next == b->layout) return false;
    b->layout = next;
    return true;
}

void bench_begin(bench_t *b, uint32_t now)
{
    *b = (bench_t){ .phase = CONNECT, .step = -1, .powered_at = now, .deadline = now + 12000 };
}

int bench_boot_key(const bench_t *b)
{
    /* Called exactly once after input, LCD, host and VBUS checks. */
    return b->phase == IDLE && b->fault == NONE ? KEY_WATCH : 0;
}

void bench_prepare(bench_t *b, int key, const uint8_t *ids, watch_config_t config,
                   uint32_t now, uint32_t off_ms, fault_t recovery_cause)
{
    uint8_t saved[W4_SLOTS];
    memcpy(saved, ids, sizeof(saved));
    bench_begin(b, now);
    if (watch_key(key))
        watch_begin(&b->watch, saved, key);
    else memcpy(b->watch.id, saved, sizeof(saved));
    b->watch.config = config;
    b->watch.now = now;
    b->mode = key == 'S' ? TEST_WIRING : key == 'R' ? VIEW_DAC : VIEW_LIVE;
    if (key == '1' || key == '2') b->target_e = key - '0';
    b->monitor.pair_phase = -1;
    b->recovery_cause = recovery_cause;
    if (off_ms < C5_OFF_MS) {
        b->phase = POWER_WAIT;
        b->deadline = now + (C5_OFF_MS - off_ms);
    }
}

bool bench_can_restart(const bench_t *b)
{
    /* Never replay DAC steps or a command that writes a saved channel. */
    return b->mode == VIEW_LIVE && !b->target_e && b->phase != POWER_WAIT;
}

int bench_restart_key(const bench_t *b, bool manual)
{
    /* Decide only after capture, USB and power shutdown have completed. */
    if (!bench_can_restart(b)) return 0;
    if (manual) {
        if (b->phase != STOPPED || b->fault != NONE) return 0;
    } else {
        if (b->phase != FAILED || b->recovery_cause != NONE) return 0;
        switch (b->fault) {
        case USB_MISSING: case USB_LOST: case USB_TX: case USB_OVERFLOW:
        case STATUS_TIMEOUT: case WATCH_NO_REPLY: case REBOOT_C5:
            break;
        default: return 0;
        }
    }
    if (!b->watch.enabled) return 'L';
    return watch_resume_key(&b->watch);
}

void bench_fail(bench_t *b, fault_t reason)
{
    b->fault = reason;
    b->phase = FAILED;
}

static bool reached(uint32_t now, uint32_t when) { return (int32_t)(now - when) >= 0; }

static action_t next_step(bench_t *b, uint32_t now)
{
    ++b->step;
    b->phase = WAIT_STEP;
    b->deadline = now + 3000;
    return ADVANCE_DAC;
}

/* C5VRX-5 persists each b/c operation. Only an explicit LIVE E1/E2
 * request may tune. Verify the next channel in a new T before moving on. */
static action_t live_status(bench_t *b, uint32_t now)
{
    if (!b->channel[0] || (b->expected[0] && strcmp(b->channel, b->expected))) {
        bench_fail(b, TUNE_FAILED);
        return NO_ACTION;
    }
    if (b->target_e) {
        if (b->target_e < 1 || b->target_e > 2 ||
            (strcmp(b->version, "5.0.633") && strcmp(b->version, W4_VERSION)) ||
            b->tune_steps > 12) {
            bench_fail(b, TUNE_FAILED);
            return NO_ACTION;
        }
        const char bands[] = "RABEFL";
        const char *band = strchr(bands, b->channel[0]);
        if (!band || b->channel[1] < '1' || b->channel[1] > '8') {
            bench_fail(b, TUNE_FAILED);
            return NO_ACTION;
        }
        if (*band != 'E' || b->channel[1] != '0' + b->target_e) {
            bool change_band = *band != 'E';
            b->expected[0] = change_band ? bands[(band - bands + 1) % 6] : *band;
            b->expected[1] = change_band ? b->channel[1] : '1' + (b->channel[1] - '0') % 8;
            ++b->tune_steps;
            b->phase = TUNING;
            b->deadline = now + 1100;
            return change_band ? NEXT_BAND : NEXT_CHANNEL;
        }
        if (b->freq != (b->target_e == 1 ? 5705 : 5685)) {
            bench_fail(b, TUNE_FAILED);
            return NO_ACTION;
        }
    }
    b->phase = VIDEO_SOURCE;
    b->deadline = now + 2500;
    return NO_ACTION;
}

static action_t status(bench_t *b, uint32_t now, const c5_message_t *msg)
{
    if (!b->identified) {
        memcpy(b->version, msg->version, sizeof(b->version));
        b->identified = true;
    } else if (strcmp(b->version, msg->version) != 0) {
        bench_fail(b, USB_LOST);
        return NO_ACTION;
    }
    b->configured = msg->clock_ok;
    memcpy(b->channel, msg->channel, sizeof(b->channel));
    b->freq = msg->freq;
    if (!msg->clock_ok) {
        bench_fail(b, msg->reboot ? REBOOT_C5 : WRONG_CLOCK);
    } else if (msg->busy || (b->phase == IDENTIFY && msg->menu)) {
        /* Wait out the C5 boot splash. Do not take over a user's active menu. */
        if (b->phase != IDENTIFY || reached(now, b->deadline)) bench_fail(b, C5_BUSY);
    } else if (b->phase == IDENTIFY) {
        if (b->watch.enabled) {
            if (!msg->watch4 || strcmp(b->version, W4_VERSION)) {
                bench_fail(b, WATCH_FIRMWARE);
                return NO_ACTION;
            }
            if (b->watch.selected < 0) {
                b->phase = WATCHING;
                return NO_ACTION;
            }
            if (watch_mhz(watch_channel(&b->watch,b->watch.selected)) != b->freq) {
                bench_fail(b, TUNE_FAILED);
                return NO_ACTION;
            }
        }
        if (b->mode == VIEW_LIVE) return live_status(b, now);
        b->phase = OPENING;
        b->owns_menu = true;
        b->deadline = now + 650;
        return ADVANCE_DAC;
    } else if (!msg->menu) {
        bench_fail(b, NOT_IN_MENU);
    } else if (b->phase == CHECK_MENU) {
        if (b->mode == VIEW_DAC) {
            b->phase = VIDEO_SOURCE;
            b->deadline = now + 2500;
            return NO_ACTION;
        }
        return next_step(b, now);
    } else if (b->phase == VERIFY_END) {
        /* The sender's final status is required even if pixels differed. */
        b->stream_verified = true;
        if (!pattern_values_good(&b->rx.pattern)) {
            b->rx.result = RX_VALUES;
            bench_fail(b, RX_FAULT);
        } else b->phase = PASSED;
    }
    return NO_ACTION;
}

static action_t measured(bench_t *b, uint32_t now, const rx_report_t *rx)
{
    b->rx = *rx;
    if (b->mode != TEST_WIRING) {
        if (rx->result == RX_RUNNING) {
            b->deadline = now + 2500;
            if (rx->samples >= SAMPLE_HZ) b->consecutive_failures = 0;
        } else {
            /* An RF change can stop D10. Do not splice the next image onto
             * old data. Keep fault counters even after reacquisition. */
            b->monitor.last_error = rx->result;
            b->monitor.drops += rx->drops;
            b->monitor.bad_eof += rx->bad_eof;
            if (rx->result == RX_DRIVER || rx->result == RX_LAYOUT ||
                rx->result == RX_CANCELLED || ++b->consecutive_failures > 8) {
                bench_fail(b, RX_FAULT);
            } else {
                ++b->monitor.retries;
                b->monitor.locked = false;
                b->phase = SETTLE;
                b->deadline = now + 300;
            }
        }
        return NO_ACTION;
    }
    if (rx->result == RX_RUNNING) return NO_ACTION;
    const bool compare_only = b->step == PATTERN_STEP && rx->result == RX_VALUES &&
                              !pattern_values_good(&rx->pattern);
    if ((!compare_only && rx->result != RX_OK) || !rx->samples || !rx->rings || !rate_ok(rx->avg_hz) ||
        rx->drops || rx->bad_eof || rx->rings * BLOCKS_PER_RING != rx->blocks ||
        rx->samples != (uint64_t)rx->blocks * BLOCK_BYTES) {
        if (rx->result == RX_OK || compare_only) b->rx.result = RX_EOF;
        bench_fail(b, RX_FAULT);
    } else if (b->step < FLAT_STEPS) {
        if (rx->flat.samples != rx->samples || rx->elapsed_us < FLAT_US) {
            b->rx.result = RX_LAYOUT;
            bench_fail(b, RX_FAULT);
            return NO_ACTION;
        }
        b->rows[b->step] = rx->flat;
        b->flat_hz[b->step] = rx->avg_hz;
        b->completed++;
        b->failed_bits |= rx->flat.bad_bits;
        /* Finish all eight rows even if a data wire is swapped or stuck. */
        if (b->completed == FLAT_STEPS && b->failed_bits) bench_fail(b, WIRING);
        else return next_step(b, now);
    } else if (b->completed != FLAT_STEPS || b->failed_bits ||
               rx->elapsed_us < TEST_US || !pattern_timing_good(&rx->pattern, rx->elapsed_us) ||
               !rate_ok(rx->min_hz) || !rate_ok(rx->max_hz) ||
               rx->max_gap_us > MAX_GAP_US || rx->max_age_us > MAX_AGE_US) {
        b->rx.result = RX_NO_PATTERN;
        bench_fail(b, RX_FAULT);
    } else {
        b->phase = VERIFY_END;
        b->status_requested = true;
        b->deadline = now + 3000;
        return ASK_STATUS;
    }
    return NO_ACTION;
}

action_t bench_tick(bench_t *b, uint32_t now, const c5_message_t *msg, const rx_report_t *rx)
{
    if (!bench_active(b)) return NO_ACTION;
    watch_t *w = &b->watch;
    if (w->enabled) w->now = now;
    monitor_stats_t *m = &b->monitor;
    if ((m->rf_count || m->last_beat) && now-m->last_beat > LIVE_RF_TIMEOUT_MS) {
        m->last_beat = m->rf_count = 0;
        m->rf_video = false;
        m->strength = 0;
    }
    if (b->phase == POWER_WAIT) {
        if (!reached(now, b->deadline)) return NO_ACTION;
        b->phase = CONNECT;
        b->powered_at = now;
        b->deadline = now + 12000;
        return POWER_ON_C5;
    }
    if (b->recovery_cause != NONE && now - b->powered_at >= C5_REARM_MS) {
        /* Time alone must not rearm a stuck receiver. Require a recent
         * sweep or a fresh C5 heartbeat with a running sample stream. */
        bool recent = w->mode == WATCH_WATERFALL ?
            w->wf.batches && now - w->wf.updated < 1500 :
            w->rounds && now - w->last_round < 1500;
        if ((b->phase == WATCHING && recent) ||
            (b->phase == MEASURE && b->monitor.last_beat &&
             now - b->monitor.last_beat < 6000 && b->rx.samples >= SAMPLE_HZ))
            b->recovery_cause = NONE;
    }
    if (b->phase == CONNECT) {
        if (b->usb) {
            b->phase = IDENTIFY;
            b->next_poll = now + 1800;
            b->deadline = now + 24000;
        } else if (reached(now, b->deadline)) bench_fail(b, USB_MISSING);
        return NO_ACTION;
    }
    if (!b->usb) { bench_fail(b, USB_LOST); return NO_ACTION; }
    if (b->phase == WATCHING) {
        if (!w->enabled || !b->identified || !b->configured || !watch_valid(w->id) ||
            strcmp(b->version, W4_VERSION) || (msg && msg->kind == C5_REFUSED)) {
            bench_fail(b, WATCH_FAILED);
            return NO_ACTION;
        }
        switch (watch_poll(w, now, msg)) {
        case WATCH_SEND: return SEND_WATCH;
        case WATCH_LOCK:
            /* Confirm the actual RF channel, clock and video source through
             * a fresh T, independent of the temporary tuning ACK. */
            watch_name(watch_channel(w,w->selected), b->expected);
            b->phase = IDENTIFY;
            b->deadline = now + 3000;
            b->next_poll = now + 1200;
            b->status_requested = true;
            return ASK_STATUS;
        case WATCH_TIMEOUT: bench_fail(b, WATCH_NO_REPLY); break;
        case WATCH_ERROR: bench_fail(b, WATCH_FAILED); break;
        default: break;
        }
        return NO_ACTION;
    }
    if (msg) {
        if (msg->kind == C5_REFUSED) { bench_fail(b, C5_BUSY); return NO_ACTION; }
        /* C5VRX-5 closes an idle DAC page itself. The clock can disappear
         * before the USB line arrives. Only that explicit event after a
         * valid preview permits a normal stop, never a lost clock alone. */
        if (msg->kind == C5_MENU_IDLE && b->mode == VIEW_DAC && b->owns_menu &&
            b->step == VIDEO_STEP && (b->phase == MEASURE || b->phase == SETTLE) &&
            b->monitor.displayed) {
            b->owns_menu = false;
            b->monitor.menu_expired = true;
            b->phase = STOPPED;
            return NO_ACTION;
        }
        if (msg->kind == C5_LEVEL && b->mode == VIEW_LIVE && b->phase == MEASURE) {
            b->monitor.last_carrier = msg->above_noise ? now : 0;
        } else if (msg->kind == C5_BEAT && b->mode != TEST_WIRING && b->phase == MEASURE) {
            if (msg->menu != (b->mode == VIEW_DAC) || msg->busy ||
                strcmp(msg->channel, b->channel) || msg->freq != b->freq) {
                bench_fail(b, WRONG_SOURCE);
                return NO_ACTION;
            }
            /* Only distinct, channel-checked reports advance the RF plot.
             * The screen and video loops run much faster than C5 STATUS. */
            if (msg->signal >= 0 && msg->signal <= 100) {
                m->last_beat = now;
                m->strength = msg->signal;
                m->rf_video = msg->video;
                if (m->rf_count == LIVE_RF_SAMPLES) {
                    memmove(m->rf,m->rf+1,LIVE_RF_SAMPLES-1);
                    --m->rf_count;
                }
                m->rf[m->rf_count++] = (uint8_t)msg->signal;
            }
        } else if (msg->kind == C5_OUTPUT && b->phase == VIDEO_SOURCE) {
            if ((b->mode == VIEW_LIVE && !msg->live) || (b->mode == VIEW_DAC && !msg->menu)) {
                bench_fail(b, WRONG_SOURCE);
                return NO_ACTION;
            }
            b->step = VIDEO_STEP;
            b->phase = SETTLE;
            b->deadline = now + 200;
        } else if (msg->kind == C5_STATUS) {
            if (b->status_requested &&
                (b->phase == IDENTIFY || b->phase == CHECK_MENU || b->phase == VERIFY_END)) {
                b->status_requested = false;
                return status(b, now, msg);
            }
        } else if (msg->kind == C5_INVALID || msg->kind == C5_FLAT || msg->kind == C5_PATTERN) {
            /* Z is relative. A retry after a lost ACK would silently shift the sequence. */
            if (b->phase != WAIT_STEP || !c5_matches(msg, b->step)) bench_fail(b, WRONG_STEP);
            else {
                b->phase = SETTLE;
                b->deadline = now + (b->step == PATTERN_STEP ? 350 : 180);
            }
            return NO_ACTION;
        }
    }
    if (b->phase == MEASURE && rx) return measured(b, now, rx);
    if (reached(now, b->deadline)) {
        switch (b->phase) {
        case TUNING:
            b->phase = IDENTIFY;
            b->deadline = now + 3000;
            b->next_poll = now + 1200;
            b->status_requested = true;
            return ASK_STATUS;
        case VIDEO_SOURCE: bench_fail(b, WRONG_SOURCE); break;
        case OPENING:
            b->phase = CHECK_MENU;
            b->status_requested = true;
            b->deadline = now + 3000;
            return ASK_STATUS;
        case IDENTIFY: bench_fail(b, b->identified ? C5_BUSY : STATUS_TIMEOUT); break;
        case VERIFY_END: case CHECK_MENU: bench_fail(b, STATUS_TIMEOUT); break;
        case WAIT_STEP: bench_fail(b, STEP_TIMEOUT); break;
        case SETTLE:
            b->phase = MEASURE;
            b->rx = (rx_report_t){0};
            b->deadline = now + (b->step == PATTERN_STEP ? TEST_US / 1000 + 4000 : 2500);
            return ARM_RX;
        case MEASURE: bench_fail(b, WORKER_TIMEOUT); break;
        default: break;
        }
    } else if (b->phase == IDENTIFY && reached(now, b->next_poll)) {
        b->next_poll = now + 1800;
        b->status_requested = true;
        return ASK_STATUS;
    }
    return NO_ACTION;
}
