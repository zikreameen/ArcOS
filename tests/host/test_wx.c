/* Host tests for the weather station engine: history/trend, aggregation, Zambretti forecast, alerts, indicators, configuration. */
#include <arc/wx.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL %s (line %d)\n", m, __LINE__); g_failures++; } } while (0)

static void test_trend(void)
{
    wx_hist_t h;
    wx_trend_info_t t;

    wx_hist_init(&h);
    CHECK(wx_hist_trend(&h, 0).conf == WX_CONF_NONE, "empty history: no trend");
    wx_hist_add(&h, 0, 1010000);
    wx_hist_add(&h, 900, 1009900);
    t = wx_hist_trend(&h, 900);
    CHECK(t.trend == WX_TREND_UNKNOWN, "15 minutes of data is not enough");
    /* falling 3.2 hPa over exactly 3 hours, sampled every 15 minutes */
    wx_hist_init(&h);
    for (uint32_t i = 0; i <= 12; i++) { wx_hist_add(&h, i * 900, 1010000 - (int32_t)i * 267); }
    t = wx_hist_trend(&h, 12 * 900);
    CHECK(t.conf == WX_CONF_FULL && t.trend == WX_TREND_FALLING && t.delta_3h == -3204, "3 h of falling pressure");
    /* a slow rise stays steady, a fast one is rising */
    wx_hist_init(&h);
    for (uint32_t i = 0; i <= 12; i++) { wx_hist_add(&h, i * 900, 1000000 + (int32_t)i * 100); }
    CHECK(wx_hist_trend(&h, 12 * 900).trend == WX_TREND_STEADY, "+1.2 hPa/3h is steady");
    wx_hist_init(&h);
    for (uint32_t i = 0; i <= 12; i++) { wx_hist_add(&h, i * 900, 1000000 + (int32_t)i * 200); }
    CHECK(wx_hist_trend(&h, 12 * 900).trend == WX_TREND_RISING, "+2.4 hPa/3h is rising");
    /* provisional: 1.5 h of data scaled to 3 h */
    wx_hist_init(&h);
    for (uint32_t i = 0; i <= 6; i++) { wx_hist_add(&h, i * 900, 1010000 - (int32_t)i * 300); }
    t = wx_hist_trend(&h, 6 * 900);
    CHECK(t.conf == WX_CONF_PROVISIONAL && t.delta_3h == -3600 && t.trend == WX_TREND_FALLING, "provisional trend is scaled to 3 hours");
    /* the ring wraps: 60 samples, trend still uses the right reference */
    wx_hist_init(&h);
    for (uint32_t i = 0; i < 60; i++) { wx_hist_add(&h, i * 900, 1000000 - (int32_t)i * 400); }
    t = wx_hist_trend(&h, 59 * 900);
    CHECK(t.conf == WX_CONF_FULL && t.delta_3h == -4800 && t.trend == WX_TREND_FALLING, "wrapped ring: 12 samples back");
    CHECK(wx_hist_trend(&h, 59 * 900 + 4 * 3600).conf == WX_CONF_NONE, "stale history (no samples for hours) gives no trend");
}

