/*
 * Persistent configuration: mounts the flash KV store on a window at the end of the flash and
 * counts boots as a visible proof that data survives resets and power loss.
 */
#include "kinit.h"
#include <arc/config.h>
#include <arc/klog.h>
#include <arc/lib/string.h>
#include <arc/soc/flash_region.h>

#ifndef ARC_KV_ENABLE
#define ARC_KV_ENABLE 1
#endif
#ifndef ARC_FLASH_SIZE
#define ARC_FLASH_SIZE 0x400000u                    /* 4 MiB: standard ESP32-WROOM-32 */
#endif
#ifndef ARC_KV_SECTORS
#define ARC_KV_SECTORS 4u
#endif
#ifndef ARC_KV_FLASH_BASE
#define ARC_KV_FLASH_BASE (ARC_FLASH_SIZE - 0x10000u)    /* last 64 KiB; the store uses the first sectors of it */
#endif

static arc_flash_region_t g_region;
static arc_flash_dev_t g_dev;
static arc_kv_t g_kv;
static bool g_ok;

arc_kv_t *arc_config_store(void)
{
    return g_ok ? &g_kv : NULL;
}

void arc_config_init(void)
{
#if ARC_KV_ENABLE
    uint32_t boots = 0u;
    size_t n = 0u;
    arc_status_t rc = arc_flash_region_init(&g_region, &g_dev, ARC_KV_FLASH_BASE, ARC_KV_SECTORS, ARC_FLASH_SIZE);

    if (rc == ARC_OK) {
        rc = arc_kv_mount(&g_kv, &g_dev);
    }
    if (rc != ARC_OK) {
        ARC_LOGE("config", "persistent store unavailable (error %d, flash ROM code %d)", (int)rc,
                 (int)arc_flash_last_rom_error());
        return;
    }
    g_ok = true;
    if (arc_kv_get(&g_kv, "boot.count", &boots, sizeof(boots), &n) != ARC_OK || n != sizeof(boots)) {
        boots = 0u;
    }
    boots++;
    if (arc_kv_set(&g_kv, "boot.count", &boots, sizeof(boots)) != ARC_OK) {
        ARC_LOGW("config", "could not update the boot counter");
    }
    ARC_LOGI("config", "store ok at 0x%x (%u sectors), boot count %u", (unsigned)ARC_KV_FLASH_BASE,
             (unsigned)ARC_KV_SECTORS, (unsigned)boots);
#endif
}
