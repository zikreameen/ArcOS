/* Station configuration: defaults, validation and the console's "WX SET key value" setters. */
#include <arc/wx.h>
#include <arc/lib/string.h>

void wx_cfg_defaults(wx_cfg_t *c)
{
    memset(c, 0, sizeof(*c));
    c->version = WX_CFG_VERSION;
    memcpy(c->name, "QAWFC Tower", 12);
    wx_thresholds_defaults(&c->thr);
    c->sample_s = 10u;
    c->hist_s = 900u;
    c->mode = (uint32_t)WX_MODE_NORMAL;
    c->features = WX_FEAT_BUZZER | WX_FEAT_LED;
    c->led_pin = -1;
    c->buzzer_pin = -1;
}

static bool text_ok(const char *s, size_t cap)
{
    size_t n = 0u;

    while (n < cap && s[n] != '\0') {
        if ((uint8_t)s[n] < 0x20u || (uint8_t)s[n] > 0x7Eu) {
            return false;
        }
        n++;
    }
    return n < cap;
}

bool wx_cfg_valid(const wx_cfg_t *c)
{
    const wx_thresholds_t *t = &c->thr;

    return c->version == WX_CFG_VERSION && text_ok(c->name, WX_NAME_LEN) && text_ok(c->village, WX_NAME_LEN) &&
           c->altitude_m >= -500 && c->altitude_m <= 4000 &&
           c->cal_t >= -10000 && c->cal_t <= 10000 && c->cal_rh >= -20000 && c->cal_rh <= 20000 &&
           c->cal_p >= -20000 && c->cal_p <= 20000 &&
           t->frost_severe < t->frost_warn && t->heat_warn < t->heat_severe && t->storm_warn > 0 && t->storm_warn < t->storm_severe &&
           t->soil_dry >= 0 && t->soil_dry < t->soil_wet && t->soil_wet <= 100000 && t->batt_crit >= 0 && t->batt_crit < t->batt_low &&
           t->batt_low <= 100000 && t->rain_on > 0 && t->rain_on < t->rain_heavy && t->rain_heavy <= 100000 &&
           t->fog_rh > 50000 && t->fog_rh <= 100000 && t->fog_spread >= 0 && t->fog_spread <= 5000 &&
           t->debounce_s <= 86400u && t->clear_s <= 86400u && t->remind_s <= 86400u &&
           c->sample_s >= 1u && c->sample_s <= 3600u && c->hist_s >= 1u && c->hist_s <= 3600u && c->mode <= 2u &&
           c->led_pin >= -1 && c->led_pin <= 39 && c->buzzer_pin >= -1 && c->buzzer_pin <= 39;
}

bool wx_parse_milli(const char *s, int32_t *out)
{
    int64_t whole = 0, frac = 0;
    int digits = 0, fd = 0;
    bool neg = false, dot = false;

    if (*s == '-' || *s == '+') {
        neg = (*s == '-');
        s++;
    }
    for (; *s != '\0'; s++) {
        if (*s >= '0' && *s <= '9') {
            if (!dot) {
                whole = whole * 10 + (*s - '0');
                if (whole > 2000000) { return false; }
                digits++;
            } else {
                if (fd >= 3) { return false; }
                frac = frac * 10 + (*s - '0');
                fd++;
                digits++;
            }
        } else if (*s == '.' && !dot) {
            dot = true;
        } else {
            return false;
        }
    }
    if (digits == 0) {
        return false;
    }
    while (fd < 3) {
        frac *= 10;
        fd++;
    }
    int64_t v = whole * 1000 + frac;
    *out = (int32_t)(neg ? -v : v);
    return true;
}

static bool parse_uint(const char *s, uint32_t *out)
{
    uint64_t v = 0u;

    if (*s == '\0') {
        return false;
    }
    for (; *s != '\0'; s++) {
        if (*s < '0' || *s > '9') { return false; }
        v = v * 10u + (uint64_t)(*s - '0');
        if (v > 0xFFFFFFu) { return false; }
    }
    *out = (uint32_t)v;
    return true;
}

static bool parse_int(const char *s, int32_t *out)
{
    bool neg = (*s == '-');
    uint32_t u;

    if (neg) { s++; }
    if (!parse_uint(s, &u)) { return false; }
    *out = neg ? -(int32_t)u : (int32_t)u;
    return true;
}

