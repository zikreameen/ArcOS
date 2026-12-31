/*
 * Weather station service (QAWFC). Glue between the sensors, the engine, the flash config store,
 * the indicator pins and the admin console. The numbers come from wx_engine.c.
 */
#include <arc/arch/cpu.h>
#include <arc/config.h>
#include <arc/flog.h>
#include <arc/gpio.h>
#include <arc/klog.h>
#include <arc/kv.h>
#include <arc/lib/printf.h>
#include <arc/lib/string.h>
#include <arc/lock.h>
#include <arc/security.h>
#include <arc/soc/flash_region.h>
#include <arc/sensor.h>
#include <arc/station.h>
#include <arc/sync.h>
#include <arc/task.h>
#include <arc/time.h>
#include <arc/timer.h>
#include <arc/wdt.h>

#define TAG "wx"
#define WX_CFG_KEY   "wx.cfg"
#define WX_TASK_PRIO 12u
#define WX_TASK_STACK 4096u
#ifndef ARC_WX_LOG_FLASH_BASE
#define ARC_WX_LOG_FLASH_BASE 0x300000u              /* 256 KiB: above the kernel and the app store, below the config store */
#endif
#ifndef ARC_FLASH_SIZE
#define ARC_FLASH_SIZE 0x400000u
#endif
#define WX_LOG_SECTORS 64u

static wx_engine_t g_eng;
static arc_mutex_t g_mu;
static arc_timer_t g_ind_timer;
static arc_mutex_t g_logmu;
static arc_flash_region_t g_logreg;
static arc_flash_dev_t g_logdev;
static arc_flog_t g_flog;
static bool g_log_ok;
static uint32_t g_logged_hourly;
static bool g_ready;
static bool g_started;
static volatile wx_level_t g_level;
static volatile uint32_t g_mode;
static volatile uint32_t g_features;
static volatile int32_t g_led_pin = -1;
static volatile int32_t g_buz_pin = -1;
static volatile uint32_t g_step;
static volatile uint32_t g_test_led_until, g_test_buz_until;

const wx_engine_t *arc_wx_engine(void)
{
    return &g_eng;
}

/* ---- helpers ---- */

static void fm(char *buf, size_t cap, int32_t milli, bool have)
{
    if (!have) {
        (void)arc_snprintf(buf, cap, "--");
        return;
    }
    uint32_t mag = (milli < 0) ? (uint32_t)(-(int64_t)milli) : (uint32_t)milli;
    uint32_t v = (mag + 5u) / 10u;                                  /* round to hundredths */
    (void)arc_snprintf(buf, cap, "%s%u.%02u", (milli < 0 && v != 0u) ? "-" : "", (unsigned)(v / 100u), (unsigned)(v % 100u));
}

static const char *mode_name(uint32_t m)
{
    return (m == 1u) ? "night" : (m == 2u) ? "maintenance" : "normal";
}

static uint32_t now_s(void)
{
    return (uint32_t)(arc_uptime_ms() / 1000u);
}

static void publish_cfg(void)                                       /* what the timer callback needs, without taking the lock */
{
    g_mode = g_eng.cfg.mode;
    g_features = g_eng.cfg.features;
    g_led_pin = g_eng.cfg.led_pin;
    g_buz_pin = g_eng.cfg.buzzer_pin;
}

static void configure_pins(void)
{
    if (g_eng.cfg.led_pin >= 0 && arc_gpio_config((uint32_t)g_eng.cfg.led_pin, ARC_GPIO_OUTPUT, ARC_GPIO_PULL_NONE) != ARC_OK) {
        ARC_LOGW(TAG, "LED pin %d cannot be used", (int)g_eng.cfg.led_pin);
        g_eng.cfg.led_pin = -1;
    }
    if (g_eng.cfg.buzzer_pin >= 0 && arc_gpio_config((uint32_t)g_eng.cfg.buzzer_pin, ARC_GPIO_OUTPUT, ARC_GPIO_PULL_NONE) != ARC_OK) {
        ARC_LOGW(TAG, "buzzer pin %d cannot be used", (int)g_eng.cfg.buzzer_pin);
        g_eng.cfg.buzzer_pin = -1;
    }
    publish_cfg();
}

