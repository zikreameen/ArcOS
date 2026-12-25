/*
 * Zambretti barometric forecaster (the Negretti and Zambra "forecaster" dial), in the form of the
 * SAS iot-zambretti-weather-forcasting reference: sea-level pressure and its 3 hour trend select
 * one of 32 forecasts; the wind direction shifts the choice by 0..2 steps.
 *   falling : Z = floor(127 - 0.12 P) + wind        (Z 1..9)
 *   steady  : Z = floor(144 - 0.13 P) + wind        (Z 10..19)
 *   rising  : Z = floor(185 - 0.16 P) + wind        (Z 20..32)
 * Beyond the plausible pressure range Z is clamped to the ends of its table.
 */
#include <arc/wx.h>
#include <arc/lib/printf.h>
#include <arc/lib/string.h>

static const char *const k_text[33] = {
    "n/a",
    "Settled fine", "Fine weather", "Fine, becoming less settled", "Fairly fine, showery later",
    "Showery, becoming more unsettled", "Unsettled, rain later", "Rain at times, worse later",
    "Rain at times, becoming very unsettled", "Very unsettled, rain",
    "Settled fine", "Fine weather", "Fine, possibly showers", "Fairly fine, showers likely", "Showery, bright intervals",
    "Changeable, some rain", "Unsettled, rain at times", "Rain at frequent intervals", "Very unsettled, rain", "Stormy, much rain",
    "Settled fine", "Fine weather", "Becoming fine", "Fairly fine, improving", "Fairly fine, possibly showers early",
    "Showery early, improving", "Changeable, mending", "Rather unsettled, clearing later", "Unsettled, probably improving",
    "Unsettled, short fine intervals", "Very unsettled, finer at times", "Stormy, possibly improving", "Stormy, much rain",
};

/* which forecasts mean rain, and which mean storms */
static bool rainy(uint8_t z)
{
    return (z >= 4 && z <= 9) || (z >= 12 && z <= 19) || (z >= 24 && z <= 32 && z != 28);
}

static bool stormy(uint8_t z)
{
    return z == 9 || z == 18 || z == 19 || z == 31 || z == 32;
}

static int wind_step(int deg)
{
    if (deg < 0) {
        return 1;                                   /* unknown: neutral */
    }
    deg %= 360;
    if (deg >= 135 && deg <= 225) {
        return 2;                                   /* southerly */
    }
    if (deg >= 315 || deg <= 45) {
        return 0;                                   /* northerly */
    }
    return 1;
}

wx_forecast_t wx_forecast(int32_t slp_milli, const wx_trend_info_t *tr, int wind_deg)
{
    wx_forecast_t f;
    int64_t p10 = slp_milli / 100;                  /* pressure in 0.1 hPa */
    int64_t z = 0;
    int lo = 1, hi = 9;

    memset(&f, 0, sizeof(f));
    f.trend = tr->trend;
    f.conf = tr->conf;
    if (tr->trend == WX_TREND_UNKNOWN || slp_milli < 800000 || slp_milli > 1200000) {
        f.text = "Collecting pressure history";
        return f;
    }
    int w = wind_step(wind_deg);
    if (tr->trend == WX_TREND_FALLING) {
        z = (127000 - 12 * p10) / 1000 + w;
        lo = 1; hi = 9;
    } else if (tr->trend == WX_TREND_STEADY) {
        z = (144000 - 13 * p10) / 1000 + w;
        lo = 10; hi = 19;
    } else {
        z = (185000 - 16 * p10) / 1000 + w;
        lo = 20; hi = 32;
    }
    if (z < lo) { z = lo; }
    if (z > hi) { z = hi; }
    f.valid = true;
    f.z = (uint8_t)z;
    f.text = k_text[z];
    f.rain_expected = rainy(f.z);
    f.storm_risk = stormy(f.z);
    return f;
}

uint32_t wx_advice(const wx_inputs_t *in, const wx_forecast_t *fc, const wx_thresholds_t *thr, uint32_t fungal_s)
{
    uint32_t a = 0u;
    bool rain_soon = fc->valid && fc->rain_expected;

    if ((in->have & WX_HAS_SOIL) != 0u) {
        if (in->soil <= thr->soil_dry && !in->raining && !rain_soon) {
            a |= WX_ADV_IRRIGATE;
        }
        if (in->soil >= thr->soil_wet || (in->soil > thr->soil_dry && rain_soon)) {
            a |= WX_ADV_HOLD_WATER;
        }
    }
    if ((in->have & WX_HAS_T) != 0u && in->t <= thr->frost_warn + 2000 && (in->night || in->t <= thr->frost_warn)) {
        a |= WX_ADV_FROST;
    }
    if (fungal_s >= 6u * 3600u) {
        a |= WX_ADV_FUNGAL;
    }
    if ((in->have & (WX_HAS_T | WX_HAS_RH)) == (WX_HAS_T | WX_HAS_RH) && in->hi >= thr->heat_warn) {
        a |= WX_ADV_HEAT;
    }
    if (rain_soon && !in->raining) {
        a |= WX_ADV_RAIN_SOON;
    }
    return a;
}

size_t wx_advice_names(uint32_t mask, char *out, size_t cap)
{
    static const struct { uint32_t bit; const char *name; } k[] = {
        { WX_ADV_IRRIGATE, "irrigate" }, { WX_ADV_HOLD_WATER, "hold-irrigation" }, { WX_ADV_FROST, "frost-protection" },
        { WX_ADV_FUNGAL, "fungal-risk" }, { WX_ADV_HEAT, "heat-stress" }, { WX_ADV_RAIN_SOON, "rain-soon" },
    };
    size_t n = 0u;

    if (cap == 0u) {
        return 0u;
    }
    out[0] = '\0';
    for (size_t i = 0u; i < sizeof(k) / sizeof(k[0]); i++) {
        if ((mask & k[i].bit) != 0u) {
            n += (size_t)arc_snprintf(out + n, cap - n, "%s%s", (n > 0u) ? "," : "", k[i].name);
            if (n >= cap) {
                return cap - 1u;
            }
        }
    }
    if (n == 0u) {
        n = (size_t)arc_snprintf(out, cap, "none");
    }
    return n;
}
