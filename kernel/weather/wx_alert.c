/*
 * Alert engine. Every alert has a target level computed from the current readings with hysteresis
 * (a level is only left when the value is clearly back), and the level changes only after the
 * target has stayed different for the debounce time (raise) or the clear time (lower).
 */
#include <arc/wx.h>
#include <arc/lib/string.h>

#define HYST_TEMP   1000        /* milli-degC */
#define HYST_PCT    3000        /* milli-% */
#define HYST_PRESS  500         /* milli-hPa */

void wx_thresholds_defaults(wx_thresholds_t *t)
{
    t->frost_warn = 2000;   t->frost_severe = 0;
    t->heat_warn = 41000;   t->heat_severe = 54000;
    t->storm_warn = 3000;   t->storm_severe = 6000;
    t->soil_dry = 25000;    t->soil_wet = 85000;
    t->batt_low = 20000;    t->batt_crit = 10000;
    t->rain_on = 10000;     t->rain_heavy = 70000;
    t->fog_rh = 95000;      t->fog_spread = 1000;
    t->debounce_s = 30u;    t->clear_s = 60u;    t->remind_s = 1800u;
}

void wx_alerts_init(wx_alerts_t *a)
{
    memset(a, 0, sizeof(*a));
}

const char *wx_alert_name(wx_alert_id_t id)
{
    static const char *const n[WX_AL_COUNT] = { "rain", "heavy-rain", "storm", "frost", "heat", "fog", "soil-dry", "soil-wet", "battery", "sensor" };
    return ((unsigned)id < WX_AL_COUNT) ? n[id] : "?";
}

const char *wx_level_name(wx_level_t l)
{
    static const char *const n[4] = { "none", "info", "warning", "severe" };
    return ((unsigned)l < 4u) ? n[l] : "?";
}

const char *wx_event_name(wx_event_type_t t)
{
    static const char *const n[5] = { "activate", "escalate", "deescalate", "clear", "remind" };
    return ((unsigned)t < 5u) ? n[t] : "?";
}

/* value at or below the thresholds (frost, soil dry, battery) */
static wx_level_t low_ladder(int32_t v, int32_t warn, int32_t severe, wx_level_t cur, int32_t hyst)
{
    if (v <= severe || (cur == WX_LVL_SEVERE && v <= severe + hyst)) {
        return WX_LVL_SEVERE;
    }
    if (v <= warn || (cur >= WX_LVL_WARNING && v <= warn + hyst)) {
        return WX_LVL_WARNING;
    }
    return WX_LVL_NONE;
}

/* value at or above the thresholds (heat, storm pressure fall) */
static wx_level_t high_ladder(int32_t v, int32_t warn, int32_t severe, wx_level_t cur, int32_t hyst)
{
    if (v >= severe || (cur == WX_LVL_SEVERE && v >= severe - hyst)) {
        return WX_LVL_SEVERE;
    }
    if (v >= warn || (cur >= WX_LVL_WARNING && v >= warn - hyst)) {
        return WX_LVL_WARNING;
    }
    return WX_LVL_NONE;
}