static bool save_cfg(void)
{
    arc_kv_t *kv = arc_config_store();

    return kv != NULL && arc_kv_set(kv, WX_CFG_KEY, &g_eng.cfg, sizeof(g_eng.cfg)) == ARC_OK;
}

arc_status_t arc_wx_init(void)
{
    wx_cfg_t cfg;
    arc_kv_t *kv = arc_config_store();
    size_t n = 0u;

    (void)arc_mutex_init(&g_mu);
    wx_cfg_defaults(&cfg);
    if (kv != NULL) {
        wx_cfg_t stored;
        if (arc_kv_get(kv, WX_CFG_KEY, &stored, sizeof(stored), &n) == ARC_OK && n == sizeof(stored)) {
            if (wx_cfg_valid(&stored)) {
                cfg = stored;
            } else {
                ARC_LOGW(TAG, "stored configuration is invalid: using the defaults");
            }
        }
    }
    wx_engine_init(&g_eng, &cfg);
    publish_cfg();
    (void)arc_mutex_init(&g_logmu);
    if (arc_flash_region_init(&g_logreg, &g_logdev, ARC_WX_LOG_FLASH_BASE, WX_LOG_SECTORS, ARC_FLASH_SIZE) == ARC_OK &&
        arc_flog_mount(&g_flog, &g_logdev, WX_REC_SIZE) == ARC_OK) {
        arc_flog_iter_t it;
        uint8_t rec[WX_REC_SIZE];
        uint32_t seq;
        uint32_t restored = 0u;
        g_log_ok = true;
        arc_flog_iter_begin(&g_flog, &it, 0u);
        while (arc_flog_iter_next(&it, rec, &seq) == ARC_OK) {
            wx_hourly_t h;
            bool synced;
            if (wx_rec_unpack_hourly(rec, &h, &synced)) {
                wx_hourly_push(&g_eng.hourly, &h);              /* the ring keeps the newest 24 hours */
                restored++;
            }
        }
        ARC_LOGI(TAG, "log: %u records on flash (newest #%u), %u hourly summaries restored", (unsigned)(g_flog.last_seq - arc_flog_first_seq(&g_flog) + (g_flog.last_seq != 0u ? 1u : 0u)),
                 (unsigned)g_flog.last_seq, (unsigned)restored);
    } else {
        ARC_LOGW(TAG, "flash log unavailable: summaries and alerts will not be kept across restarts");
    }
    g_ready = true;
    ARC_LOGI(TAG, "station '%s' ready (mode %s)", g_eng.cfg.name, mode_name(g_eng.cfg.mode));
    return ARC_OK;
}

/* ---- sampling ---- */

static void collect(wx_raw_t *r)
{
    static const struct { const char *channel; uint32_t bit; } k[] = {
        { "temperature", WX_HAS_T }, { "humidity", WX_HAS_RH }, { "pressure", WX_HAS_P }, { "moisture", WX_HAS_SOIL },
        { "wetness", WX_HAS_WET }, { "raining", WX_HAS_RAINDO }, { "battery", WX_HAS_BATT },
    };

    memset(r, 0, sizeof(*r));
    for (size_t i = 0u; i < sizeof(k) / sizeof(k[0]); i++) {
        int32_t v = 0;
        arc_status_t rc = arc_sensor_find_channel(k[i].channel, &v, NULL);
        if (rc == ARC_OK) {
            r->have |= k[i].bit;
            switch (k[i].bit) {
            case WX_HAS_T:      r->t = v; break;
            case WX_HAS_RH:     r->rh = v; break;
            case WX_HAS_P:      r->p_station = v; break;
            case WX_HAS_SOIL:   r->soil = v; break;
            case WX_HAS_WET:    r->wetness = v; break;
            case WX_HAS_BATT:   r->batt = v; break;
            default:            r->raining_do = (v >= 500); break;
            }
        } else if (rc == ARC_E_IO) {
            r->fault |= k[i].bit;                                   /* the sensor exists but keeps failing */
        }
    }
}

