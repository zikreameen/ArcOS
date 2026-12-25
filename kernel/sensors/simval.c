/*
 * Simulated value sensor: reports a configured number as a channel. For demos, for testing the
 * station without hardware, and for exercising alerts:
 *     sensor soil type=simval channel=moisture value=20 [slope=-5]
 * value is in the channel's unit (20 = 20 %), slope in units per hour of uptime.
 */
#include <arc/heap.h>
#include <arc/lib/string.h>
#include <arc/sensor.h>
#include <arc/time.h>
#include <arc/wx.h>

typedef struct {
    int32_t base_milli;
    int32_t slope_milli_per_hour;
    char channel[ARC_CFG_VAL_LEN];
} simval_t;

static arc_status_t simval_create(arc_sensor_t *s, const arc_cfg_entry_t *cfg)
{
    const char *channel = arc_cfg_get(cfg, "channel");
    const char *value = arc_cfg_get(cfg, "value");
    const char *slope = arc_cfg_get(cfg, "slope");
    int32_t v = 0;
    int32_t sl = 0;

    if (channel == NULL || value == NULL || !wx_parse_milli(value, &v) || (slope != NULL && !wx_parse_milli(slope, &sl))) {
        return ARC_E_INVAL;
    }
    simval_t *d = arc_calloc(1u, sizeof(*d));
    if (d == NULL) {
        return ARC_E_NOMEM;
    }
    d->base_milli = v;
    d->slope_milli_per_hour = sl;
    memcpy(d->channel, channel, strlen(channel) + 1u);
    s->priv = d;
    return arc_sensor_add_channel(s, d->channel, "");
}

static arc_status_t simval_sample(arc_sensor_t *s)
{
    const simval_t *d = (const simval_t *)s->priv;
    int64_t hours_x1000 = (int64_t)(arc_uptime_ms() / 3600u);        /* uptime in thousandths of an hour */

    s->ch[0].milli = d->base_milli + (int32_t)((int64_t)d->slope_milli_per_hour * hours_x1000 / 1000);
    return ARC_OK;
}

const arc_driver_t arc_drv_simval = { "simval", simval_create, simval_sample };
