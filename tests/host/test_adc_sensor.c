/* Host test of the analog sensor calibration maths against a scripted ADC. */
#include <arc/adc.h>
#include <arc/heap.h>
#include <arc/klog.h>
#include <arc/sensor.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL %s (line %d)\n", m, __LINE__); g_failures++; } } while (0)

void arc_panic(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); abort(); }
void arc_klog(arc_log_level_t l, const char *t, const char *f, ...) { (void)l; (void)t; (void)f; }
void arc_delay_us(uint32_t us) { (void)us; }
arc_i2c_bus_t *arc_bus_find(const char *n) { (void)n; return NULL; }

static uint32_t g_script[64];
static uint32_t g_n, g_pos;
static arc_status_t g_fail = ARC_OK;
bool arc_adc_pin_valid(uint32_t gpio) { return gpio == 36u || gpio == 39u || gpio == 34u || gpio == 35u; }
arc_status_t arc_adc_read_raw(uint32_t gpio, uint32_t *raw)
{
    (void)gpio;
    if (g_fail != ARC_OK) { return g_fail; }
    *raw = g_script[g_pos++ % g_n];
    return ARC_OK;
}

static void fill(uint32_t v, uint32_t n) { for (uint32_t i = 0; i < n; i++) { g_script[i] = v; } g_n = n; g_pos = 0; }

static void make_entry(arc_cfg_entry_t *e, const char *pin, const char *dry, const char *wet, const char *extra_key, const char *extra_val)
{
    memset(e, 0, sizeof(*e));
    strcpy(e->directive, "sensor"); strcpy(e->name, "soil");
    strcpy(e->kv[0].key, "pin"); strcpy(e->kv[0].val, pin);
    strcpy(e->kv[1].key, "dry"); strcpy(e->kv[1].val, dry);
    strcpy(e->kv[2].key, "wet"); strcpy(e->kv[2].val, wet);
    e->nkv = 3;
    if (extra_key != NULL) { strcpy(e->kv[3].key, extra_key); strcpy(e->kv[3].val, extra_val); e->nkv = 4; }
}

int main(void)
{
    static uint8_t heap_mem[16 * 1024] __attribute__((aligned(16)));
    arc_cfg_entry_t e;
    arc_sensor_t s;

    (void)arc_heap_init(heap_mem, sizeof(heap_mem));

    make_entry(&e, "36", "3200", "1200", "channel", "moisture");
    memset(&s, 0, sizeof(s));
    CHECK(arc_drv_adc.create(&s, &e) == ARC_OK && s.nch == 2u && strcmp(s.ch[0].name, "moisture") == 0 && strcmp(s.ch[1].name, "moisture_raw") == 0, "created with two channels");
    fill(3200, 16); CHECK(arc_drv_adc.sample(&s) == ARC_OK && s.ch[0].milli == 0, "dry reading = 0 %");
    fill(1200, 16); CHECK(arc_drv_adc.sample(&s) == ARC_OK && s.ch[0].milli == 100000, "wet reading = 100 %");
    fill(2200, 16); CHECK(arc_drv_adc.sample(&s) == ARC_OK && s.ch[0].milli == 50000 && s.ch[1].milli == 2200000, "midpoint = 50 %, raw exposed");
    fill(4095, 16); CHECK(arc_drv_adc.sample(&s) == ARC_OK && s.ch[0].milli == 0, "above dry clamps to 0 %");
    fill(0, 16);    CHECK(arc_drv_adc.sample(&s) == ARC_OK && s.ch[0].milli == 100000, "beyond wet clamps to 100 %");

    /* spikes are dropped: one high and one low outlier among 2200s */
    for (int i = 0; i < 16; i++) { g_script[i] = 2200; }
    g_script[3] = 4095; g_script[9] = 0; g_n = 16; g_pos = 0;
    CHECK(arc_drv_adc.sample(&s) == ARC_OK && s.ch[0].milli == 50000, "highest and lowest conversions are discarded");

    g_fail = ARC_E_TIMEOUT;
    CHECK(arc_drv_adc.sample(&s) == ARC_E_TIMEOUT, "converter failure is reported");
    g_fail = ARC_OK;
    arc_free(s.priv);

    /* reversed wiring: wet reads higher than dry */
    make_entry(&e, "39", "500", "3500", NULL, NULL);
    memset(&s, 0, sizeof(s));
    CHECK(arc_drv_adc.create(&s, &e) == ARC_OK && strcmp(s.ch[0].name, "level") == 0, "default channel name");
    fill(2000, 16); CHECK(arc_drv_adc.sample(&s) == ARC_OK && s.ch[0].milli == 50000, "works when wet > dry");
    arc_free(s.priv);

    /* few samples: plain mean */
    make_entry(&e, "34", "0", "1000", "samples", "2");
    memset(&s, 0, sizeof(s));
    CHECK(arc_drv_adc.create(&s, &e) == ARC_OK, "two samples");
    g_script[0] = 200; g_script[1] = 400; g_n = 2; g_pos = 0;
    CHECK(arc_drv_adc.sample(&s) == ARC_OK && s.ch[0].milli == 30000, "plain mean for fewer than four samples");
    arc_free(s.priv);

    make_entry(&e, "27", "3200", "1200", NULL, NULL);   memset(&s, 0, sizeof(s)); CHECK(arc_drv_adc.create(&s, &e) == ARC_E_INVAL, "non-ADC pin refused");
    make_entry(&e, "36", "1000", "1000", NULL, NULL);   CHECK(arc_drv_adc.create(&s, &e) == ARC_E_INVAL, "dry == wet refused");
    make_entry(&e, "36", "5000", "1000", NULL, NULL);   CHECK(arc_drv_adc.create(&s, &e) == ARC_E_INVAL, "raw value above 4095 refused");
    make_entry(&e, "36", "3200", "1200", "samples", "0"); CHECK(arc_drv_adc.create(&s, &e) == ARC_E_INVAL, "zero samples refused");
    make_entry(&e, "36", "3200", "1200", "samples", "999"); CHECK(arc_drv_adc.create(&s, &e) == ARC_E_INVAL, "too many samples refused");
    make_entry(&e, "36", "abc", "1200", NULL, NULL);    CHECK(arc_drv_adc.create(&s, &e) == ARC_E_INVAL, "malformed number refused");
    e.nkv = 1;                                          CHECK(arc_drv_adc.create(&s, &e) == ARC_E_INVAL, "missing dry/wet refused");

    printf(g_failures == 0 ? "adc sensor host tests: ALL PASS\n" : "adc sensor host tests: %d FAILURE(S)\n", g_failures);
    return g_failures != 0;
}
