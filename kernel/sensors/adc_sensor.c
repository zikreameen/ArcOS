/*
 * Analog sensor: soil moisture, rain (AO pin), light, battery divider... Config:
 *   sensor soil type=adc pin=36 dry=3200 wet=1300 channel=moisture samples=16
 * "dry" and "wet" are the raw readings (0..4095) with the probe in air and in water; the main
 * channel is the position between them in percent (clamped 0..100, works whichever is larger),
 * and "<channel>_raw" exposes the raw reading for calibration. Each sample is the mean of
 * `samples` conversions with the highest and lowest dropped (noise / spikes).
 */
#include <arc/adc.h>
#include <arc/heap.h>
#include <arc/lib/printf.h>
#include <arc/lib/string.h>
#include <arc/sensor.h>
#include <arc/time.h>

#define ADC_MAX_RAW 4095u
#define MAX_SAMPLES 64u

typedef struct {
    uint32_t pin;
    uint32_t dry;
    uint32_t wet;
    uint32_t samples;
    char name[ARC_CFG_VAL_LEN];
    char raw_name[ARC_CFG_VAL_LEN + 8u];
} adc_sensor_t;

static arc_status_t adc_create(arc_sensor_t *s, const arc_cfg_entry_t *cfg)
{
    uint32_t pin = 0u, dry = 0u, wet = 0u, samples = 16u;
    const char *channel = arc_cfg_get(cfg, "channel");

    if (arc_cfg_get(cfg, "pin") == NULL || !arc_cfg_get_u32(cfg, "pin", &pin, 0u) || !arc_adc_pin_valid(pin) ||
        arc_cfg_get(cfg, "dry") == NULL || arc_cfg_get(cfg, "wet") == NULL ||
        !arc_cfg_get_u32(cfg, "dry", &dry, 0u) || !arc_cfg_get_u32(cfg, "wet", &wet, 0u) ||
        !arc_cfg_get_u32(cfg, "samples", &samples, 16u)) {
        return ARC_E_INVAL;
    }
    if (dry > ADC_MAX_RAW || wet > ADC_MAX_RAW || dry == wet || samples < 1u || samples > MAX_SAMPLES ||
        (channel != NULL && strlen(channel) + 5u >= sizeof(((adc_sensor_t *)0)->raw_name))) {
        return ARC_E_INVAL;
    }
    adc_sensor_t *a = arc_calloc(1u, sizeof(*a));
    if (a == NULL) {
        return ARC_E_NOMEM;
    }
    a->pin = pin;
    a->dry = dry;
    a->wet = wet;
    a->samples = samples;
    (void)arc_snprintf(a->name, sizeof(a->name), "%s", channel != NULL ? channel : "level");
    (void)arc_snprintf(a->raw_name, sizeof(a->raw_name), "%s_raw", a->name);
    s->priv = a;
    (void)arc_sensor_add_channel(s, a->name, "%");
    return arc_sensor_add_channel(s, a->raw_name, "");
}

static arc_status_t adc_sample(arc_sensor_t *s)
{
    const adc_sensor_t *a = (const adc_sensor_t *)s->priv;
    uint32_t sum = 0u, lo = UINT32_MAX, hi = 0u;

    for (uint32_t i = 0u; i < a->samples; i++) {
        uint32_t raw;
        arc_status_t rc = arc_adc_read_raw(a->pin, &raw);
        if (rc != ARC_OK) {
            return rc;
        }
        sum += raw;
        if (raw < lo) { lo = raw; }
        if (raw > hi) { hi = raw; }
        arc_delay_us(50u);
    }
    uint32_t mean_x1000;
    if (a->samples >= 4u) {
        mean_x1000 = (uint32_t)(((uint64_t)(sum - lo - hi) * 1000u) / (a->samples - 2u));
    } else {
        mean_x1000 = (uint32_t)(((uint64_t)sum * 1000u) / a->samples);
    }
    int64_t span = (int64_t)a->wet - (int64_t)a->dry;                 /* sign handles either wiring */
    int64_t pos = ((int64_t)mean_x1000 - (int64_t)a->dry * 1000) * 100 / span;   /* percent * 1000 */
    if (pos < 0) {
        pos = 0;
    } else if (pos > 100000) {
        pos = 100000;
    }
    s->ch[0].milli = (int32_t)pos;
    s->ch[1].milli = (int32_t)mean_x1000;
    return ARC_OK;
}

const arc_driver_t arc_drv_adc = { "adc", adc_create, adc_sample };
