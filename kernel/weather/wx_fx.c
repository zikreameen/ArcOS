/* Q16 natural log and exponential with 64-bit internals: about 1e-6 relative accuracy. */
#include <arc/wx.h>

#define Q30_ONE   (1ll << 30)
#define LN2_Q30   744261118ll                       /* ln 2 * 2^30 */

/* ln of x given with `frac` fractional bits (x > 0); result Q30. */
static int64_t ln_core(uint64_t x, int frac)
{
    int msb = 63;

    while (((x >> msb) & 1u) == 0u) {
        msb--;
    }
    int64_t m = (msb <= 30) ? (int64_t)(x << (30 - msb)) : (int64_t)(x >> (msb - 30));   /* mantissa in [1, 2), Q30 */
    int64_t k = (int64_t)msb - frac;                                                      /* x = m * 2^k */
    int64_t s = ((m - Q30_ONE) << 30) / (m + Q30_ONE);                                    /* (m-1)/(m+1) <= 1/3 */
    int64_t s2 = (s * s) >> 30;
    int64_t term = s;
    int64_t sum = 0;

    for (int n = 1; n <= 15; n += 2) {                                                    /* 2 * atanh(s) */
        sum += term / n;
        term = (term * s2) >> 30;
    }
    return k * LN2_Q30 + 2 * sum;
}

int32_t wx_fx_ln(uint32_t x_q16)
{
    if (x_q16 == 0u) {
        return INT32_MIN;
    }
    return (int32_t)((ln_core(x_q16, 16) + (1ll << 13)) >> 14);                           /* Q30 -> Q16 */
}

int64_t wx_fx_ln_q30(uint64_t x_q30)
{
    return (x_q30 == 0u) ? INT64_MIN : ln_core(x_q30, 30);
}

int32_t wx_fx_exp(int32_t x_q16)
{
    return wx_fx_exp_q30((int64_t)x_q16 * 16384);
}

int32_t wx_fx_exp_q30(int64_t x)
{
    if (x > (10ll * 65536 + 22000) * 16384) {                        /* exp(10.33) is the Q16 maximum */
        return INT32_MAX;
    }
    if (x < -12ll * 65536 * 16384) {
        return 0;
    }
    int64_t k = (x >= 0) ? (x + LN2_Q30 / 2) / LN2_Q30 : -((-x + LN2_Q30 / 2) / LN2_Q30);
    int64_t r = x - k * LN2_Q30;                                     /* |r| <= ln2/2 */
    int64_t term = Q30_ONE;
    int64_t sum = Q30_ONE;

    for (int n = 1; n <= 10; n++) {
        term = ((term * r) >> 30) / n;
        sum += term;
    }
    if (k >= 0) {
        sum <<= k;
    } else {
        sum >>= -k;
    }
    int64_t q16 = (sum + (1ll << 13)) >> 14;
    return (q16 > INT32_MAX) ? INT32_MAX : (int32_t)q16;
}
