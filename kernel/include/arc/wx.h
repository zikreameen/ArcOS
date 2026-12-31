#ifndef ARC_WX_H
#define ARC_WX_H

#include <arc/types.h>

/*
 * Weather station engine (QAWFC). Pure integer maths: the kernel does not save FPU state on task
 * switches, so there is no floating point anywhere. All quantities are fixed point:
 *   temperature in milli-degC, humidity/soil/wetness/battery in milli-percent,
 *   pressure in milli-hPa. Q16 means value * 65536.
 */

/* ---- fixed-point maths (wx_fx.c) ---- */
int32_t wx_fx_ln(uint32_t x_q16);                  /* ln(x), x > 0, result Q16 */
int32_t wx_fx_exp(int32_t x_q16);                  /* exp(x), result Q16, saturating */
int64_t wx_fx_ln_q30(uint64_t x_q30);              /* ln with a Q30 argument and result (extra precision) */
int32_t wx_fx_exp_q30(int64_t x_q30);              /* exp with a Q30 argument, result Q16 */

/* ---- derived quantities (wx_calc.c) ---- */
int32_t wx_sat_vapor(int32_t t_milli);                              /* milli-hPa */
int32_t wx_dew_point(int32_t t_milli, int32_t rh_milli);            /* milli-degC */
int32_t wx_heat_index(int32_t t_milli, int32_t rh_milli);           /* milli-degC; equals T below 26.7 C */
int32_t wx_vpd(int32_t t_milli, int32_t rh_milli);                  /* vapour pressure deficit, milli-hPa */
int32_t wx_sea_level_pressure(int32_t p_milli, int32_t t_milli, int32_t altitude_m);

/* ---- pressure history and trend (wx_hist.c) ---- */
#define WX_HIST_SAMPLES 24u                         /* at 15 min: 6 hours */
typedef enum { WX_TREND_UNKNOWN = 0, WX_TREND_FALLING, WX_TREND_STEADY, WX_TREND_RISING } wx_trend_t;
typedef enum { WX_CONF_NONE = 0, WX_CONF_PROVISIONAL, WX_CONF_FULL } wx_conf_t;

typedef struct {
    uint32_t t_s[WX_HIST_SAMPLES];
    int32_t p[WX_HIST_SAMPLES];
    uint32_t n;                                     /* samples stored (oldest first in logical order) */
    uint32_t head;                                  /* next write index */
} wx_hist_t;

typedef struct {
    int32_t delta_3h;                               /* milli-hPa over 3 hours (scaled when provisional) */
    wx_trend_t trend;
    wx_conf_t conf;
} wx_trend_info_t;

void wx_hist_init(wx_hist_t *h);
void wx_hist_add(wx_hist_t *h, uint32_t now_s, int32_t slp_milli);
wx_trend_info_t wx_hist_trend(const wx_hist_t *h, uint32_t now_s);

/* ---- hourly / daily aggregation (wx_hist.c) ---- */
typedef struct {
    bool valid;
    uint32_t hour;                                  /* hours since the epoch (or since boot if unsynced) */
    int32_t t_min, t_max, t_avg;                    /* milli-degC */
    int32_t rh_avg, p_avg, soil_avg, batt_avg;
    uint16_t samples, rain_samples;
} wx_hourly_t;

typedef struct {
    int64_t t_sum, rh_sum, p_sum, soil_sum, batt_sum;
    int32_t t_min, t_max;
    uint32_t n_t, n_rh, n_p, n_soil, n_batt;
    uint16_t samples, rain_samples;
    uint32_t hour;
    bool open;
} wx_acc_t;

void wx_acc_reset(wx_acc_t *a, uint32_t hour);
void wx_acc_add(wx_acc_t *a, const int32_t *t, const int32_t *rh, const int32_t *slp, const int32_t *soil,
                const int32_t *batt, bool raining);        /* NULL = no valid reading this time */
wx_hourly_t wx_acc_close(const wx_acc_t *a);

#define WX_HOURLY_KEEP 24u
typedef struct {
    wx_hourly_t h[WX_HOURLY_KEEP];
    uint32_t head, count;
} wx_hourly_ring_t;
void wx_hourly_push(wx_hourly_ring_t *r, const wx_hourly_t *h);
const wx_hourly_t *wx_hourly_get(const wx_hourly_ring_t *r, uint32_t back);   /* 0 = most recent */