const char *wx_cfg_set(wx_cfg_t *c, const char *key, const char *value)
{
    wx_cfg_t n = *c;
    int32_t m = 0;
    uint32_t u = 0u;

    if (strcmp(key, "name") == 0 || strcmp(key, "village") == 0) {
        char *dst = (key[0] == 'n') ? n.name : n.village;
        size_t len = strlen(value);
        if (len >= WX_NAME_LEN || !text_ok(value, WX_NAME_LEN)) {
            return "bad-text";
        }
        memset(dst, 0, WX_NAME_LEN);
        memcpy(dst, value, len);
    } else if (strcmp(key, "altitude") == 0) {
        if (!parse_int(value, &m)) { return "bad-number"; }
        n.altitude_m = m;
    } else if (strcmp(key, "mode") == 0) {
        n.mode = (strcmp(value, "normal") == 0) ? 0u : (strcmp(value, "night") == 0) ? 1u : (strcmp(value, "maintenance") == 0) ? 2u : 99u;
    } else if (strcmp(key, "buzzer") == 0 || strcmp(key, "led") == 0) {
        uint32_t bit = (key[0] == 'b') ? WX_FEAT_BUZZER : WX_FEAT_LED;
        if (!parse_uint(value, &u) || u > 1u) { return "bad-number"; }
        n.features = u ? (n.features | bit) : (n.features & ~bit);
    } else if (strcmp(key, "led.pin") == 0 || strcmp(key, "buzzer.pin") == 0) {
        if (!parse_int(value, &m)) { return "bad-number"; }
        if (key[0] == 'l') { n.led_pin = m; } else { n.buzzer_pin = m; }
    } else if (strcmp(key, "sample") == 0 || strcmp(key, "hist") == 0 || strcmp(key, "debounce") == 0 ||
               strcmp(key, "clear") == 0 || strcmp(key, "remind") == 0) {
        if (!parse_uint(value, &u)) { return "bad-number"; }
        if (key[0] == 's') { n.sample_s = u; } else if (key[0] == 'h') { n.hist_s = u; } else if (key[0] == 'd') { n.thr.debounce_s = u; }
        else if (key[1] == 'l') { n.thr.clear_s = u; } else { n.thr.remind_s = u; }
    } else {
        static const struct { const char *key; size_t off; } k[] = {
            { "cal.t", __builtin_offsetof(wx_cfg_t, cal_t) }, { "cal.rh", __builtin_offsetof(wx_cfg_t, cal_rh) },
            { "cal.p", __builtin_offsetof(wx_cfg_t, cal_p) },
            { "frost.warn", __builtin_offsetof(wx_cfg_t, thr.frost_warn) }, { "frost.severe", __builtin_offsetof(wx_cfg_t, thr.frost_severe) },
            { "heat.warn", __builtin_offsetof(wx_cfg_t, thr.heat_warn) }, { "heat.severe", __builtin_offsetof(wx_cfg_t, thr.heat_severe) },
            { "storm.warn", __builtin_offsetof(wx_cfg_t, thr.storm_warn) }, { "storm.severe", __builtin_offsetof(wx_cfg_t, thr.storm_severe) },
            { "soil.dry", __builtin_offsetof(wx_cfg_t, thr.soil_dry) }, { "soil.wet", __builtin_offsetof(wx_cfg_t, thr.soil_wet) },
            { "batt.low", __builtin_offsetof(wx_cfg_t, thr.batt_low) }, { "batt.crit", __builtin_offsetof(wx_cfg_t, thr.batt_crit) },
            { "rain.on", __builtin_offsetof(wx_cfg_t, thr.rain_on) }, { "rain.heavy", __builtin_offsetof(wx_cfg_t, thr.rain_heavy) },
            { "fog.rh", __builtin_offsetof(wx_cfg_t, thr.fog_rh) }, { "fog.spread", __builtin_offsetof(wx_cfg_t, thr.fog_spread) },
        };
        bool found = false;
        for (size_t i = 0u; i < sizeof(k) / sizeof(k[0]); i++) {
            if (strcmp(k[i].key, key) == 0) {
                if (!wx_parse_milli(value, &m)) { return "bad-number"; }
                memcpy((uint8_t *)&n + k[i].off, &m, sizeof(m));
                found = true;
                break;
            }
        }
        if (!found) {
            return "unknown-key";
        }
    }
    if (!wx_cfg_valid(&n)) {
        return "out-of-range";
    }
    *c = n;
    return NULL;
}
