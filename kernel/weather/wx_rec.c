/* Fixed-size log records. Integers are little endian; unused bytes are zero. */
#include <arc/wx.h>
#include <arc/lib/string.h>

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static uint32_t get16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }

uint8_t wx_rec_type(const uint8_t in[WX_REC_SIZE])
{
    return in[0];
}

void wx_rec_pack_hourly(uint8_t out[WX_REC_SIZE], const wx_hourly_t *h, bool clock_synced)
{
    memset(out, 0, WX_REC_SIZE);
    out[0] = WX_REC_HOURLY;
    out[1] = clock_synced ? 1u : 0u;
    put16(out + 2, h->samples);
    put16(out + 4, h->rain_samples);
    put32(out + 8, h->hour);
    put32(out + 12, (uint32_t)h->t_min);
    put32(out + 16, (uint32_t)h->t_avg);
    put32(out + 20, (uint32_t)h->t_max);
    put32(out + 24, (uint32_t)h->rh_avg);
    put32(out + 28, (uint32_t)h->p_avg);
    put32(out + 32, (uint32_t)h->soil_avg);
    put32(out + 36, (uint32_t)h->batt_avg);
}

bool wx_rec_unpack_hourly(const uint8_t in[WX_REC_SIZE], wx_hourly_t *h, bool *clock_synced)
{
    if (in[0] != WX_REC_HOURLY) {
        return false;
    }
    memset(h, 0, sizeof(*h));
    h->valid = true;
    *clock_synced = (in[1] & 1u) != 0u;
    h->samples = (uint16_t)get16(in + 2);
    h->rain_samples = (uint16_t)get16(in + 4);
    h->hour = get32(in + 8);
    h->t_min = (int32_t)get32(in + 12);
    h->t_avg = (int32_t)get32(in + 16);
    h->t_max = (int32_t)get32(in + 20);
    h->rh_avg = (int32_t)get32(in + 24);
    h->p_avg = (int32_t)get32(in + 28);
    h->soil_avg = (int32_t)get32(in + 32);
    h->batt_avg = (int32_t)get32(in + 36);
    return true;
}

void wx_rec_pack_alert(uint8_t out[WX_REC_SIZE], const wx_event_t *ev, uint32_t unix_s)
{
    memset(out, 0, WX_REC_SIZE);
    out[0] = WX_REC_ALERT;
    out[1] = (unix_s != 0u) ? 1u : 0u;
    out[2] = (uint8_t)ev->id;
    out[3] = (uint8_t)ev->level;
    out[4] = (uint8_t)ev->type;
    put32(out + 8, ev->time_s);
    put32(out + 12, unix_s);
    put32(out + 16, (uint32_t)ev->value);
}

bool wx_rec_unpack_alert(const uint8_t in[WX_REC_SIZE], wx_event_t *ev, uint32_t *unix_s)
{
    if (in[0] != WX_REC_ALERT || in[2] >= (uint8_t)WX_AL_COUNT || in[3] > (uint8_t)WX_LVL_SEVERE || in[4] > (uint8_t)WX_EV_REMIND) {
        return false;
    }
    ev->id = (wx_alert_id_t)in[2];
    ev->level = (wx_level_t)in[3];
    ev->type = (wx_event_type_t)in[4];
    ev->time_s = get32(in + 8);
    *unix_s = get32(in + 12);
    ev->value = (int32_t)get32(in + 16);
    return true;
}
