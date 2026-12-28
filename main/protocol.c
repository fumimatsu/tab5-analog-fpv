#include "protocol.h"


#include <string.h>

const uint8_t expected_code[FLAT_STEPS] = {1, 2, 4, 8, 16, 32, 63, 0};
const char *const step_name[FLAT_STEPS] = {"D4", "D5", "D3", "D7", "D8", "D9", "ALL", "NONE"};

static bool starts(const char *line, const char *prefix)
{
    return strncmp(line, prefix, strlen(prefix)) == 0;
}

/* Match complete, unique key=value tokens. Reject malformed or ambiguous
 * clock reports, including e.g. enabled=10 and hz=400000000. */
static bool field(const char *line, const char *key, char *dst, size_t capacity)
{
    size_t n = strlen(key);
    bool found = false;
    for (const char *q = line; *q;) {
        size_t len = strcspn(q, " \t");
        if (len > n && q[n] == '=' && memcmp(key, q, n) == 0) {
            size_t size = len - n - 1;
            if (found || !size || size >= capacity) return false;
            memcpy(dst, q + n + 1, size);
            dst[size] = 0;
            found = true;
        }
        q += len;
        q += strspn(q, " \t");
    }
    return found;
}

static bool number(const char *line, const char *key, int *value)
{
    char buf[12];
    if (!field(line, key, buf, sizeof(buf))) return false;
    const char *q = buf;
    bool neg = *q == '-';
    if (neg) ++q;
    if (!*q || strlen(q) > 9) return false;
    int v = 0;
    while (*q) {
        if (*q < '0' || *q > '9') return false;
        v = v * 10 + (*q++ - '0');
    }
    *value = neg ? -v : v;
    return true;
}

static bool flag(const char *line, const char *key, bool *value)
{
    int n;
    if (!number(line, key, &n) || (n != 0 && n != 1)) return false;
    *value = n == 1;
    return true;
}

static bool station(const char *s, c5_message_t *m)
{
    return field(s, "channel", m->channel, sizeof(m->channel)) &&
           m->channel[0] && strchr("RABEFL", m->channel[0]) &&
           m->channel[1] >= '1' && m->channel[1] <= '8' &&
           number(s, "freq", &m->freq) && m->freq >= 5300 && m->freq <= 6000;
}

static bool parse(c5_parser_t *p, c5_message_t *out)
{
    const char *s = p->line;
    *out = (c5_message_t){0};
    if (starts(s, "C5VRX5 version=")) {
        p->status = (c5_message_t){0};
        p->stage = field(s, "version", p->status.version, sizeof(p->status.version)) ? 1 : 0;
        bool capable = false;
        p->status.watch4 = flag(s, "watch4", &capable) && capable;
    } else if (p->stage && starts(s, "CONTROL channel=")) {
        p->stage = flag(s, "menu", &p->status.menu) && flag(s, "busy", &p->status.busy) ? 2 : 0;
        /* Older DAC-only reports can omit the station. Never tune on one. */
        if (!station(s, &p->status)) {
            p->status.channel[0] = 0;
            p->status.freq = 0;
        }
    } else if (p->stage == 2 && starts(s, "SAMPLE_CLOCK ") && strstr(s, " requested=")) {
        int gpio, hz, bit2;
        bool enabled, requested;
        p->stage = 0;
        if (!flag(s, "enabled", &enabled) || !flag(s, "requested", &requested) ||
            !number(s, "gpio", &gpio) || !number(s, "hz", &hz) ||
            !number(s, "dac_bit2_gpio", &bit2) || !flag(s, "reboot", &p->status.reboot))
            return false;
        p->status.kind = C5_STATUS;
        p->status.clock_ok = enabled && requested && gpio == 10 && hz == 40000000 &&
                             bit2 == 7 && !p->status.reboot;
        *out = p->status;
        return true;
    } else if (!strcmp(s, "W4 refused BUSY") || !strcmp(s, "W4 refused PAUSE")) {
        /* Automatic sampling-phase repair can occupy the RF controller. */
        out->kind = C5_WATCH_BUSY;
        return true;
    } else if (starts(s, "W4 refused")) {
        out->kind = C5_WATCH_ERROR;
        return true;
    } else if (starts(s, "W4S") || starts(s, "W4T")) {
        /* A damaged or truncated reply expires like a missing one. */
        if (!w4_parse(s, strlen(s), &out->report)) return false;
        out->kind = C5_WATCH;
        return true;
    } else if (!strcmp(s, "[MENU] closed after 300 s idle")) {
        out->kind = C5_MENU_IDLE;
        return true;
    } else if (starts(s, "STATUS channel=")) {
        out->kind = C5_BEAT;
        return station(s, out) && flag(s, "video", &out->video) && flag(s, "menu", &out->menu) &&
               flag(s, "busy", &out->busy) && number(s, "signal", &out->signal);
    } else if (starts(s, "RX_LEVEL carrier_dbm=")) {
        out->kind = C5_LEVEL;
        return field(s, "carrier_dbm", out->carrier, sizeof(out->carrier)) &&
               field(s, "noise_dbm", out->noise, sizeof(out->noise)) &&
               field(s, "gains", out->gain, sizeof(out->gain)) &&
               flag(s, "above_noise", &out->above_noise) && number(s, "clipped_pm", &out->clipping);
    } else if (starts(s, "VIDEO_OUTPUT source=")) {
        char source[12];
        if (!field(s, "source", source, sizeof(source))) return false;
        out->kind = C5_OUTPUT;
        out->live = !strcmp(source, "LIVE");
        out->menu = !strcmp(source, "MENU");
        return true;
    } else if (starts(s, "DACTEST step=")) {
        char pad[8];
        int code;
        out->kind = C5_INVALID;
        if (field(s, "step", pad, sizeof(pad)) && number(s, "code", &code)) {
            for (int i = 0; i < FLAT_STEPS; i++) {
                if (code == expected_code[i] && strcmp(pad, step_name[i]) == 0) {
                    out->kind = C5_FLAT;
                    out->step = i;
                    break;
                }
            }
        }
        return true;
    } else if (starts(s, "DACTEST pattern:")) {
        out->kind = C5_PATTERN;
        return true;
    } else if (starts(s, "COMMAND ") && strstr(s, " refused=busy")) {
        out->kind = C5_REFUSED;
        return true;
    }
    return false;
}

bool c5_feed(c5_parser_t *p, uint8_t byte, c5_message_t *result)
{
    if (byte == '\r' || byte == '\n') {
        p->line[p->used] = 0;
        bool emit = !p->overflow && p->used && parse(p, result);
        p->used = 0;
        p->overflow = false;
        return emit;
    }
    if (p->overflow) return false;
    if (p->used == sizeof(p->line) - 1 || !byte) p->overflow = true;
    else p->line[p->used++] = (char)byte;
    return false;
}

bool c5_matches(const c5_message_t *msg, int step)
{
    if (step == PATTERN_STEP) return msg->kind == C5_PATTERN;
    return step >= 0 && step < FLAT_STEPS && msg->kind == C5_FLAT && msg->step == step;
}