static void log_event(const wx_event_t *ev)
{
    char v[16];

    fm(v, sizeof(v), ev->value, true);
    if (ev->type == WX_EV_CLEAR) {
        ARC_LOGI(TAG, "alert %s cleared", wx_alert_name(ev->id));
    } else {
        ARC_LOGW(TAG, "alert %s %s (%s) value %s", wx_alert_name(ev->id), wx_level_name(ev->level), wx_event_name(ev->type), v);
    }
}

static void wx_task(void *arg)
{
    int wd = arc_wdt_register("wx", 60000u);
    uint64_t next_ms = 0u;

    (void)arg;
    for (;;) {
        uint64_t now = arc_uptime_ms();
        if (now >= next_ms) {
            wx_raw_t raw;
            wx_event_t ev[16];
            collect(&raw);
            (void)arc_mutex_lock(&g_mu, ARC_WAIT_FOREVER);
            uint32_t n = wx_engine_step(&g_eng, (uint32_t)(now / 1000u), &raw, ev, 16u);
            g_level = wx_alerts_max_level(&g_eng.alerts);
            next_ms = now + (uint64_t)g_eng.cfg.sample_s * 1000u;
            uint32_t epoch_base = g_eng.epoch_valid ? g_eng.epoch_base_s : 0u;
            bool synced = g_eng.epoch_valid;
            wx_hourly_t fresh[WX_HOURLY_KEEP];
            uint32_t nfresh = 0u;
            while (g_logged_hourly < g_eng.hourly_total && nfresh < WX_HOURLY_KEEP) {     /* hours that closed since the last pass */
                uint32_t back = g_eng.hourly_total - g_logged_hourly - 1u;
                const wx_hourly_t *h = wx_hourly_get(&g_eng.hourly, back);
                if (h != NULL) {
                    fresh[nfresh++] = *h;
                }
                g_logged_hourly++;
            }
            (void)arc_mutex_unlock(&g_mu);
            for (uint32_t i = 0u; i < n; i++) {
                log_event(&ev[i]);
            }
            if (g_log_ok) {
                uint8_t rec[WX_REC_SIZE];
                (void)arc_mutex_lock(&g_logmu, ARC_WAIT_FOREVER);
                for (uint32_t i = 0u; i < nfresh; i++) {
                    wx_rec_pack_hourly(rec, &fresh[i], synced);
                    (void)arc_flog_append(&g_flog, rec);
                }
                for (uint32_t i = 0u; i < n; i++) {
                    wx_rec_pack_alert(rec, &ev[i], (epoch_base != 0u) ? epoch_base + ev[i].time_s : 0u);
                    (void)arc_flog_append(&g_flog, rec);
                }
                (void)arc_mutex_unlock(&g_logmu);
            }
        }
        arc_wdt_feed(wd);
        arc_task_sleep_ms(250u);
    }
}

static void indicator_cb(void *arg)
{
    (void)arg;
    uint32_t step = ++g_step;
    wx_outputs_t o = wx_indicator(step, g_level, (wx_mode_t)g_mode, (g_features & WX_FEAT_BUZZER) != 0u);
    int32_t led = g_led_pin;
    int32_t buz = g_buz_pin;

    if ((int32_t)(g_test_led_until - step) > 0) { o.led = true; }
    if ((int32_t)(g_test_buz_until - step) > 0) { o.buzzer = true; }
    if ((g_features & WX_FEAT_LED) == 0u && (int32_t)(g_test_led_until - step) <= 0) { o.led = false; }
    if (led >= 0) { arc_gpio_write((uint32_t)led, o.led); }
    if (buz >= 0) { arc_gpio_write((uint32_t)buz, o.buzzer); }
}

