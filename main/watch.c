#include "watch.h"

#include <string.h>

void watch_defaults(uint8_t *id)
{
    static const uint8_t preset[] = {25,24,34,36}; /* E2, E1, F3, F5 */
    memcpy(id, preset, sizeof(preset));
}

int watch_mhz(unsigned id)
{
    /* Same band order and centre frequencies as C5VRX-5 main/rf.c. */
    static const uint16_t mhz[W4_CHANNELS] = {
        5658,5695,5732,5769,5806,5843,5880,5917,
        5865,5845,5825,5805,5785,5765,5745,5725,
        5733,5752,5771,5790,5809,5828,5847,5866,
        5705,5685,5665,5645,5885,5905,5925,5945,
        5740,5760,5780,5800,5820,5840,5860,5880,
        5362,5399,5436,5473,5510,5547,5584,5621
    };
    return id < W4_CHANNELS ? mhz[id] : 0;
}

void watch_name(unsigned id, char name[3])
{
    name[0] = id < W4_CHANNELS ? "RABEFL"[id/8] : '-';
    name[1] = id < W4_CHANNELS ? (char)('1' + id%8) : '-';
    name[2] = 0;
}

bool watch_valid(const uint8_t *id)
{
    for (int i = 0; i < W4_SLOTS; ++i) {
        if (!watch_mhz(id[i])) return false;
        for (int j = 0; j < i; ++j)
            if (watch_mhz(id[i]) == watch_mhz(id[j])) return false;
    }
    return true;
}

/* SAVE is the only request returning true. The application commits NVS
 * before it installs the draft. Failed saves stay in the editor. */
bool watch_configure(watch_t *w, int key)
{
    if (!w->editing && key == KEY_EDIT) {
        memcpy(w->draft, w->id, W4_SLOTS);
        w->cursor = 0;
        w->editing = true;
    } else if (w->editing) {
        if (key == KEY_CANCEL) w->editing = false;
        if (key == KEY_DEFAULTS) watch_defaults(w->draft);
        if (key >= KEY_SLOT && key < KEY_SLOT + W4_SLOTS) w->cursor = key - KEY_SLOT;
        if (key >= KEY_CHANNEL && key < KEY_CHANNEL + W4_CHANNELS)
            w->draft[w->cursor] = key - KEY_CHANNEL;
        if (key == KEY_SAVE) return watch_valid(w->draft);
    }
    return false;
}

bool watch_choose(watch_t *w, int key)
{
    if (key == KEY_WATCH) w->mode = WATCH_AUTO;
    else if (key == KEY_MONITOR) w->mode = WATCH_MONITOR;
    else if (key >= KEY_PIN && key < KEY_PIN + W4_SLOTS) {
        w->mode = WATCH_FIXED;
        w->pin = key - KEY_PIN;
    } else return false;
    if (w->mode != WATCH_FIXED) w->pin = -1;
    return true;
}

void watch_begin(watch_t *w, const uint8_t *id, int key)
{
    watch_t state = {.enabled = true, .selected = -1, .pin = -1, .target = -1};
    memcpy(state.id, id, W4_SLOTS);
    *w = state;
    watch_choose(w, key);
}

static int candidate(watch_t *w)
{
    if (w->mode == WATCH_MONITOR) return -1;
    if (w->mode == WATCH_FIXED) return w->pin;
    for (int i = 0; i < W4_SLOTS; ++i)
        if (w->streak[i] >= 2 && !w->cooldown[i]) return i;
    return -1;
}

static void round_complete(watch_t *w, uint32_t now)
{
    for (int i = 0; i < W4_SLOTS; ++i) {
        w->history[i][w->step] = w->level[i];
        if (!(w->eligible & (1u << i))) w->streak[i] = 0;
        else if (w->streak[i] < 2) ++w->streak[i];
    }
    w->step = (w->step+1) % WATCH_HISTORY;
    if (w->rounds) w->interval = now - w->last_round;
    w->last_round = now;
    ++w->rounds;
}

