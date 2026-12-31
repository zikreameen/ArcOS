/*
 * ESP32 ADC1, one-shot conversions through the RTC (SENS) controller. Register layout and the
 * programming sequence follow ESP-IDF's adc_ll.h / adc_oneshot_hal.c for this chip:
 * 12-bit output, data inversion disabled (RAW_DATA_INV = 0: 0 = 0 V, 4095 = ~3.3 V on
 * ESP32-D0WD-V3), 11 dB attenuation (about 0..3.3 V), software-controlled channel select and start.
 */
#include <arc/adc.h>
#include <arc/soc/regs.h>
#include <arc/time.h>

#define SENS_BASE            0x3FF48800u
#define SENS_READ_CTRL       (SENS_BASE + 0x00u)
#define SENS_MEAS_WAIT2      (SENS_BASE + 0x0Cu)
#define SENS_START_FORCE     (SENS_BASE + 0x2Cu)
#define SENS_ATTEN1          (SENS_BASE + 0x34u)
#define SENS_SLAVE_ADDR1     (SENS_BASE + 0x3Cu)
#define SENS_MEAS_START1     (SENS_BASE + 0x54u)

#define READ_CTRL_DATA_INV   (1u << 28)
#define READ_CTRL_DIG_FORCE  (1u << 27)
#define READ_CTRL_SAMPLE_BIT_SHIFT 16u                 /* 3 = 12 bit */
#define START_FORCE_BIT_WIDTH_MASK 3u                  /* [1:0], 3 = 12 bit */
#define WAIT2_FORCE_XPD_SAR_SHIFT  18u                 /* 3 = force the SAR ADC powered up */
#define MEAS_STATUS_SHIFT    22u                       /* 8-bit "ULP is measuring" status */
#define START1_EN_PAD_FORCE  (1u << 31)
#define START1_EN_PAD_SHIFT  19u                       /* 12-bit channel bitmap */
#define START1_EN_PAD_MASK   (0xFFFu << START1_EN_PAD_SHIFT)
#define START1_START_FORCE   (1u << 18)
#define START1_START_SAR     (1u << 17)
#define START1_DONE_SAR      (1u << 16)
#define ATTEN_11DB           3u
#define CONVERT_TIMEOUT_US   2000u

/* ADC1 channel for a GPIO, -1 if the pin is not supported here. */
static int channel_of(uint32_t gpio)
{
    switch (gpio) {
    case 36u: return 0;
    case 39u: return 3;
    case 34u: return 6;
    case 35u: return 7;
    default:  return -1;
    }
}

bool arc_adc_pin_valid(uint32_t gpio)
{
    return channel_of(gpio) >= 0;
}

static bool g_ready;

static void adc_setup(void)
{
    uint32_t v = arc_reg_read(SENS_READ_CTRL);
    v &= ~READ_CTRL_DATA_INV;                                        /* normal (non-inverted) codes: 0 = 0 V, 4095 = ~3.3 V */
    v &= ~READ_CTRL_DIG_FORCE;                                       /* RTC controller, not the digital one */
    v = (v & ~(3u << READ_CTRL_SAMPLE_BIT_SHIFT)) | (3u << READ_CTRL_SAMPLE_BIT_SHIFT);
    arc_reg_write(SENS_READ_CTRL, v);

    v = arc_reg_read(SENS_START_FORCE);
    arc_reg_write(SENS_START_FORCE, v | START_FORCE_BIT_WIDTH_MASK);

    v = arc_reg_read(SENS_MEAS_WAIT2);
    arc_reg_write(SENS_MEAS_WAIT2, v | (3u << WAIT2_FORCE_XPD_SAR_SHIFT));   /* power the SAR ADC */

    v = arc_reg_read(SENS_MEAS_START1);
    arc_reg_write(SENS_MEAS_START1, v | START1_EN_PAD_FORCE | START1_START_FORCE);   /* software channel + start */
    g_ready = true;
}

arc_status_t arc_adc_read_raw(uint32_t gpio, uint32_t *raw)
{
    int ch = channel_of(gpio);

    if (ch < 0 || raw == NULL) {
        return ARC_E_INVAL;
    }
    if (!g_ready) {
        adc_setup();
    }
    uint32_t a = arc_reg_read(SENS_ATTEN1);
    a = (a & ~(3u << (2u * (uint32_t)ch))) | (ATTEN_11DB << (2u * (uint32_t)ch));
    arc_reg_write(SENS_ATTEN1, a);

    uint32_t s = arc_reg_read(SENS_MEAS_START1);
    s = (s & ~START1_EN_PAD_MASK) | ((1u << (uint32_t)ch) << START1_EN_PAD_SHIFT);   /* one channel only */
    s &= ~START1_START_SAR;
    arc_reg_write(SENS_MEAS_START1, s);

    uint32_t waited = 0u;
    while (((arc_reg_read(SENS_SLAVE_ADDR1) >> MEAS_STATUS_SHIFT) & 0xFFu) != 0u) {   /* ULP not using the ADC */
        if (++waited > CONVERT_TIMEOUT_US) {
            return ARC_E_TIMEOUT;
        }
        arc_delay_us(1u);
    }
    arc_reg_write(SENS_MEAS_START1, s);                                  /* start = 0 ... */
    arc_reg_write(SENS_MEAS_START1, s | START1_START_SAR);               /* ... then 1: a new conversion */
    waited = 0u;
    while ((arc_reg_read(SENS_MEAS_START1) & START1_DONE_SAR) == 0u) {
        if (++waited > CONVERT_TIMEOUT_US) {
            arc_reg_write(SENS_MEAS_START1, s);
            return ARC_E_TIMEOUT;
        }
        arc_delay_us(1u);
    }
    *raw = arc_reg_read(SENS_MEAS_START1) & 0xFFFu;
    arc_reg_write(SENS_MEAS_START1, s);
    return ARC_OK;
}