static wx_level_t desired(wx_alert_id_t id, wx_level_t cur, const wx_inputs_t *in, const wx_thresholds_t *t, int32_t *val)
{
    uint32_t need = 0u;
    wx_level_t r = WX_LVL_NONE;

    switch (id) {
    case WX_AL_RAIN:
        need = WX_HAS_WET | WX_HAS_RAINDO;
        break;
    case WX_AL_HEAVY_RAIN:
        need = WX_HAS_WET;
        break;
    case WX_AL_STORM:
        need = WX_HAS_P;
        break;
    case WX_AL_FROST:
        need = WX_HAS_T;
        break;
    case WX_AL_HEAT:
        need = WX_HAS_T | WX_HAS_RH;
        break;
    case WX_AL_FOG:
        need = WX_HAS_T | WX_HAS_RH;
        break;
    case WX_AL_SOIL_DRY:
    case WX_AL_SOIL_WET:
        need = WX_HAS_SOIL;
        break;
    case WX_AL_BATTERY:
        need = WX_HAS_BATT;
        break;
    default:
        break;
    }
    if (id == WX_AL_SENSOR) {
        *val = (int32_t)in->fault;
        return (in->fault != 0u) ? WX_LVL_WARNING : WX_LVL_NONE;
    }
    /* RAIN works with either of its two sensors; every other alert needs all of its inputs */
    bool ok = (id == WX_AL_RAIN) ? ((in->have & need) != 0u) : ((in->have & need) == need);
    if (!ok) {
        return ((in->fault & need) != 0u) ? WX_LVL_NONE : cur;      /* no data: hold the state, unless the sensor is declared dead */
    }
    switch (id) {
    case WX_AL_RAIN:
        *val = ((in->have & WX_HAS_WET) != 0u) ? in->wetness : 0;
        if (in->raining || (*val >= t->rain_on) || (cur >= WX_LVL_INFO && *val >= t->rain_on / 2)) {
            r = WX_LVL_INFO;
        }
        break;
    case WX_AL_HEAVY_RAIN:
        *val = in->wetness;
        if (in->wetness >= t->rain_heavy || (cur >= WX_LVL_WARNING && in->wetness >= t->rain_heavy - 10000)) {
            r = WX_LVL_WARNING;
        }
        break;
    case WX_AL_STORM:
        *val = -in->trend.delta_3h;
        if (in->trend.conf == WX_CONF_NONE) {
            return cur;                                              /* no trend yet */
        }
        r = high_ladder(*val, t->storm_warn, t->storm_severe, cur, HYST_PRESS);
        break;
    case WX_AL_FROST:
        *val = in->t;
        r = low_ladder(in->t, t->frost_warn, t->frost_severe, cur, HYST_TEMP);
        break;
    case WX_AL_HEAT:
        *val = in->hi;
        r = high_ladder(in->hi, t->heat_warn, t->heat_severe, cur, HYST_TEMP);
        break;
    case WX_AL_FOG:
        *val = in->rh;
        if ((in->rh >= t->fog_rh && in->t - in->dew <= t->fog_spread) ||
            (cur >= WX_LVL_INFO && in->rh >= t->fog_rh - 2000 && in->t - in->dew <= t->fog_spread + 500)) {
            r = WX_LVL_INFO;
        }
        break;
    case WX_AL_SOIL_DRY:
        *val = in->soil;
        if (in->soil <= t->soil_dry || (cur >= WX_LVL_WARNING && in->soil <= t->soil_dry + HYST_PCT)) {
            r = WX_LVL_WARNING;
        }
        break;
    case WX_AL_SOIL_WET:
        *val = in->soil;
        if (in->soil >= t->soil_wet || (cur >= WX_LVL_INFO && in->soil >= t->soil_wet - HYST_PCT)) {
            r = WX_LVL_INFO;
        }
        break;
    default:                                                         /* battery */
        *val = in->batt;
        r = low_ladder(in->batt, t->batt_low, t->batt_crit, cur, 2000);
        break;
    }
    return r;
}

uint32_t wx_alerts_update(wx_alerts_t *a, uint32_t now_s, const wx_inputs_t *in, const wx_thresholds_t *thr,
                          wx_event_t *events, uint32_t max_events)
{
    uint32_t n = 0u;

    for (uint32_t i = 0u; i < WX_AL_COUNT; i++) {
        wx_alert_state_t *s = &a->st[i];
        int32_t value = 0;
        wx_level_t want = desired((wx_alert_id_t)i, s->level, in, thr, &value);
        wx_event_type_t type = WX_EV_ACTIVATE;
        bool fire = false;

        if (want == s->level) {
            s->pending = want;
            if (s->level >= WX_LVL_WARNING && thr->remind_s != 0u && now_s - s->last_notify_s >= thr->remind_s) {
                type = WX_EV_REMIND;
                fire = true;
            }
        } else {
            if (s->pending != want || s->pending_since_s > now_s) {
                s->pending = want;
                s->pending_since_s = now_s;
            }
            uint32_t need = (want > s->level) ? thr->debounce_s : thr->clear_s;
            if (now_s - s->pending_since_s >= need) {
                type = (s->level == WX_LVL_NONE) ? WX_EV_ACTIVATE : (want == WX_LVL_NONE) ? WX_EV_CLEAR :
                       (want > s->level) ? WX_EV_ESCALATE : WX_EV_DEESCALATE;
                s->level = want;
                s->since_s = now_s;
                fire = true;
            }
        }
        if (fire) {
            s->last_notify_s = now_s;
            if (n < max_events) {
                events[n].id = (wx_alert_id_t)i;
                events[n].level = s->level;
                events[n].type = type;
                events[n].value = value;
                events[n].time_s = now_s;
                n++;
            }
        }
    }
    return n;
}

wx_level_t wx_alerts_max_level(const wx_alerts_t *a)
{
    wx_level_t m = WX_LVL_NONE;

    for (uint32_t i = 0u; i < WX_AL_COUNT; i++) {
        if (a->st[i].level > m) {
            m = a->st[i].level;
        }
    }
    return m;
}