typedef struct {
    bool valid;
    uint32_t hours;                                 /* hourly records summarised */
    int32_t t_min, t_max, t_avg, rh_avg, p_avg;
    uint32_t rain_hours;
} wx_daily_t;
wx_daily_t wx_daily_summary(const wx_hourly_ring_t *r);


/* ---- station inputs, thresholds ---- */
#define WX_HAS_T       (1u << 0)
#define WX_HAS_RH      (1u << 1)
#define WX_HAS_P       (1u << 2)
#define WX_HAS_SOIL    (1u << 3)
#define WX_HAS_WET     (1u << 4)            /* rain-plate wetness */
#define WX_HAS_BATT    (1u << 5)
#define WX_HAS_RAINDO  (1u << 6)            /* digital rain contact */

typedef struct {
    uint32_t have;                          /* WX_HAS_* of the quantities that are valid right now */
    int32_t t, rh, p_station, soil, wetness, batt;     /* raw sensor values, milli units (the engine applies the calibration offsets) */
    bool raining_do;
    uint32_t fault;                         /* WX_HAS_* of sensors that failed (no data for too long) */
} wx_raw_t;

typedef struct {
    uint32_t have;
    int32_t t, rh, slp, soil, wetness, batt, dew, hi, vpd;
    bool raining;
    wx_trend_info_t trend;
    uint32_t fault;
    bool night;
} wx_inputs_t;

typedef struct {
    int32_t frost_warn, frost_severe;       /* milli-degC, alert at or below */
    int32_t heat_warn, heat_severe;         /* heat index, milli-degC, alert at or above */
    int32_t storm_warn, storm_severe;       /* 3 h pressure fall, milli-hPa */
    int32_t soil_dry, soil_wet;             /* milli-% */
    int32_t batt_low, batt_crit;            /* milli-% */
    int32_t rain_on, rain_heavy;            /* wetness, milli-% */
    int32_t fog_rh, fog_spread;             /* milli-% and milli-degC (T - dew point) */
    uint32_t debounce_s, clear_s, remind_s;
} wx_thresholds_t;
void wx_thresholds_defaults(wx_thresholds_t *t);

/* ---- forecast (wx_forecast.c): Zambretti barometric forecaster + agricultural advice ---- */
typedef struct {
    bool valid;
    uint8_t z;                              /* Zambretti number 1..32 */
    wx_trend_t trend;
    wx_conf_t conf;
    const char *text;
    bool rain_expected, storm_risk;
} wx_forecast_t;
/* wind_deg < 0: unknown (a neutral wind correction is used) */
wx_forecast_t wx_forecast(int32_t slp_milli, const wx_trend_info_t *tr, int wind_deg);

#define WX_ADV_IRRIGATE   (1u << 0)
#define WX_ADV_HOLD_WATER (1u << 1)
#define WX_ADV_FROST      (1u << 2)
#define WX_ADV_FUNGAL     (1u << 3)
#define WX_ADV_HEAT       (1u << 4)
#define WX_ADV_RAIN_SOON  (1u << 5)
uint32_t wx_advice(const wx_inputs_t *in, const wx_forecast_t *fc, const wx_thresholds_t *thr, uint32_t fungal_s);
size_t wx_advice_names(uint32_t mask, char *out, size_t cap);

/* ---- alerts (wx_alert.c) ---- */
typedef enum {
    WX_AL_RAIN = 0, WX_AL_HEAVY_RAIN, WX_AL_STORM, WX_AL_FROST, WX_AL_HEAT, WX_AL_FOG,
    WX_AL_SOIL_DRY, WX_AL_SOIL_WET, WX_AL_BATTERY, WX_AL_SENSOR, WX_AL_COUNT
} wx_alert_id_t;
typedef enum { WX_LVL_NONE = 0, WX_LVL_INFO, WX_LVL_WARNING, WX_LVL_SEVERE } wx_level_t;
typedef enum { WX_EV_ACTIVATE = 0, WX_EV_ESCALATE, WX_EV_DEESCALATE, WX_EV_CLEAR, WX_EV_REMIND } wx_event_type_t;
typedef struct { wx_alert_id_t id; wx_level_t level; wx_event_type_t type; int32_t value; uint32_t time_s; } wx_event_t;
typedef struct { wx_level_t level, pending; uint32_t pending_since_s, since_s, last_notify_s; } wx_alert_state_t;
typedef struct { wx_alert_state_t st[WX_AL_COUNT]; } wx_alerts_t;