static bool confirm_report(const watch_t *w, const w4_report_t *r)
{
    if (r->count != (w->tuning ? 1 : W4_SLOTS)) return false;
    for (int i = 0; i < r->count; ++i) {
        int ix = w->tuning ? w->target : i;
        if (ix < 0 || ix >= W4_SLOTS || r->item[i].id != w->id[ix] ||
            r->item[i].mhz != watch_mhz(w->id[ix])) return false;
    }
    return true;
}

watch_action_t watch_poll(watch_t *w, uint32_t now, const c5_message_t *m)
{
    w->now = now;
    if (w->pending) {
        if (m && m->kind == C5_WATCH_ERROR) return WATCH_ERROR;
        if (m && m->kind == C5_WATCH_BUSY && !w->busy) {
            w->busy = true;
            w->deadline = now + 500;
        }
        if ((int32_t)(now - w->deadline) >= 0) {
            /* An explicit BUSY means the previous operation did not run.
             * The C5 can run a quick AND a full SPHASE scan. Bound that
             * wait separately from lost replies, even on a counter wrap. */
            if (w->busy) {
                if (w->deferrals >= 16) return WATCH_ERROR;
                ++w->deferrals;
                ++w->busy_waits;
            } else {
                if (w->retries >= 2) return WATCH_TIMEOUT;
                ++w->retries;
                ++w->retransmits;
            }
            /* Only W4 sweep / absolute tune are safe to repeat. */
            if (!w->tuning) memset(w->streak, 0, sizeof(w->streak));
        } else {
            if (w->busy || !m || m->kind != C5_WATCH || m->report.seq != w->seq) return WATCH_IDLE;
            if (!confirm_report(w, &m->report)) return WATCH_ERROR;
            w->pending = false;
            w->retries = w->deferrals = 0;
            if (w->tuning) {
                /* A tap can change the choice while an ACK is in flight. */
                if (candidate(w) == w->target) {
                    w->selected = w->target;
                    w->seen = false;
                    w->started = now;
                    ++w->transitions;
                    return WATCH_LOCK;
                }
            } else {
                w->eligible = 0;
                for (int i = 0; i < W4_SLOTS; ++i) {
                    const w4_item_t *v = &m->report.item[i];
                    w->level[i] = v->level;
                    if (v->confidence >= 20 && v->offset >= -3000 && v->offset <= 3000)
                        w->eligible |= 1u << i;
                }
                round_complete(w, now);
            }
        }
    }
    for (unsigned i = 0; i < W4_SLOTS; ++i)
        if (w->cooldown[i] && (int32_t)(now - w->cooldown[i]) >= 0) w->cooldown[i] = 0;
    w->target = candidate(w);
    w->tuning = w->target >= 0;
    w->seq = (w->seq + 1) % W4_SEQ;
    if (w->tuning) w->tune_time = now;

    w->length = w4_encode(w->packet, w->seq, w->tuning ? w->id+w->target : w->id,
                          w->tuning ? 1 : W4_SLOTS);
    if (!w->length) return WATCH_ERROR;
    w->deadline = now + 1500;
    w->pending = true;
    w->busy = false;
    return WATCH_SEND;
}

bool watch_release(watch_t *w, uint32_t now, bool lock, uint32_t last_frame)
{
    w->now = now;
    if (lock) w->seen = true;
    if (w->mode == WATCH_MONITOR) return true;
    if (w->mode == WATCH_FIXED) return w->pin != w->selected;
    if (lock) return false;
    return w->seen ? now-last_frame >= 420 : now-w->started >= 1350;
}

void watch_resume(watch_t *w, uint32_t now)
{
    /* Give the next confirmed slot a chance after a false candidate.
     * Never suppress a manual tap. Reconfirm the failed slot twice. */
    if (w->selected >= 0) {
        w->streak[w->selected] = 0;
        w->cooldown[w->selected] = now + (w->seen ? 250 : 1800);
    }
    if (w->seen || w->mode == WATCH_MONITOR) memset(w->streak, 0, sizeof(w->streak));
    w->selected = w->target = -1;
    w->tuning = w->pending = w->seen = false;
    w->now = now;
}
