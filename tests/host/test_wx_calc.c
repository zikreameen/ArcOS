/* Host tests for the fixed-point weather maths against double-precision libm. */
#include <arc/wx.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int g_failures;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL %s (line %d)\n", m, __LINE__); g_failures++; } } while (0)

static double ref_es(double t) { return 6.1094 * exp(17.625 * t / (t + 243.04)); }
static double ref_td(double t, double rh)
{
    double g = log(rh / 100.0) + 17.625 * t / (243.04 + t);
    return 243.04 * g / (17.625 - g);
}
static double ref_slp(double p, double t, double h)
{
    return p * pow(1.0 - 0.0065 * h / (t + 0.0065 * h + 273.15), -5.257);
}
static double ref_hi(double tc, double rh)
{
    if (tc < 26.7) { return tc; }
    double t = tc * 9.0 / 5.0 + 32.0;
    double hi = -42.379 + 2.04901523 * t + 10.14333127 * rh - 0.22475541 * t * rh - 0.00683783 * t * t - 0.05481717 * rh * rh +
                0.00122874 * t * t * rh + 0.00085282 * t * rh * rh - 0.00000199 * t * t * rh * rh;
    if (rh < 13 && t >= 80 && t <= 112) { hi -= ((13 - rh) / 4.0) * sqrt((17 - fabs(t - 95.0)) / 17.0); }
    else if (rh > 85 && t >= 80 && t <= 87) { hi += ((rh - 85) / 10.0) * ((87 - t) / 5.0); }
    return (hi - 32.0) * 5.0 / 9.0;
}

int main(void)
{
    double worst_ln = 0, worst_exp = 0;
    for (double x = 0.01; x < 30000.0; x *= 1.07) {
        double got = wx_fx_ln((uint32_t)(x * 65536.0)) / 65536.0;
        double err = fabs(got - log((double)(uint32_t)(x * 65536.0) / 65536.0));
        if (err > worst_ln) { worst_ln = err; }
    }
    for (double x = -11.0; x < 10.3; x += 0.013) {
        double got = wx_fx_exp((int32_t)(x * 65536.0)) / 65536.0;
        double want = exp((int32_t)(x * 65536.0) / 65536.0);
        double err = fabs(got - want) * 65536.0 - want * 65536.0 * 3e-5;       /* LSBs beyond a 3e-5 relative error */
        if (err > worst_exp) { worst_exp = err; }
    }
    CHECK(worst_ln < 2e-5, "ln accuracy");
    CHECK(worst_exp < 2.0, "exp accuracy: within 2 LSB plus 3e-5 relative");
    CHECK(wx_fx_exp(wx_fx_ln(3 * 65536)) > 3 * 65536 - 40 && wx_fx_exp(wx_fx_ln(3 * 65536)) < 3 * 65536 + 40, "exp(ln(3)) = 3");

    double w_es = 0, w_td = 0, w_hi = 0, w_slp = 0, w_vpd = 0;
    int w_hi_t = 0, w_hi_rh = 0;
    for (int t = -30; t <= 55; t += 1) {
        for (int rh = 5; rh <= 100; rh += 5) {
            double e = fabs(wx_sat_vapor(t * 1000) / 1000.0 - ref_es(t));
            if (e > w_es) { w_es = e; }
            e = fabs(wx_dew_point(t * 1000, rh * 1000) / 1000.0 - ref_td(t, rh));
            if (e > w_td) { w_td = e; }
            e = fabs(wx_heat_index(t * 1000, rh * 1000) / 1000.0 - ref_hi(t, rh));
            if (e > w_hi && t <= 50) { w_hi = e; w_hi_t = t; w_hi_rh = rh; }
            double vpd = ref_es(t) * (1.0 - rh / 100.0);
            e = fabs(wx_vpd(t * 1000, rh * 1000) / 1000.0 - vpd);
            if (e > w_vpd) { w_vpd = e; }
        }
    }
    for (int h = 0; h <= 3000; h += 150) {
        for (int t = -10; t <= 40; t += 10) {
            double e = fabs(wx_sea_level_pressure(1000000 - h * 100, t * 1000, h) / 1000.0 - ref_slp(1000.0 - h * 0.1, t, h));
            if (e > w_slp) { w_slp = e; }
        }
    }
    printf("heat index worst at %d C / %d %%\n", w_hi_t, w_hi_rh);
    printf("worst errors: ln %.2g, exp %.2g (LSB), es %.3f hPa, dew point %.3f C, heat index %.3f C, vpd %.3f hPa, sea-level %.3f hPa\n",
           worst_ln, worst_exp, w_es, w_td, w_hi, w_vpd, w_slp);
    CHECK(w_es < 0.05, "saturation vapour pressure within 0.05 hPa");
    CHECK(w_td < 0.08, "dew point within 0.08 C");
    CHECK(w_hi < 0.08, "heat index within 0.08 C of the formula");
    CHECK(w_vpd < 0.05, "vapour pressure deficit within 0.05 hPa");
    CHECK(w_slp < 0.06, "sea-level pressure within 0.06 hPa");

    /* published reference points */
    CHECK(abs(wx_dew_point(20000, 50000) - 9270) < 120, "20 C / 50 %RH -> dew point about 9.3 C");
    CHECK(abs(wx_dew_point(25000, 100000) - 25000) < 60, "saturated air: dew point equals the temperature");
    CHECK(abs(wx_sat_vapor(20000) - 23390) < 120, "es(20 C) about 23.4 hPa");
    CHECK(abs(wx_sea_level_pressure(954600, 15000, 500) - 1013000) < 1500, "954.6 hPa at 500 m is about 1013 hPa at sea level");
    int hi_f = (int)(wx_heat_index(37778, 65000) / 1000.0 * 9.0 / 5.0 + 32.0 + 0.5);                       /* NWS chart: 100 F, 65 % -> 136 F? chart value ~ 136 */
    CHECK(hi_f >= 133 && hi_f <= 139, "NWS chart region: 100 F at 65 % RH is about 136 F");
    int hi2 = (int)(wx_heat_index(32222, 40000) / 1000.0 * 9.0 / 5.0 + 32.0 + 0.5);                        /* 90 F, 40 % -> 91 F */
    CHECK(hi2 >= 90 && hi2 <= 93, "NWS chart: 90 F at 40 % RH is about 91 F");
    CHECK(wx_heat_index(20000, 90000) == 20000, "no heat index in cool weather");

    printf(g_failures == 0 ? "weather maths host tests: ALL PASS\n" : "weather maths host tests: %d FAILURE(S)\n", g_failures);
    return g_failures != 0;
}