static void test_aggregation(void)
{
    wx_acc_t a;
    wx_hourly_ring_t ring;
    int32_t t1 = 20000, t2 = 30000, rh = 50000, none = 0;

    memset(&ring, 0, sizeof(ring));
    wx_acc_reset(&a, 100);
    wx_acc_add(&a, &t1, &rh, NULL, NULL, NULL, false);
    wx_acc_add(&a, &t2, &rh, NULL, NULL, NULL, true);
    wx_acc_add(&a, NULL, NULL, NULL, NULL, NULL, true);
    (void)none;
    wx_hourly_t h = wx_acc_close(&a);
    CHECK(h.valid && h.hour == 100 && h.t_min == 20000 && h.t_max == 30000 && h.t_avg == 25000 && h.rh_avg == 50000 && h.samples == 3 && h.rain_samples == 2,
          "hourly aggregate with a gap in the data");
    for (int i = 0; i < 30; i++) {                         /* more hours than the ring keeps */
        wx_acc_reset(&a, 200 + (uint32_t)i);
        int32_t t = 10000 + i * 100;
        for (int k = 0; k < 4; k++) { wx_acc_add(&a, &t, &rh, NULL, NULL, NULL, i % 2 == 0); }
        wx_hourly_t x = wx_acc_close(&a);
        wx_hourly_push(&ring, &x);
    }
    CHECK(ring.count == WX_HOURLY_KEEP && wx_hourly_get(&ring, 0)->hour == 229 && wx_hourly_get(&ring, 23)->hour == 206 && wx_hourly_get(&ring, 24) == NULL, "ring keeps the last 24 hours");
    wx_daily_t d = wx_daily_summary(&ring);
    CHECK(d.valid && d.hours == 24 && d.t_min == 10600 && d.t_max == 12900 && d.rain_hours == 12, "daily summary over 24 hours");
    wx_hourly_ring_t empty;
    memset(&empty, 0, sizeof(empty));
    CHECK(!wx_daily_summary(&empty).valid, "no data: no summary");
}

static wx_trend_info_t tr(wx_trend_t t, int32_t d) { wx_trend_info_t x = { d, t, WX_CONF_FULL }; return x; }

static void test_forecast(void)
{
    wx_trend_info_t fall = tr(WX_TREND_FALLING, -2000), steady = tr(WX_TREND_STEADY, 0), rise = tr(WX_TREND_RISING, 2000);
    wx_forecast_t f = wx_forecast(1010000, &fall, -1);
    CHECK(f.valid && f.z == 6 && strcmp(f.text, "Unsettled, rain later") == 0 && f.rain_expected, "falling at 1010 hPa");
    f = wx_forecast(1013200, &steady, -1);
    CHECK(f.valid && f.z == 13 && strcmp(f.text, "Fairly fine, showers likely") == 0, "steady at 1013.2 hPa");
    f = wx_forecast(1020000, &rise, -1);
    CHECK(f.z == 22 && strcmp(f.text, "Becoming fine") == 0 && !f.rain_expected, "rising at 1020 hPa");
    CHECK(wx_forecast(1020000, &rise, 0).z == 21 && wx_forecast(1020000, &rise, 180).z == 23 && wx_forecast(1020000, &rise, 90).z == 22,
          "wind: north lowers, south raises, east/west neutral");
    CHECK(wx_forecast(1100000, &fall, -1).z == 1 && wx_forecast(950000, &fall, -1).z == 9 && wx_forecast(1100000, &steady, -1).z == 10 &&
          wx_forecast(950000, &rise, -1).z == 32, "Z stays inside the table of its trend");
    f = wx_forecast(950000, &fall, -1);
    CHECK(f.storm_risk && f.rain_expected, "very low pressure falling: storm risk");
    wx_trend_info_t unk = { 0, WX_TREND_UNKNOWN, WX_CONF_NONE };
    f = wx_forecast(1013000, &unk, -1);
    CHECK(!f.valid && strcmp(f.text, "Collecting pressure history") == 0, "no trend: no forecast");
    CHECK(!wx_forecast(700000, &steady, -1).valid && !wx_forecast(1300000, &steady, -1).valid, "implausible pressure: no forecast");
    for (int p = 940; p <= 1060; p += 5) {                     /* every combination yields a valid text */
        wx_trend_info_t ts[3] = { fall, steady, rise };
        for (int k = 0; k < 3; k++) {
            for (int w = -1; w < 360; w += 45) {
                wx_forecast_t g = wx_forecast(p * 1000, &ts[k], w);
                if (!g.valid || g.z < 1 || g.z > 32 || g.text == NULL) { CHECK(0, "forecast out of table"); }
            }
        }
    }
    wx_thresholds_t th;
    wx_thresholds_defaults(&th);
    wx_inputs_t in;
    memset(&in, 0, sizeof(in));
    in.have = WX_HAS_SOIL | WX_HAS_T | WX_HAS_RH;
    in.soil = 20000; in.t = 25000; in.rh = 50000; in.hi = 25000;
    wx_forecast_t dry = wx_forecast(1020000, &rise, -1);
    char names[80];
    CHECK((wx_advice(&in, &dry, &th, 0) & WX_ADV_IRRIGATE) != 0, "dry soil and fine weather: irrigate");
    in.raining = true;
    CHECK((wx_advice(&in, &dry, &th, 0) & WX_ADV_IRRIGATE) == 0, "not while it rains");
    in.raining = false;
    wx_forecast_t wet = wx_forecast(1000000, &fall, -1);
    CHECK((wx_advice(&in, &wet, &th, 0) & (WX_ADV_IRRIGATE | WX_ADV_RAIN_SOON)) == WX_ADV_RAIN_SOON, "rain coming: wait instead of irrigating");
    in.soil = 90000;
    CHECK((wx_advice(&in, &dry, &th, 0) & WX_ADV_HOLD_WATER) != 0, "soil already wet: hold irrigation");
    in.t = 1500; in.hi = 1500; in.night = true;
    CHECK((wx_advice(&in, &dry, &th, 0) & WX_ADV_FROST) != 0, "cold night: frost protection");
    CHECK((wx_advice(&in, &dry, &th, 7 * 3600) & WX_ADV_FUNGAL) != 0 && (wx_advice(&in, &dry, &th, 3600) & WX_ADV_FUNGAL) == 0, "fungal risk after 6 h of warm, humid air");
    wx_advice_names(WX_ADV_IRRIGATE | WX_ADV_FROST, names, sizeof(names));
    CHECK(strcmp(names, "irrigate,frost-protection") == 0, "advice names");
    wx_advice_names(0, names, sizeof(names));
    CHECK(strcmp(names, "none") == 0, "no advice");
}

