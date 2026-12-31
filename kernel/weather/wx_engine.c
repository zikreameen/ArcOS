/* The station engine: raw readings in, calibrated and derived values, trend, forecast, advice, alerts out. */
#include <arc/wx.h>
#include <arc/lib/string.h>

void wx_engine_init(wx_engine_t *e, const wx_cfg_t *cfg)
{
    memset(e, 0, sizeof(*e));
    e->cfg = *cfg;
    wx_hist_init(&e->hist);
    wx_alerts_init(&e->alerts);
}

void wx_engine_set_epoch(wx_engine_t *e, uint32_t now_s, uint32_t unix_s)
{
    e->epoch_base_s = unix_s - now_s;
    e->epoch_valid = true;
}

static int32_t clamp_pct(int32_t v)
{
    return (v < 0) ? 0 : (v > 100000) ? 100000 : v;
}

uint32_t wx_engine_step(wx_engine_t *e, uint32_t now_s, const wx_raw_t *raw, wx_event_t *events, uint32_t max_events)
{
    const wx_cfg_t *cfg = &e->cfg;
    wx_inputs_t in;
    uint32_t dt = e->started ? now_s - e->last_step_s : 0u;

    memset(&in, 0, sizeof(in));
    in.fault = raw->fault;
    in.night = (cfg->mode == (uint32_t)WX_MODE_NIGHT);

    if ((raw->have & WX_HAS_T) != 0u) {                       /* calibrate, then range-check (a value out of range is a fault) */
        int32_t t = raw->t + cfg->cal_t;
        if (t >= -40000 && t <= 85000) { in.t = t; in.have |= WX_HAS_T; } else { in.fault |= WX_HAS_T; }
    }
    if ((raw->have & WX_HAS_RH) != 0u) {
        int32_t rh = raw->rh + cfg->cal_rh;
        if (rh >= -2000 && rh <= 102000) { in.rh = clamp_pct(rh); in.have |= WX_HAS_RH; } else { in.fault |= WX_HAS_RH; }
    }
    int32_t p_station = 0;
    bool have_p = false;
    if ((raw->have & WX_HAS_P) != 0u) {
        p_station = raw->p_station + cfg->cal_p;
        if (p_station >= 300000 && p_station <= 1100000) { have_p = true; } else { in.fault |= WX_HAS_P; }
    }
    if ((raw->have & WX_HAS_SOIL) != 0u && raw->soil >= -2000 && raw->soil <= 102000) { in.soil = clamp_pct(raw->soil); in.have |= WX_HAS_SOIL; }
    if ((raw->have & WX_HAS_WET) != 0u && raw->wetness >= -2000 && raw->wetness <= 102000) { in.wetness = clamp_pct(raw->wetness); in.have |= WX_HAS_WET; }
    if ((raw->have & WX_HAS_BATT) != 0u && raw->batt >= -2000 && raw->batt <= 102000) { in.batt = clamp_pct(raw->batt); in.have |= WX_HAS_BATT; }
    if ((raw->have & WX_HAS_RAINDO) != 0u) { in.have |= WX_HAS_RAINDO; }
    in.raining = ((raw->have & WX_HAS_RAINDO) != 0u && raw->raining_do) || ((in.have & WX_HAS_WET) != 0u && in.wetness >= cfg->thr.rain_on);

    if ((in.have & (WX_HAS_T | WX_HAS_RH)) == (WX_HAS_T | WX_HAS_RH)) {
        in.dew = wx_dew_point(in.t, in.rh);
        in.hi = wx_heat_index(in.t, in.rh);
        in.vpd = wx_vpd(in.t, in.rh);
    }
    if (have_p) {
        in.slp = wx_sea_level_pressure(p_station, ((in.have & WX_HAS_T) != 0u) ? in.t : 15000, cfg->altitude_m);
        in.have |= WX_HAS_P;
        if (!e->started || now_s - e->last_hist_s >= cfg->hist_s) {
            wx_hist_add(&e->hist, now_s, in.slp);
            e->last_hist_s = now_s;
        }
        in.trend = wx_hist_trend(&e->hist, now_s);
        e->fc = wx_forecast(in.slp, &in.trend, -1);
    } else {
        memset(&e->fc, 0, sizeof(e->fc));
        e->fc.text = "No pressure sensor";
    }

    if ((in.have & (WX_HAS_T | WX_HAS_RH)) == (WX_HAS_T | WX_HAS_RH) && in.rh >= 85000 && in.t >= 18000 && in.t <= 28000) {
        e->fungal_s += (dt > 3600u) ? 3600u : dt;                       /* warm and humid: fungal disease conditions */
        e->fungal_clear_s = 0u;
    } else {
        e->fungal_clear_s += (dt > 3600u) ? 3600u : dt;
        if (e->fungal_clear_s >= 1800u) {
            e->fungal_s = 0u;
        }
    }

    uint32_t hour = (e->epoch_valid ? (e->epoch_base_s + now_s) : now_s) / 3600u;
    if (!e->acc.open) {
        wx_acc_reset(&e->acc, hour);
    } else if (e->acc.hour != hour) {
        wx_hourly_t done = wx_acc_close(&e->acc);
        if (done.valid) {
            wx_hourly_push(&e->hourly, &done);
            e->hourly_total++;
        }
        wx_acc_reset(&e->acc, hour);
    }
    wx_acc_add(&e->acc, ((in.have & WX_HAS_T) != 0u) ? &in.t : NULL, ((in.have & WX_HAS_RH) != 0u) ? &in.rh : NULL,
               ((in.have & WX_HAS_P) != 0u) ? &in.slp : NULL, ((in.have & WX_HAS_SOIL) != 0u) ? &in.soil : NULL,
               ((in.have & WX_HAS_BATT) != 0u) ? &in.batt : NULL, in.raining);

    e->advice = wx_advice(&in, &e->fc, &cfg->thr, e->fungal_s);
    uint32_t n = wx_alerts_update(&e->alerts, now_s, &in, &cfg->thr, events, max_events);
    e->in = in;
    e->last_step_s = now_s;
    e->started = true;
    e->steps++;
    return n;
}
