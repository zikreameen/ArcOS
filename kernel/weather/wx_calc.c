/*
 * Derived weather quantities. Formulas: Magnus (Alduchov and Eskridge) for vapour pressure and
 * dew point, the NWS Rothfusz regression with its two adjustments for the heat index, the
 * hypsometric reduction of station pressure to sea level.
 */
#include <arc/wx.h>

#define Q16 65536ll

static int64_t milli_to_q16(int32_t m)
{
    return ((int64_t)m * Q16) / 1000;
}

static int32_t q16_to_milli(int64_t q)
{
    return (int32_t)((q * 1000 + ((q >= 0) ? Q16 / 2 : -Q16 / 2)) / Q16);
}

/* 17.625 T / (243.04 + T), Q16 */
static int64_t magnus_arg(int32_t t_milli)
{
    int64_t t = milli_to_q16(t_milli);
    int64_t den = t + (243040ll * Q16) / 1000;

    return ((t * 17625 / 1000) * Q16) / den;
}

int32_t wx_sat_vapor(int32_t t_milli)
{
    int64_t e = wx_fx_exp((int32_t)magnus_arg(t_milli));            /* Q16 */

    return q16_to_milli((e * 61094) / 10000);
}

static int32_t clamp_rh(int32_t rh_milli)
{
    return (rh_milli < 1000) ? 1000 : (rh_milli > 100000) ? 100000 : rh_milli;
}

int32_t wx_dew_point(int32_t t_milli, int32_t rh_milli)
{
    int64_t rh_q16 = ((int64_t)clamp_rh(rh_milli) * Q16) / 100000;
    int64_t gamma = wx_fx_ln((uint32_t)rh_q16) + magnus_arg(t_milli);
    int64_t b = (17625ll * Q16) / 1000;
    int64_t a = (243040ll * Q16) / 1000;

    return q16_to_milli((a * gamma) / (b - gamma));
}

int32_t wx_vpd(int32_t t_milli, int32_t rh_milli)
{
    int64_t es = wx_sat_vapor(t_milli);

    return (int32_t)(es - (es * clamp_rh(rh_milli)) / 100000);
}

static int64_t isqrt64(int64_t v)
{
    int64_t r = 0;
    int64_t bit = 1ll << 40;

    if (v <= 0) {
        return 0;
    }
    while (bit > v) {
        bit >>= 2;
    }
    while (bit != 0) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return r;
}

/* (coefficient scaled by 2^32) * (value in Q16) -> Q16 */
static int64_t cmul(int64_t coef_q32, int64_t x_q16)
{
    return (coef_q32 * x_q16) >> 32;
}

#define C32(x) ((int64_t)((x) * 4294967296.0 + ((x) >= 0 ? 0.5 : -0.5)))

int32_t wx_heat_index(int32_t t_milli, int32_t rh_milli)
{
    if (t_milli < 26700) {
        return t_milli;                             /* below 80 F the index is not defined: equals the air temperature */
    }
    int64_t tf = (milli_to_q16(t_milli) * 9) / 5 + 32 * Q16;           /* deg F, Q16 */
    int64_t rh = milli_to_q16(clamp_rh(rh_milli));
    int64_t t2 = (tf * tf) >> 16;
    int64_t r2 = (rh * rh) >> 16;
    int64_t tr = (tf * rh) >> 16;
    int64_t t2r = (t2 * rh) >> 16;
    int64_t tr2 = (tf * r2) >> 16;
    int64_t t2r2 = (t2r * rh) >> 16;
    int64_t hi = -42 * Q16 - cmul(C32(0.379), Q16);
    hi += cmul(C32(2.04901523), tf) + cmul(C32(10.14333127), rh) - cmul(C32(0.22475541), tr) - cmul(C32(0.00683783), t2)
          - cmul(C32(0.05481717), r2) + cmul(C32(0.00122874), t2r) + cmul(C32(0.00085282), tr2) - cmul(C32(0.00000199), t2r2);
    if (rh < 13 * Q16 && tf >= 80 * Q16 && tf <= 112 * Q16) {           /* dry-air adjustment */
        int64_t a = tf - 95 * Q16;
        int64_t d = (a < 0) ? -a : a;
        int64_t root = isqrt64(((17 * Q16 - d) / 17) * Q16);            /* sqrt((17 - |T-95|)/17) in Q16 */
        hi -= (((13 * Q16 - rh) / 4) * root) >> 16;
    } else if (rh > 85 * Q16 && tf >= 80 * Q16 && tf <= 87 * Q16) {     /* humid-air adjustment */
        hi += (((rh - 85 * Q16) / 10) * ((87 * Q16 - tf) / 5)) >> 16;
    }
    int64_t hc = ((hi - 32 * Q16) * 5) / 9;
    return q16_to_milli(hc);
}

int32_t wx_sea_level_pressure(int32_t p_milli, int32_t t_milli, int32_t altitude_m)
{
    if (altitude_m == 0) {
        return p_milli;
    }
    /* Q30 throughout, so that the 5.257 power keeps its precision (altitude limited to keep 64 bits safe) */
    int64_t h = (altitude_m > 4000) ? 4000 : (altitude_m < -500) ? -500 : altitude_m;
    int64_t lh = h * 65 * (1ll << 30) / 10000;                                           /* 0.0065 * h */
    int64_t tk = ((int64_t)t_milli * (1ll << 30)) / 1000 + (27315ll * (1ll << 30)) / 100;
    int64_t ratio28 = (lh * (1ll << 28)) / (tk + lh);                                    /* 0.0065h / (T + 0.0065h + 273.15) */
    int64_t base = ((1ll << 28) - ratio28) * 4;                                          /* Q30 */
    int64_t exponent = -(5257ll * wx_fx_ln_q30((uint64_t)base)) / 1000;
    int64_t factor = wx_fx_exp_q30(exponent);

    return (int32_t)(((int64_t)p_milli * factor + Q16 / 2) / Q16);
}