arc_status_t arc_wx_start(void)
{
    if (!g_ready || g_started) {
        return g_ready ? ARC_E_BUSY : ARC_E_INVAL;
    }
    configure_pins();
    arc_status_t rc = arc_task_create(NULL, "wx", wx_task, NULL, WX_TASK_PRIO, WX_TASK_STACK);
    if (rc == ARC_OK) {
        rc = arc_timer_init(&g_ind_timer, indicator_cb, NULL, arc_ms_to_ticks(100u), true);
    }
    if (rc == ARC_OK) {
        rc = arc_timer_start(&g_ind_timer);
    }
    g_started = (rc == ARC_OK);
    return rc;
}

/* ---- console ---- */

static void alerts_text(char *out, size_t cap)
{
    size_t n = 0u;

    out[0] = '\0';
    for (uint32_t i = 0u; i < WX_AL_COUNT && n + 2u < cap; i++) {
        wx_level_t l = g_eng.alerts.st[i].level;
        if (l != WX_LVL_NONE) {
            n += (size_t)arc_snprintf(out + n, cap - n, "%s%s:%s", (n > 0u) ? "," : "", wx_alert_name((wx_alert_id_t)i), wx_level_name(l));
        }
    }
    if (n == 0u) {
        (void)arc_snprintf(out, cap, "none");
    }
}

static void status(char *reply, size_t cap)
{
    const wx_inputs_t *in = &g_eng.in;
    char t[16], rh[16], p[16], td[16], hi[16], vpd[16], soil[16], wet[16], batt[16], tr[16], adv[96], al[120];
    const char *id = arc_security_tower_id();

    fm(t, sizeof(t), in->t, (in->have & WX_HAS_T) != 0u);
    fm(rh, sizeof(rh), in->rh, (in->have & WX_HAS_RH) != 0u);
    fm(p, sizeof(p), in->slp, (in->have & WX_HAS_P) != 0u);
    fm(td, sizeof(td), in->dew, (in->have & (WX_HAS_T | WX_HAS_RH)) == (WX_HAS_T | WX_HAS_RH));
    fm(hi, sizeof(hi), in->hi, (in->have & (WX_HAS_T | WX_HAS_RH)) == (WX_HAS_T | WX_HAS_RH));
    fm(vpd, sizeof(vpd), in->vpd, (in->have & (WX_HAS_T | WX_HAS_RH)) == (WX_HAS_T | WX_HAS_RH));
    fm(soil, sizeof(soil), in->soil, (in->have & WX_HAS_SOIL) != 0u);
    fm(wet, sizeof(wet), in->wetness, (in->have & WX_HAS_WET) != 0u);
    fm(batt, sizeof(batt), in->batt, (in->have & WX_HAS_BATT) != 0u);
    fm(tr, sizeof(tr), in->trend.delta_3h, in->trend.conf != WX_CONF_NONE);
    (void)wx_advice_names(g_eng.advice, adv, sizeof(adv));
    alerts_text(al, sizeof(al));
    (void)arc_snprintf(reply, cap,
                       "WX-OK id=%s name=%s mode=%s up=%u clock=%s t=%s rh=%s p=%s td=%s hi=%s vpd=%s soil=%s wet=%s batt=%s "
                       "rain=%d trend=%s fc=\"%s\" advice=%s alerts=%s",
                       (id[0] != '\0') ? id : "-", g_eng.cfg.name, mode_name(g_eng.cfg.mode), (unsigned)now_s(),
                       g_eng.epoch_valid ? "set" : "unset", t, rh, p, td, hi, vpd, soil, wet, batt, in->raining ? 1 : 0, tr,
                       g_eng.fc.text != NULL ? g_eng.fc.text : "n/a", adv, al);
}