static wx_inputs_t base_inputs(void)
{
    wx_inputs_t in;
    memset(&in, 0, sizeof(in));
    in.have = WX_HAS_T | WX_HAS_RH | WX_HAS_P | WX_HAS_SOIL | WX_HAS_WET | WX_HAS_BATT;
    in.t = 20000; in.rh = 50000; in.dew = 9000; in.hi = 20000; in.slp = 1013000; in.soil = 50000; in.wetness = 0; in.batt = 80000;
    in.trend.conf = WX_CONF_FULL; in.trend.trend = WX_TREND_STEADY;
    return in;
}

static uint32_t run(wx_alerts_t *a, uint32_t t, const wx_inputs_t *in, const wx_thresholds_t *th, wx_event_t *ev)
{
    return wx_alerts_update(a, t, in, th, ev, 16);
}

static void test_alerts(void)
{
    wx_alerts_t a;
    wx_thresholds_t th;
    wx_event_t ev[16];
    wx_inputs_t in = base_inputs();
    uint32_t n;

    wx_thresholds_defaults(&th);
    wx_alerts_init(&a);
    CHECK(run(&a, 0, &in, &th, ev) == 0 && wx_alerts_max_level(&a) == WX_LVL_NONE, "quiet weather: no alerts");

    in.t = 1500;                                                       /* frost */
    CHECK(run(&a, 100, &in, &th, ev) == 0, "debounce: nothing yet");
    in.t = 5000;
    run(&a, 110, &in, &th, ev);
    in.t = 1500;
    CHECK(run(&a, 120, &in, &th, ev) == 0 && run(&a, 140, &in, &th, ev) == 0, "a brief dip does not count: the timer restarts");
    n = run(&a, 151, &in, &th, ev);
    CHECK(n == 1 && ev[0].id == WX_AL_FROST && ev[0].level == WX_LVL_WARNING && ev[0].type == WX_EV_ACTIVATE && ev[0].value == 1500, "frost warning after the debounce time");
    in.t = -500;
    run(&a, 200, &in, &th, ev);
    n = run(&a, 231, &in, &th, ev);
    CHECK(n == 1 && ev[0].level == WX_LVL_SEVERE && ev[0].type == WX_EV_ESCALATE, "severe frost escalates");
    in.t = 500;                                                        /* inside the hysteresis band: stays severe */
    run(&a, 300, &in, &th, ev);
    CHECK(run(&a, 400, &in, &th, ev) == 0 && wx_alerts_max_level(&a) == WX_LVL_SEVERE, "hysteresis keeps the severe level");
    in.t = 1800;
    run(&a, 500, &in, &th, ev);
    n = run(&a, 561, &in, &th, ev);
    CHECK(n == 1 && ev[0].level == WX_LVL_WARNING && ev[0].type == WX_EV_DEESCALATE, "de-escalates to a warning");
    in.t = 2800;                                                       /* still inside warn + hysteresis */
    run(&a, 600, &in, &th, ev);
    CHECK(run(&a, 700, &in, &th, ev) == 0 && a.st[WX_AL_FROST].level == WX_LVL_WARNING, "no flapping around the threshold");
    in.t = 3500;
    run(&a, 800, &in, &th, ev);
    n = run(&a, 861, &in, &th, ev);
    CHECK(n == 1 && ev[0].type == WX_EV_CLEAR && a.st[WX_AL_FROST].level == WX_LVL_NONE, "clears when clearly warmer");

    in = base_inputs();
    in.t = 1000;
    run(&a, 1000, &in, &th, ev);
    run(&a, 1031, &in, &th, ev);                                       /* active again */
    n = run(&a, 1031 + 1800, &in, &th, ev);
    CHECK(n == 1 && ev[0].type == WX_EV_REMIND, "an active warning is repeated every 30 minutes");

    /* storm: pressure fall */
    wx_alerts_init(&a);
    in = base_inputs();
    in.trend.delta_3h = -3500; in.trend.trend = WX_TREND_FALLING;
    run(&a, 0, &in, &th, ev);
    n = run(&a, 31, &in, &th, ev);
    CHECK(n == 1 && ev[0].id == WX_AL_STORM && ev[0].level == WX_LVL_WARNING && ev[0].value == 3500, "storm warning on a 3.5 hPa fall");
    in.trend.delta_3h = -6500;
    run(&a, 100, &in, &th, ev);
    CHECK(run(&a, 131, &in, &th, ev) == 1 && a.st[WX_AL_STORM].level == WX_LVL_SEVERE, "severe at 6 hPa");
    in.trend.conf = WX_CONF_NONE;
    CHECK(run(&a, 500, &in, &th, ev) == 0 && a.st[WX_AL_STORM].level == WX_LVL_SEVERE, "no trend data: state is held");

    /* rain, soil, battery, heat, fog */
    wx_alerts_init(&a);
    in = base_inputs();
    in.wetness = 20000; in.have |= WX_HAS_RAINDO; in.raining = true;
    run(&a, 0, &in, &th, ev);
    run(&a, 31, &in, &th, ev);
    CHECK(a.st[WX_AL_RAIN].level == WX_LVL_INFO && a.st[WX_AL_HEAVY_RAIN].level == WX_LVL_NONE, "rain starts");
    in.wetness = 80000;
    run(&a, 100, &in, &th, ev);
    run(&a, 131, &in, &th, ev);
    CHECK(a.st[WX_AL_HEAVY_RAIN].level == WX_LVL_WARNING, "heavy rain");
    in = base_inputs();
    in.soil = 20000; in.batt = 15000; in.hi = 42000; in.t = 33000;
    in.rh = 98000; in.dew = 32500; in.t = 33000;
    run(&a, 200, &in, &th, ev);
    run(&a, 231, &in, &th, ev);
    CHECK(a.st[WX_AL_SOIL_DRY].level == WX_LVL_WARNING && a.st[WX_AL_BATTERY].level == WX_LVL_WARNING && a.st[WX_AL_HEAT].level == WX_LVL_WARNING &&
          a.st[WX_AL_FOG].level == WX_LVL_INFO, "soil dry, battery low, heat, fog together");
    in.batt = 8000;
    run(&a, 300, &in, &th, ev);
    run(&a, 331, &in, &th, ev);
    CHECK(a.st[WX_AL_BATTERY].level == WX_LVL_SEVERE, "battery critical");

    /* a failed sensor raises the sensor alert and silences the alerts that depended on it */
    wx_alerts_init(&a);
    in = base_inputs();
    in.t = 1000;
    run(&a, 0, &in, &th, ev);
    run(&a, 31, &in, &th, ev);
    CHECK(a.st[WX_AL_FROST].level == WX_LVL_WARNING, "frost active");
    in.have &= ~WX_HAS_T; in.fault = WX_HAS_T;
    run(&a, 100, &in, &th, ev);
    run(&a, 161, &in, &th, ev);
    CHECK(a.st[WX_AL_SENSOR].level == WX_LVL_WARNING && a.st[WX_AL_FROST].level == WX_LVL_NONE, "dead sensor: sensor alert, frost cleared (no stale alarm)");
    in = base_inputs();
    in.t = 1000;
    in.have &= ~WX_HAS_T;                                              /* data missing but not declared dead: hold */
    wx_alerts_init(&a);
    a.st[WX_AL_FROST].level = WX_LVL_WARNING;
    run(&a, 0, &in, &th, ev);
    CHECK(run(&a, 500, &in, &th, ev) == 0 && a.st[WX_AL_FROST].level == WX_LVL_WARNING, "a short gap in the data keeps the state");

    wx_event_t small[1];
    wx_alerts_init(&a);
    in = base_inputs();
    in.t = 1000; in.soil = 1000; in.batt = 1000;
    wx_alerts_update(&a, 0, &in, &th, small, 1);
    CHECK(wx_alerts_update(&a, 31, &in, &th, small, 1) >= 1 && a.st[WX_AL_BATTERY].level == WX_LVL_SEVERE, "a full event buffer never overflows and state still changes");
}

