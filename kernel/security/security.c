/*
 * Z-Lock glue: board id from the chip MAC, state in the flash KV store, randomness and time from
 * the SoC, and a small task that reads admin commands from the console UART.
 */
#include <arc/arch/cpu.h>
#include <arc/config.h>
#include <arc/console.h>
#include <arc/klog.h>
#include <arc/kv.h>
#include <arc/lib/string.h>
#include <arc/security.h>
#include <arc/station.h>
#include <arc/soc/soc.h>
#include <arc/task.h>
#include <arc/time.h>
#include "arc_admin_pub.h"
#include "monocypher.h"

#define LOCK_KEY        "lock.rec"
#define TOWER_KEY       "tower.id"
#define ADMIN_PRIO      6u
#define ADMIN_STACK     4096u
#define LINE_MAX_CHARS  448u

static arc_lock_t g_lock;
static char g_board_id[ARC_LOCK_ID_MAX + 1u];
static bool g_ready;
static bool g_started;

static arc_status_t plat_load(void *ctx, uint8_t *buf, size_t cap, size_t *len)
{
    arc_kv_t *kv = arc_config_store();

    (void)ctx;
    return (kv != NULL) ? arc_kv_get(kv, LOCK_KEY, buf, cap, len) : ARC_E_INVAL;
}

static arc_status_t plat_save(void *ctx, const uint8_t *buf, size_t len)
{
    arc_kv_t *kv = arc_config_store();

    (void)ctx;
    return (kv != NULL) ? arc_kv_set(kv, LOCK_KEY, buf, len) : ARC_E_IO;
}

static arc_status_t plat_store_tower(void *ctx, const char *id)
{
    arc_kv_t *kv = arc_config_store();

    (void)ctx;
    return (kv != NULL) ? arc_kv_set(kv, TOWER_KEY, id, strlen(id)) : ARC_E_IO;
}

static void plat_random(void *ctx, uint8_t *out, size_t n)
{
    static uint32_t counter;
    uint8_t raw[44];
    uint32_t cc = arc_arch_cycle_count();
    uint32_t ticks = arc_tick_count32();

    (void)ctx;
    arc_soc_random(raw, 32u);                         /* hardware generator ... */
    counter++;                                        /* ... mixed with timing so a challenge never repeats */
    memcpy(raw + 32, &cc, 4);
    memcpy(raw + 36, &ticks, 4);
    memcpy(raw + 40, &counter, 4);
    crypto_blake2b(out, n, raw, sizeof(raw));
    crypto_wipe(raw, sizeof(raw));
}

static uint32_t plat_uptime_ms(void *ctx)
{
    uint32_t hz = arc_tick_hz();

    (void)ctx;
    return (hz == 0u) ? 0u : (uint32_t)((uint64_t)arc_tick_count32() * 1000u / hz);
}

static const arc_lock_platform_t k_platform = { plat_load, plat_save, plat_store_tower, plat_random, plat_uptime_ms, NULL };

static void build_board_id(void)
{
    static const char hex[] = "0123456789ABCDEF";
    uint8_t mac[6];
    size_t n = 0u;

    arc_soc_read_mac(mac);
    g_board_id[n++] = 'A'; g_board_id[n++] = 'R'; g_board_id[n++] = 'C'; g_board_id[n++] = '-';
    for (const char *s = ARC_SOC_NAME; *s != '\0' && n < 16u; s++) {
        g_board_id[n++] = (*s >= 'a' && *s <= 'z') ? (char)(*s - 'a' + 'A') : *s;
    }
    g_board_id[n++] = '-';
    for (size_t i = 0u; i < 6u; i++) {
        g_board_id[n++] = hex[mac[i] >> 4];
        g_board_id[n++] = hex[mac[i] & 0xFu];
    }
    g_board_id[n] = '\0';
}

arc_status_t arc_security_init(void)
{
    static const uint8_t admin_pub[32] = ARC_ADMIN_PUBKEY_BYTES;
    char tower[ARC_LOCK_ID_MAX + 1u] = { 0 };
    size_t n = 0u;
    arc_kv_t *kv = arc_config_store();

    build_board_id();
    if (kv != NULL && arc_kv_get(kv, TOWER_KEY, tower, ARC_LOCK_ID_MAX, &n) == ARC_OK && n <= ARC_LOCK_ID_MAX) {
        tower[n] = '\0';
    } else {
        tower[0] = '\0';
    }
    arc_status_t rc = arc_lock_init(&g_lock, &k_platform, admin_pub, g_board_id, tower);
    if (rc != ARC_OK) {
        ARC_LOGE("security", "lock init failed (error %d)", (int)rc);
        return rc;
    }
    g_ready = true;
    ARC_LOGI("security", "board %s, tower %s, state %s", g_board_id, (tower[0] != '\0') ? tower : "-",
             arc_lock_state_name(arc_lock_state(&g_lock)));
    return ARC_OK;
}

bool arc_security_allows(uint32_t caps)
{
    return !g_ready || arc_lock_allows(&g_lock, caps);
}

arc_lock_state_t arc_security_state(void)
{
    return g_ready ? arc_lock_state(&g_lock) : ARC_LOCK_NORMAL;
}

const char *arc_security_board_id(void)
{
    return g_board_id;
}

const char *arc_security_tower_id(void)
{
    return g_lock.tower_id;
}

static void handle_line(char *line)
{
    static char reply[460];
    bool changed = false;

    arc_admin_handle_line(&g_lock, line, reply, sizeof(reply), &changed);
    if (reply[0] == '\0') {
        arc_wx_handle_line(line, reply, sizeof(reply));
    }
    if (reply[0] != '\0') {
        arc_kprintf("%s\n", reply);
    }
    if (changed) {
        ARC_LOGW("security", "restarting to apply the change (board is %s)", arc_lock_state_name(arc_lock_state(&g_lock)));
        arc_task_sleep_ms(300u);                      /* let the reply leave the UART */
        arc_soc_reset();
    }
}

static void admin_task(void *arg)
{
    char line[LINE_MAX_CHARS];
    size_t len = 0u;
    bool overflow = false;

    (void)arg;
    for (;;) {
        int c = arc_soc_uart0_getc();
        if (c < 0) {
            arc_task_sleep_ticks(1u);
            continue;
        }
        uint32_t idle_us = 0u;
        while (idle_us < 3000u) {                     /* a line has started: poll tightly so the FIFO cannot overflow */
            if (c >= 0) {
                idle_us = 0u;
                if (c == '\n') {
                    if (!overflow) {
                        line[len] = '\0';
                        handle_line(line);
                    }
                    len = 0u;
                    overflow = false;
                } else if (c != '\r') {
                    if (len + 1u < sizeof(line)) {
                        line[len++] = (char)c;
                    } else {
                        overflow = true;
                    }
                }
            } else {
                arc_delay_us(50u);
                idle_us += 50u;
            }
            c = arc_soc_uart0_getc();
        }
    }
}

arc_status_t arc_security_start(void)
{
    if (!g_ready || g_started) {
        return g_ready ? ARC_E_BUSY : ARC_E_INVAL;
    }
    arc_status_t rc = arc_task_create(NULL, "admin", admin_task, NULL, ADMIN_PRIO, ADMIN_STACK);
    g_started = (rc == ARC_OK);
    return rc;
}
