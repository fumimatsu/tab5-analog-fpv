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

unsigned wf_width(unsigned page)
{
    return page == WF_SAVED ? W4_SLOTS : page == WF_ALL ? W4_CHANNELS : 8;
}

unsigned wf_channel(const watch_t *w, unsigned column)
{
    unsigned page = w->wf.page;
    if (page > WF_ALL || column >= wf_width(page)) return W4_CHANNELS;
    if (page == WF_SAVED) return w->id[column];
    return page == WF_ALL ? column : (page-1)*8 + column;
}

/* Age zero means the newest actual measurement of this column. ALL
 * scrolls each group as soon as its own reply arrives. The ring still
 * contains only complete sweeps, so a tune can discard a partial row. */
uint8_t wf_sample(const waterfall_t *wf, unsigned column, unsigned age)
{
    if (age >= WF_ROWS || column >= wf_width(wf->page)) return WF_EMPTY;
    if (wf->page == WF_ALL && column < wf->offset) {
        if (!age) return wf->partial[column];
        --age;
    }
    if (age >= wf->used) return WF_EMPTY;
    return wf->row[(wf->head+WF_ROWS-1-age)%WF_ROWS][column];
}

const watch_reading_t *watch_recent(const watch_t *w, unsigned id)
{
    if (id >= W4_CHANNELS) return NULL;
    const watch_reading_t *v = &w->recent[id];
    return v->valid && w->now-v->at <= WF_FRESH_MS ? v : NULL;
}

static bool video_candidate(const w4_item_t *item)
{
    return item->confidence >= 20 && item->offset >= -3000 && item->offset <= 3000;
}

static void remember_sweep(watch_t *w, const w4_report_t *r)
{
    for (unsigned i=0; i<W4_SLOTS; ++i) {
        const w4_item_t *item = &r->item[i];
        const watch_reading_t *last = watch_recent(w,item->id);
        unsigned hits = last ? last->hits : 0;
        hits = !video_candidate(item) ? 0 : hits < WF_HITS ? hits+1 : WF_HITS;
        w->recent[item->id] = (watch_reading_t){
            .at=w->now, .level=item->level, .hits=hits, .valid=true
        };
    }
}

/* Slots 0..3 always refer to NVS. A waterfall tune retains its absolute
 * channel until RX stops, even if the user changes pages mid-command. */
unsigned watch_channel(const watch_t *w, int slot)
{
    if (slot < 0 || slot >= W4_SLOTS + W4_CHANNELS) return W4_CHANNELS;
    return slot < W4_SLOTS ? w->id[slot] : slot-W4_SLOTS;
}

static bool wf_tune_key(int key)
{
    int v = key - KEY_WF_TUNE;
    return v >= 0 && v / W4_CHANNELS <= WF_ALL &&
           (unsigned)(v % W4_CHANNELS) < wf_width(v / W4_CHANNELS);
}

bool watch_key(int key)
{
    return key == KEY_WATCH || key == KEY_MONITOR || key == KEY_WF ||
        (key >= KEY_PIN && key < KEY_PIN+W4_SLOTS) ||
        (key >= KEY_WF_PAGE && key <= KEY_WF_PAGE+WF_ALL) || wf_tune_key(key);
}

int watch_resume_key(const watch_t *w)
{
    if (w->mode == WATCH_WATERFALL) {
        if (w->pin < 0) return KEY_WF_PAGE + w->wf.page;
        for (unsigned col=0; col<wf_width(w->wf.page); ++col)
            if (wf_channel(w,col) == watch_channel(w,w->pin))
                return KEY_WF_TUNE + w->wf.page*W4_CHANNELS + (int)col;
        return 0;
    }
    if (w->mode == WATCH_FIXED)
        return w->pin >= 0 && w->pin < W4_SLOTS ? KEY_PIN+w->pin : 0;
    return w->mode == WATCH_MONITOR ? KEY_MONITOR : KEY_WATCH;
}

bool watch_choose(watch_t *w, int key)
{
    if (!watch_key(key)) return false;
    bool was_wf = w->mode == WATCH_WATERFALL;
    unsigned page = w->wf.page;
    /* Re-tapping the active filter must not keep an ALL sweep from
     * completing. KEY_WF while pinned still means return to the scan. */
    if (was_wf && w->pin < 0 && (key==KEY_WF || key==KEY_WF_PAGE+(int)page)) return true;
    int pin = -1;
    if (key == KEY_WATCH) w->mode = WATCH_AUTO;
    else if (key == KEY_MONITOR) w->mode = WATCH_MONITOR;
    else if (key >= KEY_PIN && key < KEY_PIN + W4_SLOTS) {
        w->mode = WATCH_FIXED;
        pin = key - KEY_PIN;
    } else {
        w->mode = WATCH_WATERFALL;
        if (key >= KEY_WF_TUNE) page = (key-KEY_WF_TUNE)/W4_CHANNELS;
        else if (key >= KEY_WF_PAGE) page = key-KEY_WF_PAGE;
        if (!was_wf || page != w->wf.page) {
            memset(&w->wf,0,sizeof(w->wf));
            w->wf.page = page;
        }
        if (key >= KEY_WF_TUNE)
            pin = W4_SLOTS + wf_channel(w,(key-KEY_WF_TUNE)%W4_CHANNELS);
    }
    if (was_wf || w->mode == WATCH_WATERFALL) {
        /* Drain the outstanding USB command before reusing the link. Never
         * splice different bands or a pre-video fragment into a new row. */
        w->discard = w->pending;
        w->wf.offset = 0;
        memset(w->streak,0,sizeof(w->streak));
    }
    w->pin = pin;
    return true;
}