static void test_indicator(void)
{
    int led = 0, beep = 0;

    for (uint32_t s = 0; s < 100; s++) { wx_outputs_t o = wx_indicator(s, WX_LVL_NONE, WX_MODE_NORMAL, true); led += o.led; beep += o.buzzer; }
    CHECK(led == 2 && beep == 0, "idle: one heartbeat flash every 5 s, silent");
    led = 0;
    for (uint32_t s = 0; s < 100; s++) { led += wx_indicator(s, WX_LVL_NONE, WX_MODE_NIGHT, true).led; }
    CHECK(led == 0, "night mode: no idle heartbeat");
    led = beep = 0;
    for (uint32_t s = 0; s < 100; s++) { wx_outputs_t o = wx_indicator(s, WX_LVL_WARNING, WX_MODE_NORMAL, true); led += o.led; beep += o.buzzer; }
    CHECK(led == 40 && beep == 1, "warning: 2 Hz LED, one beep per 10 s");
    beep = 0;
    for (uint32_t s = 0; s < 100; s++) { beep += wx_indicator(s, WX_LVL_WARNING, WX_MODE_NIGHT, true).buzzer; }
    CHECK(beep == 0, "night mode silences warnings");
    beep = 0;
    for (uint32_t s = 0; s < 100; s++) { beep += wx_indicator(s, WX_LVL_SEVERE, WX_MODE_NIGHT, true).buzzer; }
    CHECK(beep == 6, "severe alerts still sound at night: 3 beeps every 5 s");
    beep = 0;
    for (uint32_t s = 0; s < 100; s++) { beep += wx_indicator(s, WX_LVL_SEVERE, WX_MODE_MAINTENANCE, true).buzzer; }
    CHECK(beep == 0, "maintenance mode is always silent");
    beep = 0;
    for (uint32_t s = 0; s < 100; s++) { beep += wx_indicator(s, WX_LVL_SEVERE, WX_MODE_NORMAL, false).buzzer; }
    CHECK(beep == 0, "buzzer switched off in the configuration");
}

