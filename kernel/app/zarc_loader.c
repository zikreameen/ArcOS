/*
 * Flash .zarc App Loader: checks 0x3E0000 for an installed .zarc app, verifies CRC32,
 * and launches it in a dedicated sandboxed RTOS task.
 */
#include <arc/adc.h>
#include <arc/gpio.h>
#include <arc/heap.h>
#include <arc/klog.h>
#include <arc/soc/flash.h>
#include <arc/task.h>
#include <arc/zarc.h>

#ifndef ARC_ZARC_FLASH_BASE
#define ARC_ZARC_FLASH_BASE 0x3E0000u
#endif
#ifndef ARC_ZARC_MAX_BYTES
#define ARC_ZARC_MAX_BYTES  8192u
#endif

static void z_sleep_ms(void *ctx, uint32_t ms) { (void)ctx; arc_task_sleep_ms(ms); }
static void z_log_i32(void *ctx, const char *app, int32_t val) { (void)ctx; ARC_LOGI("zarc", "[%s] %d", app, (int)val); }
static void z_gpio_set(void *ctx, uint32_t pin, uint32_t val)
{
    (void)ctx;
    (void)arc_gpio_config(pin, ARC_GPIO_OUTPUT, ARC_GPIO_PULL_NONE);
    arc_gpio_write(pin, val != 0u);
}
static int32_t z_gpio_get(void *ctx, uint32_t pin)
{
    (void)ctx;
    (void)arc_gpio_config(pin, ARC_GPIO_INPUT, ARC_GPIO_PULL_UP);
    return arc_gpio_read(pin) ? 1 : 0;
}
static int32_t z_adc_read(void *ctx, uint32_t pin)
{
    (void)ctx;
    uint32_t raw = 0u;
    return (arc_adc_read_raw(pin, &raw) == ARC_OK) ? (int32_t)raw : -1;
}

typedef struct {
    uint8_t *img;
    size_t len;
} zarc_arg_t;

static void zarc_task(void *arg)
{
    zarc_arg_t *za = (zarc_arg_t *)arg;
    static const arc_zarc_host_t host = { z_sleep_ms, z_log_i32, z_gpio_set, z_gpio_get, z_adc_read, NULL };
    arc_status_t rc = arc_zarc_run(za->img, za->len, &host, 0u);
    ARC_LOGI("zarc", "app exited (status %d)", (int)rc);
    arc_free(za->img);
    arc_free(za);
    arc_task_exit();
}

void arc_zarc_boot(void)
{
    uint8_t hdr_buf[ARC_ZARC_HDR_SIZE];
    arc_zarc_hdr_t hdr;

    if (arc_soc_flash_read(ARC_ZARC_FLASH_BASE, hdr_buf, sizeof(hdr_buf)) != ARC_OK) {
        return;
    }
    uint32_t magic = (uint32_t)hdr_buf[0] | ((uint32_t)hdr_buf[1] << 8) |
                     ((uint32_t)hdr_buf[2] << 16) | ((uint32_t)hdr_buf[3] << 24);
    if (magic != ARC_ZARC_MAGIC) {
        return;  /* empty slot (0xFFFFFFFF) or no .zarc app installed */
    }
    uint32_t clen = (uint32_t)hdr_buf[8] | ((uint32_t)hdr_buf[9] << 8) |
                    ((uint32_t)hdr_buf[10] << 16) | ((uint32_t)hdr_buf[11] << 24);
    size_t total = ARC_ZARC_HDR_SIZE + (size_t)clen;
    size_t aligned = (total + 3u) & ~3u;
    if (clen == 0u || aligned > ARC_ZARC_MAX_BYTES) {
        ARC_LOGW("zarc", "invalid app size %u", (unsigned)clen);
        return;
    }
    uint8_t *img = arc_malloc(aligned);
    zarc_arg_t *za = arc_malloc(sizeof(*za));
    if (img == NULL || za == NULL) {
        arc_free(img);
        arc_free(za);
        return;
    }
    if (arc_soc_flash_read(ARC_ZARC_FLASH_BASE, img, aligned) != ARC_OK ||
        arc_zarc_verify(img, total, &hdr) != ARC_OK) {
        ARC_LOGW("zarc", "app at 0x%x failed verification", (unsigned)ARC_ZARC_FLASH_BASE);
        arc_free(img);
        arc_free(za);
        return;
    }
    za->img = img;
    za->len = total;
    if (arc_task_create(NULL, "zarc_app", zarc_task, za, ARC_PRIO_NORMAL, 4096u) != ARC_OK) {
        arc_free(img);
        arc_free(za);
        return;
    }
    ARC_LOGI("zarc", "launched app '%s' (%u bytes)", hdr.name, (unsigned)total);
}