void wx_alerts_init(wx_alerts_t *a);
/* Evaluates every alert with hysteresis and debounce; returns the number of events written (state changes and reminders). */
uint32_t wx_alerts_update(wx_alerts_t *a, uint32_t now_s, const wx_inputs_t *in, const wx_thresholds_t *thr,
                          wx_event_t *events, uint32_t max_events);
wx_level_t wx_alerts_max_level(const wx_alerts_t *a);
const char *wx_alert_name(wx_alert_id_t id);
const char *wx_level_name(wx_level_t l);
const char *wx_event_name(wx_event_type_t t);

/* ---- LED / buzzer patterns (wx_ind.c), stepped every 100 ms ---- */
typedef enum { WX_MODE_NORMAL = 0, WX_MODE_NIGHT, WX_MODE_MAINTENANCE } wx_mode_t;
typedef struct { bool led, buzzer; } wx_outputs_t;
wx_outputs_t wx_indicator(uint32_t step, wx_level_t level, wx_mode_t mode, bool buzzer_allowed);

/* ---- configuration (wx_cfg.c) ---- */
#define WX_CFG_VERSION    1u
#define WX_FEAT_BUZZER    (1u << 0)
#define WX_FEAT_LED       (1u << 1)
#define WX_NAME_LEN       24u
typedef struct {
    uint32_t version;
    char name[WX_NAME_LEN], village[WX_NAME_LEN];
    int32_t altitude_m;
    int32_t cal_t, cal_rh, cal_p;           /* additive calibration offsets, milli units */
    wx_thresholds_t thr;
    uint32_t sample_s, hist_s, mode, features;
    int32_t led_pin, buzzer_pin;            /* -1 = not fitted */
} wx_cfg_t;
void wx_cfg_defaults(wx_cfg_t *c);
bool wx_cfg_valid(const wx_cfg_t *c);
/* "key" / value text from the console. Returns 0 on success, otherwise a short error word. */
const char *wx_cfg_set(wx_cfg_t *c, const char *key, const char *value);
bool wx_parse_milli(const char *s, int32_t *out);       /* "-0.35" -> -350 */

/* ---- the engine: everything between raw readings and alerts (wx_engine.c) ---- */
typedef struct {
    wx_cfg_t cfg;
    wx_hist_t hist;
    wx_acc_t acc;
    wx_hourly_ring_t hourly;
    wx_alerts_t alerts;
    wx_inputs_t in;
    wx_forecast_t fc;
    uint32_t advice;
    uint32_t last_step_s, last_hist_s, fungal_s, fungal_clear_s;
    bool started, epoch_valid;
    uint32_t epoch_base_s;                  /* unix time at uptime 0, once the clock is set */
    uint32_t steps;
    uint32_t hourly_total;                  /* hourly records produced so far (a logger compares against its own count) */
} wx_engine_t;

void wx_engine_init(wx_engine_t *e, const wx_cfg_t *cfg);
void wx_engine_set_epoch(wx_engine_t *e, uint32_t now_s, uint32_t unix_s);
/* One evaluation. Returns the number of alert events written. */
uint32_t wx_engine_step(wx_engine_t *e, uint32_t now_s, const wx_raw_t *raw, wx_event_t *events, uint32_t max_events);

/* ---- log records (wx_rec.c): fixed 44-byte records for the flash log ---- */
#define WX_REC_SIZE 44u
#define WX_REC_HOURLY 1u
#define WX_REC_ALERT  2u
void wx_rec_pack_hourly(uint8_t out[WX_REC_SIZE], const wx_hourly_t *h, bool clock_synced);
bool wx_rec_unpack_hourly(const uint8_t in[WX_REC_SIZE], wx_hourly_t *h, bool *clock_synced);
void wx_rec_pack_alert(uint8_t out[WX_REC_SIZE], const wx_event_t *ev, uint32_t unix_s);   /* unix_s 0 = clock not set */
bool wx_rec_unpack_alert(const uint8_t in[WX_REC_SIZE], wx_event_t *ev, uint32_t *unix_s);
uint8_t wx_rec_type(const uint8_t in[WX_REC_SIZE]);

#endif /* ARC_WX_H */