static void test_cfg(void)
{
    wx_cfg_t c;
    int32_t m;

    wx_cfg_defaults(&c);
    CHECK(wx_cfg_valid(&c), "defaults are valid");
    CHECK(wx_cfg_set(&c, "name", "Reoti Tower") == NULL && strcmp(c.name, "Reoti Tower") == 0, "set name");
    CHECK(wx_cfg_set(&c, "village", "Reoti") == NULL && wx_cfg_set(&c, "altitude", "76") == NULL && c.altitude_m == 76, "village and altitude");
    CHECK(wx_cfg_set(&c, "cal.t", "-0.35") == NULL && c.cal_t == -350, "calibration offset with decimals");
    CHECK(wx_cfg_set(&c, "frost.warn", "3") == NULL && c.thr.frost_warn == 3000, "threshold");
    CHECK(wx_cfg_set(&c, "mode", "night") == NULL && c.mode == 1 && wx_cfg_set(&c, "mode", "weird") != NULL && c.mode == 1, "mode");
    CHECK(wx_cfg_set(&c, "buzzer", "0") == NULL && (c.features & WX_FEAT_BUZZER) == 0 && wx_cfg_set(&c, "buzzer", "2") != NULL, "feature flag");
    CHECK(wx_cfg_set(&c, "led.pin", "2") == NULL && c.led_pin == 2 && wx_cfg_set(&c, "led.pin", "99") != NULL && c.led_pin == 2, "pin range");
    wx_cfg_t before = c;
    CHECK(strcmp(wx_cfg_set(&c, "frost.warn", "-5"), "out-of-range") == 0 && memcmp(&c, &before, sizeof(c)) == 0, "inconsistent thresholds refused, nothing changed");
    CHECK(strcmp(wx_cfg_set(&c, "nonsense", "1"), "unknown-key") == 0, "unknown key");
    CHECK(strcmp(wx_cfg_set(&c, "altitude", "9000"), "out-of-range") == 0 && wx_cfg_set(&c, "altitude", "abc") != NULL, "altitude limits");
    CHECK(wx_cfg_set(&c, "name", "this name is far too long to fit") != NULL && wx_cfg_set(&c, "name", "bad\x01name") != NULL, "name limits");
    CHECK(wx_cfg_set(&c, "sample", "0") != NULL && wx_cfg_set(&c, "sample", "30") == NULL && c.sample_s == 30, "sample period");
    CHECK(wx_parse_milli("2", &m) && m == 2000 && wx_parse_milli("-0.5", &m) && m == -500 && wx_parse_milli(".25", &m) && m == 250 && wx_parse_milli("+3.123", &m) && m == 3123,
          "decimal parser");
    CHECK(!wx_parse_milli("", &m) && !wx_parse_milli("1.2.3", &m) && !wx_parse_milli("1.2345", &m) && !wx_parse_milli("x", &m) && !wx_parse_milli("-", &m) && !wx_parse_milli("99999999", &m),
          "decimal parser rejects junk");
    wx_cfg_defaults(&c);
    c.version = 7;
    CHECK(!wx_cfg_valid(&c), "wrong version is invalid");
}

