/* Pressure history, 3-hour trend, hourly accumulators and daily summaries. */
#include <arc/wx.h>
#include <arc/lib/string.h>

#define TREND_STEADY_BAND 1600              /* milli-hPa per 3 h: the Zambretti steady/falling/rising boundary */
#define FULL_SPAN_S       (2u * 3600u + 45u * 60u)
#define MIN_SPAN_S        3600u
#define WINDOW_S          (3u * 3600u)

void wx_hist_init(wx_hist_t *h)
{
    memset(h, 0, sizeof(*h));
}

void wx_hist_add(wx_hist_t *h, uint32_t now_s, int32_t slp_milli)
{
    h->t_s[h->head] = now_s;
    h->p[h->head] = slp_milli;
    h->head = (h->head + 1u) % WX_HIST_SAMPLES;
    if (h->n < WX_HIST_SAMPLES) {
        h->n++;
    }
}

wx_trend_info_t wx_hist_trend(const wx_hist_t *h, uint32_t now_s)
{
    wx_trend_info_t r = { 0, WX_TREND_UNKNOWN, WX_CONF_NONE };

    if (h->n < 2u) {
        return r;
    }
    uint32_t newest = (h->head + WX_HIST_SAMPLES - 1u) % WX_HIST_SAMPLES;
    /* reference: the oldest sample that is still inside the 3 hour window (plus a little slack) */
    int32_t ref_p = 0;
    uint32_t ref_age = 0u;
    bool found = false;

    for (uint32_t k = 0u; k < h->n; k++) {                       /* k = 0 is the newest */
        uint32_t idx = (newest + WX_HIST_SAMPLES - k) % WX_HIST_SAMPLES;
        uint32_t age = now_s - h->t_s[idx];
        if (age <= WINDOW_S + 600u) {
            ref_p = h->p[idx];
            ref_age = age;
            found = true;
        }
    }
    if (!found || ref_age < MIN_SPAN_S) {
        return r;
    }
    int32_t delta = h->p[newest] - ref_p;
    if (ref_age >= FULL_SPAN_S) {
        r.conf = WX_CONF_FULL;
    } else {
        r.conf = WX_CONF_PROVISIONAL;
        delta = (int32_t)(((int64_t)delta * WINDOW_S) / ref_age);   /* scale a shorter span to 3 hours */
    }
    r.delta_3h = delta;
    r.trend = (delta <= -TREND_STEADY_BAND) ? WX_TREND_FALLING : (delta >= TREND_STEADY_BAND) ? WX_TREND_RISING : WX_TREND_STEADY;
    return r;
}

void wx_acc_reset(wx_acc_t *a, uint32_t hour)
{
    memset(a, 0, sizeof(*a));
    a->hour = hour;
    a->open = true;
    a->t_min = INT32_MAX;
    a->t_max = INT32_MIN;
}

void wx_acc_add(wx_acc_t *a, const int32_t *t, const int32_t *rh, const int32_t *slp, const int32_t *soil,
                const int32_t *batt, bool raining)
{
    a->samples++;
    if (raining) {
        a->rain_samples++;
    }
    if (t != NULL) {
        a->t_sum += *t;
        a->n_t++;
        if (*t < a->t_min) { a->t_min = *t; }
        if (*t > a->t_max) { a->t_max = *t; }
    }
    if (rh != NULL) { a->rh_sum += *rh; a->n_rh++; }
    if (slp != NULL) { a->p_sum += *slp; a->n_p++; }
    if (soil != NULL) { a->soil_sum += *soil; a->n_soil++; }
    if (batt != NULL) { a->batt_sum += *batt; a->n_batt++; }
}

wx_hourly_t wx_acc_close(const wx_acc_t *a)
{
    wx_hourly_t h;

    memset(&h, 0, sizeof(h));
    h.hour = a->hour;
    h.samples = a->samples;
    h.rain_samples = a->rain_samples;
    h.valid = a->samples > 0u;
    if (a->n_t > 0u) {
        h.t_min = a->t_min;
        h.t_max = a->t_max;
        h.t_avg = (int32_t)(a->t_sum / a->n_t);
    }
    h.rh_avg = (a->n_rh > 0u) ? (int32_t)(a->rh_sum / a->n_rh) : 0;
    h.p_avg = (a->n_p > 0u) ? (int32_t)(a->p_sum / a->n_p) : 0;
    h.soil_avg = (a->n_soil > 0u) ? (int32_t)(a->soil_sum / a->n_soil) : 0;
    h.batt_avg = (a->n_batt > 0u) ? (int32_t)(a->batt_sum / a->n_batt) : 0;
    return h;
}

void wx_hourly_push(wx_hourly_ring_t *r, const wx_hourly_t *h)
{
    r->h[r->head] = *h;
    r->head = (r->head + 1u) % WX_HOURLY_KEEP;
    if (r->count < WX_HOURLY_KEEP) {
        r->count++;
    }
}

const wx_hourly_t *wx_hourly_get(const wx_hourly_ring_t *r, uint32_t back)
{
    if (back >= r->count) {
        return NULL;
    }
    return &r->h[(r->head + WX_HOURLY_KEEP - 1u - back) % WX_HOURLY_KEEP];
}

wx_daily_t wx_daily_summary(const wx_hourly_ring_t *r)
{
    wx_daily_t d;
    int64_t t = 0, rh = 0, p = 0;

    memset(&d, 0, sizeof(d));
    d.t_min = INT32_MAX;
    d.t_max = INT32_MIN;
    for (uint32_t i = 0u; i < r->count; i++) {
        const wx_hourly_t *h = wx_hourly_get(r, i);
        if (h == NULL || !h->valid) {
            continue;
        }
        d.hours++;
        if (h->t_min < d.t_min) { d.t_min = h->t_min; }
        if (h->t_max > d.t_max) { d.t_max = h->t_max; }
        t += h->t_avg;
        rh += h->rh_avg;
        p += h->p_avg;
        if (h->rain_samples * 4u >= h->samples && h->rain_samples > 0u) {
            d.rain_hours++;                              /* "rainy hour": wet for at least a quarter of it */
        }
    }
    if (d.hours > 0u) {
        d.valid = true;
        d.t_avg = (int32_t)(t / d.hours);
        d.rh_avg = (int32_t)(rh / d.hours);
        d.p_avg = (int32_t)(p / d.hours);
    } else {
        d.t_min = d.t_max = 0;
    }
    return d;
}