static const char *trend_name(wx_trend_t t)
{
    return (t == WX_TREND_FALLING) ? "falling" : (t == WX_TREND_STEADY) ? "steady" : (t == WX_TREND_RISING) ? "rising" : "unknown";
}

static void show_cfg(char *reply, size_t cap)
{
    const wx_cfg_t *c = &g_eng.cfg;
    char a[12], b[12], d[12], f1[12], f2[12], h1[12], h2[12], s1[12], s2[12], b1[12], b2[12];

    fm(a, sizeof(a), c->cal_t, true);   fm(b, sizeof(b), c->cal_rh, true);  fm(d, sizeof(d), c->cal_p, true);
    fm(f1, sizeof(f1), c->thr.frost_warn, true); fm(f2, sizeof(f2), c->thr.frost_severe, true);
    fm(h1, sizeof(h1), c->thr.heat_warn, true);  fm(h2, sizeof(h2), c->thr.heat_severe, true);
    fm(s1, sizeof(s1), c->thr.soil_dry, true);   fm(s2, sizeof(s2), c->thr.soil_wet, true);
    fm(b1, sizeof(b1), c->thr.batt_low, true);   fm(b2, sizeof(b2), c->thr.batt_crit, true);
    (void)arc_snprintf(reply, cap,
                       "WX-OK name=%s village=%s altitude=%d cal.t=%s cal.rh=%s cal.p=%s frost=%s/%s heat=%s/%s soil=%s/%s batt=%s/%s "
                       "sample=%u hist=%u debounce=%u clear=%u remind=%u led=%d buzzer=%d led.pin=%d buzzer.pin=%d mode=%s",
                       c->name, c->village[0] != '\0' ? c->village : "-", (int)c->altitude_m, a, b, d, f1, f2, h1, h2, s1, s2, b1, b2,
                       (unsigned)c->sample_s, (unsigned)c->hist_s, (unsigned)c->thr.debounce_s, (unsigned)c->thr.clear_s,
                       (unsigned)c->thr.remind_s, (c->features & WX_FEAT_LED) ? 1 : 0, (c->features & WX_FEAT_BUZZER) ? 1 : 0,
                       (int)c->led_pin, (int)c->buzzer_pin, mode_name(c->mode));
}

static void history(char *reply, size_t cap)
{
    size_t n = (size_t)arc_snprintf(reply, cap, "WX-OK hours=%u", (unsigned)g_eng.hourly.count);

    for (uint32_t i = 0u; i < 3u && n + 1u < cap; i++) {
        const wx_hourly_t *h = wx_hourly_get(&g_eng.hourly, i);
        char t0[12], t1[12], t2[12], r[12], p[12];
        if (h == NULL) {
            break;
        }
        fm(t0, sizeof(t0), h->t_min, true); fm(t1, sizeof(t1), h->t_avg, true); fm(t2, sizeof(t2), h->t_max, true);
        fm(r, sizeof(r), h->rh_avg, true); fm(p, sizeof(p), h->p_avg, true);
        n += (size_t)arc_snprintf(reply + n, cap - n, " h%u=%u:t=%s/%s/%s,rh=%s,p=%s,wet=%u/%u", (unsigned)i, (unsigned)h->hour, t0, t1, t2, r, p,
                                  (unsigned)h->rain_samples, (unsigned)h->samples);
    }
}