static wx_raw_t raw_normal(void)
{
    wx_raw_t r;
    memset(&r, 0, sizeof(r));
    r.have = WX_HAS_T | WX_HAS_RH | WX_HAS_P | WX_HAS_SOIL | WX_HAS_WET | WX_HAS_BATT | WX_HAS_RAINDO;
    r.t = 25000; r.rh = 60000; r.p_station = 1000000; r.soil = 45000; r.wetness = 0; r.batt = 90000; r.raining_do = false;
    return r;
}

static void test_engine(void)
{
    static wx_engine_t e;
    wx_cfg_t cfg;
    wx_event_t ev[16];
    wx_raw_t r = raw_normal();
    uint32_t events = 0;

    wx_cfg_defaults(&cfg);
    cfg.altitude_m = 0;
    cfg.cal_t = -500;                                          /* the sensor reads 0.5 C too high */
    wx_engine_init(&e, &cfg);
    wx_engine_step(&e, 0, &r, ev, 16);
    CHECK(e.in.t == 24500 && e.in.dew > 16000 && e.in.dew < 17500 && e.in.slp == 1000000 && !e.fc.valid, "calibration applied, derived values, no forecast on the first sample");
    for (uint32_t s = 10; s <= 4 * 3600; s += 10) { events += wx_engine_step(&e, s, &r, ev, 16); }
    CHECK(e.fc.valid && e.fc.trend == WX_TREND_STEADY && e.fc.conf == WX_CONF_FULL, "after 4 hours: full-confidence forecast");
    CHECK(events == 0 && wx_alerts_max_level(&e.alerts) == WX_LVL_NONE, "a calm day raises no alerts");
    CHECK(e.hourly.count == 3 || e.hourly.count == 4, "hourly records are produced");
    wx_daily_t d = wx_daily_summary(&e.hourly);
    CHECK(d.valid && d.t_avg == 24500 && d.p_avg == 1000000, "daily summary from hourly records");

    /* a storm approaches: 1.2 hPa fall per 15 minutes for 3 hours */
    wx_engine_init(&e, &cfg);
    events = 0;
    uint32_t storm_events = 0;
    wx_raw_t s_raw = raw_normal();
    for (uint32_t s = 0; s <= 3 * 3600 + 900; s += 10) {
        s_raw.p_station = 1012000 - (int32_t)(s / 900) * 1200;
        uint32_t n = wx_engine_step(&e, s, &s_raw, ev, 16);
        for (uint32_t i = 0; i < n; i++) { if (ev[i].id == WX_AL_STORM) { storm_events++; } }
    }
    CHECK(e.fc.trend == WX_TREND_FALLING && e.fc.storm_risk == false && storm_events >= 1 && e.alerts.st[WX_AL_STORM].level >= WX_LVL_WARNING, "pressure collapse: falling trend and a storm warning");
    CHECK(e.fc.valid && e.fc.rain_expected, "the forecaster predicts rain");

    /* frost at night */
    wx_engine_init(&e, &cfg);
    wx_raw_t f = raw_normal();
    f.t = 1000; f.rh = 90000;
    e.cfg.mode = WX_MODE_NIGHT;
    for (uint32_t s = 0; s <= 200; s += 10) { wx_engine_step(&e, s, &f, ev, 16); }
    CHECK(e.alerts.st[WX_AL_FROST].level == WX_LVL_WARNING && (e.advice & WX_ADV_FROST) != 0, "frost alert and advice at night");

    /* sensors that disappear */
    wx_engine_init(&e, &cfg);
    wx_raw_t g = raw_normal();
    g.have &= ~(WX_HAS_T | WX_HAS_RH);
    g.fault = WX_HAS_T | WX_HAS_RH;
    for (uint32_t s = 0; s <= 200; s += 10) { wx_engine_step(&e, s, &g, ev, 16); }
    CHECK(e.alerts.st[WX_AL_SENSOR].level == WX_LVL_WARNING && (e.in.have & WX_HAS_T) == 0 && e.in.dew == 0, "missing sensors are reported, no derived junk");
    wx_raw_t bad = raw_normal();
    bad.t = 120000;                                            /* impossible reading: treated as a fault, not used */
    wx_engine_step(&e, 300, &bad, ev, 16);
    CHECK((e.in.have & WX_HAS_T) == 0 && (e.in.fault & WX_HAS_T) != 0, "out-of-range reading rejected");
    wx_raw_t nop;
    memset(&nop, 0, sizeof(nop));
    wx_engine_step(&e, 310, &nop, ev, 16);
    CHECK(strcmp(e.fc.text, "No pressure sensor") == 0, "no readings at all: still safe");

    /* clock: hour boundaries follow the synchronised time */
    wx_engine_init(&e, &cfg);
    wx_engine_set_epoch(&e, 100, 3600 * 1000 - 600);            /* unix time is 10 minutes before an hour boundary at uptime 100 s */
    wx_raw_t c = raw_normal();
    for (uint32_t s = 100; s <= 100 + 3 * 3600; s += 60) { wx_engine_step(&e, s, &c, ev, 16); }
    CHECK(e.hourly.count == 3 && wx_hourly_get(&e.hourly, 2)->hour == 999 && wx_hourly_get(&e.hourly, 0)->hour == 1001, "hourly records follow the set clock");
    CHECK(wx_hourly_get(&e.hourly, 2)->samples == 10, "the first, partial hour holds only its 10 minutes");

    /* altitude correction */
    cfg.altitude_m = 500;
    cfg.cal_t = 0;
    wx_engine_init(&e, &cfg);
    wx_raw_t a = raw_normal();
    a.t = 15000; a.p_station = 954600;
    wx_engine_step(&e, 0, &a, ev, 16);
    CHECK(e.in.slp > 1011000 && e.in.slp < 1015000, "station pressure reduced to sea level");
}