void watch_begin(watch_t *w, const uint8_t *id, int key)
{
    uint8_t saved[W4_SLOTS];
    memcpy(saved,id,sizeof(saved));
    memset(w,0,sizeof(*w));
    w->enabled = true;
    w->selected = w->pin = w->target = -1;
    memcpy(w->id,saved,sizeof(saved));
    watch_choose(w, key);
}

static int candidate(watch_t *w)
{
    if (w->mode == WATCH_MONITOR) return -1;
    if (w->mode == WATCH_FIXED || w->mode == WATCH_WATERFALL) return w->pin;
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

static void waterfall_append(waterfall_t *wf, const w4_report_t *r, uint32_t now)
{
    for (int i=0; i<W4_SLOTS; ++i) wf->partial[wf->offset++] = r->item[i].level;
    wf->updated = now;
    ++wf->batches;
    if (wf->offset < wf_width(wf->page)) return;
    memcpy(wf->row[wf->head],wf->partial,wf->offset);
    wf->head = (wf->head+1)%WF_ROWS;
    if (wf->used < WF_ROWS) ++wf->used;
    wf->offset = 0;
    wf->elapsed = now-wf->started;
    wf->completed = now;
    ++wf->lines;
}

static bool confirm_report(const watch_t *w, const w4_report_t *r)
{
    if (r->count != (w->tuning ? 1 : W4_SLOTS)) return false;
    for (int i = 0; i < r->count; ++i) {
        if (r->item[i].id >= W4_CHANNELS || r->item[i].id != w->sent[i] ||
            r->item[i].level > 100 || r->item[i].confidence > 100 ||
            r->item[i].mhz != watch_mhz(w->sent[i])) return false;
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
        if ((int32_t)(now - w->deadline) >= 0 && w->discard) {
            /* Don't retry a command the operator has superseded. */
            w->pending = false;
        } else if ((int32_t)(now - w->deadline) >= 0) {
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
            if (!w->discard && !w->tuning) remember_sweep(w,&m->report);
            if (w->discard) {
                /* Matched a previous page. No change to history or RF lock. */
            } else if (w->tuning) {
                /* A tap can change the choice while an ACK is in flight. */
                if (candidate(w) == w->target) {
                    /* Don't carry live-looking highlights or consecutive
                     * detections across a pause for video. Keep history. */
                    memset(w->recent,0,sizeof(w->recent));
                    w->selected = w->target;
                    w->seen = false;
                    w->started = now;
                    ++w->transitions;
                    return WATCH_LOCK;
                }
            } else if (w->mode == WATCH_WATERFALL) {
                waterfall_append(&w->wf,&m->report,now);
            } else {
                w->eligible = 0;
                for (int i = 0; i < W4_SLOTS; ++i) {
                    const w4_item_t *v = &m->report.item[i];
                    w->level[i] = v->level;
                    if (video_candidate(v))
                        w->eligible |= 1u << i;
                }
                round_complete(w, now);
            }
        }
    }
    if (w->discard) {
        w->discard = false;
        w->retries = w->deferrals = 0;
    }
    for (unsigned i = 0; i < W4_SLOTS; ++i)
        if (w->cooldown[i] && (int32_t)(now - w->cooldown[i]) >= 0) w->cooldown[i] = 0;
    w->target = candidate(w);
    w->tuning = w->target >= 0;
    w->seq = (w->seq + 1) % W4_SEQ;
    if (w->tuning) w->tune_time = now;

    if (w->tuning) w->sent[0] = watch_channel(w,w->target);
    else if (w->mode == WATCH_WATERFALL) {
        if (!w->wf.offset && !w->retries && !w->deferrals) w->wf.started = now;
        for (int i=0; i<W4_SLOTS; ++i) w->sent[i] = wf_channel(w,w->wf.offset+i);
    } else memcpy(w->sent,w->id,sizeof(w->sent));
    w->length = w4_encode(w->packet,w->seq,w->sent,w->tuning ? 1 : W4_SLOTS);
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
    if (w->mode == WATCH_WATERFALL) return w->pin != w->selected;
    if (w->selected >= W4_SLOTS) return true;
    if (w->mode == WATCH_FIXED) return w->pin != w->selected;
    if (lock) return false;
    return w->seen ? now-last_frame >= 420 : now-w->started >= 1350;
}

void watch_resume(watch_t *w, uint32_t now)
{
    /* Give the next confirmed slot a chance after a false candidate.
     * Never suppress a manual tap. Reconfirm the failed slot twice. */
    if (w->selected >= 0 && w->selected < W4_SLOTS) {
        w->streak[w->selected] = 0;
        w->cooldown[w->selected] = now + (w->seen ? 250 : 1800);
    }
    if (w->seen || w->mode == WATCH_MONITOR) memset(w->streak, 0, sizeof(w->streak));
    w->selected = w->target = -1;
    w->tuning = w->pending = w->seen = false;
    w->now = now;
}