static void show_log(uint32_t want, char *reply, size_t cap)
{
    if (!g_log_ok) {
        (void)arc_snprintf(reply, cap, "WX-ERR no-log");
        return;
    }
    (void)arc_mutex_lock(&g_logmu, ARC_WAIT_FOREVER);
    uint32_t last = g_flog.last_seq;
    uint32_t first = arc_flog_first_seq(&g_flog);
    size_t n = (size_t)arc_snprintf(reply, cap, "WX-OK log=%u newest=%u", (unsigned)(last != 0u ? last - first + 1u : 0u), (unsigned)last);
    if (last != 0u) {
        arc_flog_iter_t it;
        uint8_t rec[WX_REC_SIZE];
        uint32_t seq;
        arc_flog_iter_begin(&g_flog, &it, (last + 1u > want) ? last + 1u - want : 1u);
        while (arc_flog_iter_next(&it, rec, &seq) == ARC_OK && n + 1u < cap) {
            wx_hourly_t h;
            wx_event_t e;
            bool synced;
            uint32_t unix_s;
            char a[12], b[12], c[12], d[12];
            if (wx_rec_unpack_hourly(rec, &h, &synced)) {
                fm(a, sizeof(a), h.t_min, true); fm(b, sizeof(b), h.t_avg, true); fm(c, sizeof(c), h.t_max, true); fm(d, sizeof(d), h.p_avg, true);
                n += (size_t)arc_snprintf(reply + n, cap - n, " #%u:hour=%u,t=%s/%s/%s,p=%s", (unsigned)seq, (unsigned)h.hour, a, b, c, d);
            } else if (wx_rec_unpack_alert(rec, &e, &unix_s)) {
                fm(a, sizeof(a), e.value, true);
                n += (size_t)arc_snprintf(reply + n, cap - n, " #%u:alert=%s,%s,%s,v=%s,at=%u", (unsigned)seq, wx_alert_name(e.id), wx_level_name(e.level),
                                          wx_event_name(e.type), a, (unsigned)(unix_s != 0u ? unix_s : e.time_s));
            }
        }
    }
    (void)arc_mutex_unlock(&g_logmu);
}

static bool parse_u32(const char *s, uint32_t *out)
{
    uint64_t v = 0u;

    if (*s == '\0') {
        return false;
    }
    for (; *s != '\0'; s++) {
        if (*s < '0' || *s > '9') {
            return false;
        }
        v = v * 10u + (uint64_t)(*s - '0');
        if (v > 0xFFFFFFFFu) {
            return false;
        }
    }
    *out = (uint32_t)v;
    return true;
}