static void test_records(void)
{
    uint8_t buf[WX_REC_SIZE];
    wx_hourly_t h = { .valid = true, .hour = 4242, .t_min = -5000, .t_max = 31000, .t_avg = 12345, .rh_avg = 55500, .p_avg = 1013250,
                      .soil_avg = 41000, .batt_avg = 87000, .samples = 359, .rain_samples = 120 }, g;
    wx_event_t e = { WX_AL_FROST, WX_LVL_SEVERE, WX_EV_ESCALATE, -1500, 123456 }, f;
    bool synced = false;
    uint32_t unix_s = 0;

    wx_rec_pack_hourly(buf, &h, true);
    CHECK(wx_rec_type(buf) == WX_REC_HOURLY && wx_rec_unpack_hourly(buf, &g, &synced) && synced && g.hour == 4242 && g.t_min == -5000 && g.t_avg == 12345 &&
          g.t_max == 31000 && g.rh_avg == 55500 && g.p_avg == 1013250 && g.soil_avg == 41000 && g.batt_avg == 87000 && g.samples == 359 && g.rain_samples == 120, "hourly record round trip");
    CHECK(!wx_rec_unpack_alert(buf, &f, &unix_s), "an hourly record is not an alert");
    wx_rec_pack_alert(buf, &e, 1767225600u);
    CHECK(wx_rec_type(buf) == WX_REC_ALERT && wx_rec_unpack_alert(buf, &f, &unix_s) && f.id == WX_AL_FROST && f.level == WX_LVL_SEVERE && f.type == WX_EV_ESCALATE &&
          f.value == -1500 && f.time_s == 123456 && unix_s == 1767225600u, "alert record round trip");
    buf[2] = 99;
    CHECK(!wx_rec_unpack_alert(buf, &f, &unix_s), "an alert record with an impossible id is refused");
    memset(buf, 0, sizeof(buf));
    CHECK(!wx_rec_unpack_hourly(buf, &g, &synced), "an empty record is neither");
}

int main(void)
{
    test_records();
    test_trend();
    test_aggregation();
    test_forecast();
    test_alerts();
    test_indicator();
    test_cfg();
    test_engine();
    printf(g_failures == 0 ? "weather engine host tests: ALL PASS\n" : "weather engine host tests: %d FAILURE(S)\n", g_failures);
    return g_failures != 0;
}
