#pragma once

#include <stdbool.h>
#include <stdint.h>

/* A complete decimal request fits a single USB packet. Apart from ':' and
 * LF only digits go over the wire, so a truncated packet cannot trigger a
 * C5VRX menu, calibration, persistent retune or download-mode hotkey.
 * :<count><seq:2><id:2>...<mod97:2> LF. Channels use R A B E F L order. */
enum { W4_SLOTS = 4, W4_CHANNELS = 48, W4_PACKET = 16, W4_SEQ = 32 };
#define W4_COMMAND UINT32_C(0x40000000)
#define W4_SWEEP   UINT32_C(0x20000000)
#define W4_VERSION "5.0.633-watch.3"

static inline unsigned w4_checksum(const char *p, unsigned n)
{
    unsigned value = 0;
    for (unsigned i = 0; i < n; ++i) value = (10*value + (unsigned)(p[i]-'0')) % 97;
    return value;
}

static inline void w4_decimal(char *p, unsigned n)
{
    p[0] = (char)('0' + n/10);
    p[1] = (char)('0' + n%10);
}

static inline unsigned w4_encode(char *dst, unsigned seq, const uint8_t *ids, unsigned count)
{
    if (seq >= W4_SEQ || (count != 1 && count != W4_SLOTS)) return 0;
    dst[0] = ':';
    dst[1] = (char)('0' + count);
    w4_decimal(dst+2, seq);
    unsigned at = 4;
    for (unsigned i = 0; i < count; ++i, at += 2) {
        if (ids[i] >= W4_CHANNELS) return 0;
        w4_decimal(dst+at, ids[i]);
    }
    w4_decimal(dst+at, w4_checksum(dst+1, at-1));
    dst[at+2] = '\n';
    dst[at+3] = 0;
    return at+3;
}

static inline unsigned w4_value(const char *p)
{
    return 10u*(p[0]-'0') + (p[1]-'0');
}

/* Decode everything between ':' and LF. One integer goes through the
 * existing C5 control task queue, so RF operations remain serialised. */
static inline int w4_decode(const char *p, unsigned n)
{
    if (n != 7 && n != 13) return 0;
    for (unsigned i = 0; i < n; ++i) if (p[i] < '0' || p[i] > '9') return 0;
    unsigned seq = w4_value(p+1), count = n == 7 ? 1 : W4_SLOTS;
    if ((unsigned)(p[0]-'0') != count || seq >= W4_SEQ ||
        w4_checksum(p, n-2) != w4_value(p+n-2)) return 0;
    unsigned word = W4_COMMAND | (count == W4_SLOTS ? W4_SWEEP : 0) | (seq << 24);
    for (unsigned i = 0; i < count; ++i) {
        unsigned id = w4_value(p+3+2*i);
        if (id >= W4_CHANNELS) return 0;
        word |= id << (6*i);
    }
    return (int)word;
}

/* One entire reply, including CRLF, fits a single 64-byte USB transfer.
 * W4S / W4T, 2 hex digits for seq, 4 / 1 ordered observations, checksum.
 * A line with missing data must never update even one history trace. */
enum { W4_RECORD = 13, W4_REPLY = 3 + 2 + W4_SLOTS * W4_RECORD + 2 + 1 };
typedef struct {
    uint16_t mhz;
    int16_t offset;   /* kHz */
    uint8_t id, level, confidence;
} w4_item_t;
typedef struct {
    uint8_t seq, count;
    w4_item_t item[W4_SLOTS];
} w4_report_t;

static inline void w4_hex(char *p, unsigned value, unsigned n)
{
    while (n) {
        p[--n] = "0123456789ABCDEF"[value & 15];
        value >>= 4;
    }
}

static inline unsigned w4_read_hex(const char *p, unsigned n)
{
    unsigned v = 0;
    while (n--) {
        char c = *p++;
        v = 16*v + (unsigned)(c <= '9' ? c-'0' : c-'A'+10);
    }
    return v;
}

static inline unsigned w4_check_reply(const char *p, unsigned n)
{
    unsigned v = 0;
    for (unsigned i = 0; i < n; ++i) v = (v*31 + (uint8_t)p[i]) % 251;
    return v;
}

static inline bool w4_format(char *dst, const w4_report_t *r)
{
    if (r->seq >= W4_SEQ || (r->count != 1 && r->count != W4_SLOTS)) return false;
    dst[0] = 'W'; dst[1] = '4'; dst[2] = r->count == 1 ? 'T' : 'S';
    w4_hex(dst+3, r->seq, 2);
    unsigned n = 5;
    for (unsigned k = 0; k < r->count; ++k, n += W4_RECORD) {
        const w4_item_t *v = &r->item[k];
        if (v->id >= W4_CHANNELS || v->mhz < 5000 || v->mhz >= 6000 ||
            v->level > 100 || v->confidence > 100) return false;
        w4_hex(dst+n, v->id, 2);
        w4_hex(dst+n+2, v->mhz - 5000, 3);
        w4_hex(dst+n+5, v->level, 2);
        w4_hex(dst+n+7, v->confidence, 2);
        w4_hex(dst+n+9, (unsigned)(v->offset + 32768), 4);
    }
    w4_hex(dst+n, w4_check_reply(dst,n), 2);
    dst[n+2] = 0;
    return true;
}

static inline bool w4_parse(const char *p, unsigned n, w4_report_t *r)
{
    if (n < 5 || p[0] != 'W' || p[1] != '4' || (p[2] != 'T' && p[2] != 'S')) return false;
    unsigned count = p[2] == 'T' ? 1 : W4_SLOTS;
    if (n != 7 + count*W4_RECORD) return false;
    for (unsigned i = 3; i < n; ++i)
        if (!(p[i] >= '0' && p[i] <= '9') && !(p[i] >= 'A' && p[i] <= 'F')) return false;
    if (w4_check_reply(p,n-2) != w4_read_hex(p+n-2,2)) return false;
    r->seq = (uint8_t)w4_read_hex(p+3,2);
    r->count = (uint8_t)count;
    if (r->seq >= W4_SEQ) return false;
    p += 5;
    for (unsigned k = 0; k < count; ++k, p += W4_RECORD) {
        w4_item_t *v = &r->item[k];
        v->id = (uint8_t)w4_read_hex(p,2);
        v->mhz = (uint16_t)(5000 + w4_read_hex(p+2,3));
        v->level = (uint8_t)w4_read_hex(p+5,2);
        v->confidence = (uint8_t)w4_read_hex(p+7,2);
        v->offset = (int16_t)((int)w4_read_hex(p+9,4) - 32768);
        if (v->id >= W4_CHANNELS || v->mhz >= 6000 || v->level > 100 ||
            v->confidence > 100) return false;
    }
    return true;
}