void arc_wx_handle_line(const char *line, char *reply, size_t cap)
{
    char buf[120];
    char *cmd;
    char *arg1 = NULL;
    char *arg2 = NULL;

    reply[0] = '\0';
    if (strncmp(line, "WX ", 3) != 0) {
        return;
    }
    if (!g_ready) {
        (void)arc_snprintf(reply, cap, "WX-ERR not-ready");
        return;
    }
    size_t len = strlen(line + 3);
    if (len == 0u || len >= sizeof(buf)) {
        (void)arc_snprintf(reply, cap, "WX-ERR bad-format");
        return;
    }
    memcpy(buf, line + 3, len + 1u);
    cmd = buf;
    for (char *p = buf; *p != '\0'; p++) {
        if (*p == ' ') {
            *p = '\0';
            arg1 = p + 1;
            break;
        }
    }
    if (arg1 != NULL) {
        for (char *p = arg1; *p != '\0'; p++) {
            if (*p == ' ') {
                *p = '\0';
                arg2 = p + 1;                               /* the rest of the line, spaces included */
                break;
            }
        }
    }
    bool write = (strcmp(cmd, "SET") == 0) || (strcmp(cmd, "MODE") == 0) || (strcmp(cmd, "TIME") == 0) || (strcmp(cmd, "FACTORY") == 0);
    if (write && !arc_security_allows(ARC_CAP_CONFIG)) {
        (void)arc_snprintf(reply, cap, "WX-ERR locked");
        return;
    }

    (void)arc_mutex_lock(&g_mu, ARC_WAIT_FOREVER);
    if (strcmp(cmd, "STATUS") == 0) {
        status(reply, cap);
    } else if (strcmp(cmd, "FORECAST") == 0) {
        const wx_forecast_t *f = &g_eng.fc;
        char tr[16];
        fm(tr, sizeof(tr), g_eng.in.trend.delta_3h, g_eng.in.trend.conf != WX_CONF_NONE);
        (void)arc_snprintf(reply, cap, "WX-OK forecast=\"%s\" z=%u valid=%d trend=%s change3h=%shPa confidence=%s rain=%d storm=%d",
                           f->text != NULL ? f->text : "n/a", (unsigned)f->z, f->valid ? 1 : 0, trend_name(f->trend), tr,
                           (f->conf == WX_CONF_FULL) ? "full" : (f->conf == WX_CONF_PROVISIONAL) ? "provisional" : "none",
                           f->rain_expected ? 1 : 0, f->storm_risk ? 1 : 0);
    } else if (strcmp(cmd, "ALERTS") == 0) {
        char al[160];
        alerts_text(al, sizeof(al));
        (void)arc_snprintf(reply, cap, "WX-OK alerts=%s", al);
    } else if (strcmp(cmd, "CFG") == 0) {
        show_cfg(reply, cap);
    } else if (strcmp(cmd, "HIST") == 0) {
        history(reply, cap);
    } else if (strcmp(cmd, "LOG") == 0) {
        uint32_t want = 3u;
        if (arg1 != NULL && (!parse_u32(arg1, &want) || want == 0u || want > 5u)) {
            (void)arc_snprintf(reply, cap, "WX-ERR bad-number");
        } else {
            show_log(want, reply, cap);
        }
    } else if (strcmp(cmd, "SET") == 0 || strcmp(cmd, "MODE") == 0) {
        const char *key = (cmd[0] == 'M') ? "mode" : arg1;
        const char *val = (cmd[0] == 'M') ? arg1 : arg2;
        const char *err = (key == NULL || val == NULL) ? "bad-format" : wx_cfg_set(&g_eng.cfg, key, val);
        if (err != NULL) {
            (void)arc_snprintf(reply, cap, "WX-ERR %s", err);
        } else {
            configure_pins();
            (void)arc_snprintf(reply, cap, "WX-OK %s=%s%s", key, val, save_cfg() ? "" : " (not saved: no config store)");
        }
    } else if (strcmp(cmd, "TIME") == 0) {
        uint32_t unix_s = 0u;
        if (arg1 == NULL || !parse_u32(arg1, &unix_s) || unix_s < 1600000000u || unix_s > 4200000000u) {
            (void)arc_snprintf(reply, cap, "WX-ERR bad-time");
        } else {
            wx_engine_set_epoch(&g_eng, now_s(), unix_s);
            (void)arc_snprintf(reply, cap, "WX-OK clock=%u", (unsigned)unix_s);
        }
    } else if (strcmp(cmd, "TEST") == 0) {
        if (arg1 != NULL && strcmp(arg1, "led") == 0) {
            g_test_led_until = g_step + 12u;
            (void)arc_snprintf(reply, cap, "WX-OK test=led");
        } else if (arg1 != NULL && strcmp(arg1, "buzzer") == 0) {
            g_test_buz_until = g_step + 6u;
            (void)arc_snprintf(reply, cap, "WX-OK test=buzzer");
        } else {
            (void)arc_snprintf(reply, cap, "WX-ERR bad-format");
        }
    } else if (strcmp(cmd, "FACTORY") == 0) {
        if (arg1 == NULL || strcmp(arg1, "CONFIRM") != 0) {
            (void)arc_snprintf(reply, cap, "WX-ERR need-confirm");
        } else {
            wx_cfg_defaults(&g_eng.cfg);
            configure_pins();
            (void)arc_snprintf(reply, cap, "WX-OK factory-defaults%s", save_cfg() ? "" : " (not saved: no config store)");
        }
    } else {
        (void)arc_snprintf(reply, cap, "WX-ERR unknown-command");
    }
    (void)arc_mutex_unlock(&g_mu);
}
