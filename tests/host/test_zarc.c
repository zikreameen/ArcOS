/* Host test of the .zarc sandboxed app container & bytecode VM. */
#include <arc/zarc.h>
#include <stdio.h>
#include <string.h>
#include <zlib.h>

static int g_failures;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL %s (line %d)\n", m, __LINE__); g_failures++; } } while (0)

typedef struct {
    int32_t logs[8];
    int nlogs;
    uint32_t last_pin, last_val;
    uint32_t slept_ms;
    int32_t fake_adc;
} fake_host_t;

static void h_sleep(void *c, uint32_t ms) { ((fake_host_t *)c)->slept_ms += ms; }
static void h_log(void *c, const char *name, int32_t v) { (void)name; fake_host_t *f = c; if (f->nlogs < 8) { f->logs[f->nlogs++] = v; } }
static void h_gset(void *c, uint32_t p, uint32_t v) { fake_host_t *f = c; f->last_pin = p; f->last_val = v; }
static int32_t h_gget(void *c, uint32_t p) { (void)c; (void)p; return 1; }
static int32_t h_adc(void *c, uint32_t p) { (void)p; return ((fake_host_t *)c)->fake_adc; }

static uint32_t calc_crc(const uint8_t *p, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    while (n-- > 0u) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++) { crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u))); }
    }
    return ~crc;
}

static size_t build_zarc(uint8_t *out, const char *name, const uint8_t *code, size_t clen)
{
    memset(out, 0, ARC_ZARC_HDR_SIZE + clen);
    uint32_t magic = ARC_ZARC_MAGIC;
    uint16_t ver = ARC_ZARC_VERSION;
    uint32_t len32 = (uint32_t)clen;
    uint32_t crc = calc_crc(code, clen);
    memcpy(out + 0, &magic, 4);
    memcpy(out + 4, &ver, 2);
    memcpy(out + 8, &len32, 4);
    memcpy(out + 12, &crc, 4);
    strncpy((char *)(out + 16), name, ARC_ZARC_NAME_LEN - 1);
    memcpy(out + ARC_ZARC_HDR_SIZE, code, clen);
    return ARC_ZARC_HDR_SIZE + clen;
}

int main(void)
{
    fake_host_t fh = { .fake_adc = 1400 };
    arc_zarc_host_t host = { h_sleep, h_log, h_gset, h_gget, h_adc, &fh };
    uint8_t img[256];

    /* Program: read ADC(36), if < 2000 -> GPIO_SET(2, 1), log(1), sleep(500), halt */
    const uint8_t prog[] = {
        ZARC_OP_PUSH_I32, 36, 0, 0, 0,
        ZARC_OP_SYSCALL, ZARC_SYS_ADC_READ,
        ZARC_OP_PUSH_I32, 0xD0, 0x07, 0, 0,   /* 2000 */
        ZARC_OP_CMP_LT,
        ZARC_OP_JZ, 31, 0,                    /* skip to HALT if not < 2000 */
        ZARC_OP_PUSH_I32, 2, 0, 0, 0,
        ZARC_OP_PUSH_I32, 1, 0, 0, 0,
        ZARC_OP_SYSCALL, ZARC_SYS_GPIO_SET,
        ZARC_OP_PUSH_I32, 1, 0, 0, 0,
        ZARC_OP_SYSCALL, ZARC_SYS_LOG_I32,
        ZARC_OP_PUSH_I32, 0xF4, 0x01, 0, 0,   /* 500 ms */
        ZARC_OP_SYSCALL, ZARC_SYS_SLEEP_MS,
        ZARC_OP_HALT
    };
    size_t sz = build_zarc(img, "rain_alarm", prog, sizeof(prog));
    CHECK(arc_zarc_run(img, sz, &host, 1000) == ARC_OK, "valid .zarc app runs");
    CHECK(fh.last_pin == 2 && fh.last_val == 1 && fh.nlogs == 1 && fh.logs[0] == 1 && fh.slept_ms == 500, "syscalls executed");

    /* Corrupt CRC */
    img[ARC_ZARC_HDR_SIZE] ^= 0xFF;
    CHECK(arc_zarc_run(img, sz, &host, 1000) == ARC_E_IO, "corrupt .zarc rejected");

    /* Bad magic */
    img[0] = 'X';
    CHECK(arc_zarc_run(img, sz, &host, 1000) == ARC_E_INVAL, "bad magic rejected");

    /* Division by zero protection */
    const uint8_t div0[] = { ZARC_OP_PUSH_I32, 10, 0, 0, 0, ZARC_OP_PUSH_I32, 0, 0, 0, 0, ZARC_OP_DIV, ZARC_OP_HALT };
    sz = build_zarc(img, "div0", div0, sizeof(div0));
    CHECK(arc_zarc_run(img, sz, &host, 1000) == ARC_E_INVAL, "div by zero caught safely");

    /* Infinite loop protection */
    const uint8_t loop[] = { ZARC_OP_JMP, 0, 0 };
    sz = build_zarc(img, "inf_loop", loop, sizeof(loop));
    CHECK(arc_zarc_run(img, sz, &host, 100) == ARC_E_TIMEOUT, "infinite loop stopped by sandbox");

    printf(g_failures == 0 ? "zarc vm host tests: ALL PASS\n" : "zarc vm host tests: %d FAILURE(S)\n", g_failures);
    return g_failures != 0;
}
