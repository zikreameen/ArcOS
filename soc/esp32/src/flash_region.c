/*
 * ESP32 SPI flash window on top of the mask-ROM flash routines (addresses from ESP-IDF's
 * esp32.rom.spiflash.ld). The kernel runs from RAM, so flash operations do not disturb code
 * execution; interrupts stay enabled during erase/write.
 */
#include <arc/soc/flash_region.h>
#include <arc/lib/string.h>
#ifndef ARC_FLASH_ROM_HOOKS
#include <arc/arch/cpu.h>
#include <arc/soc/cache.h>
#endif

#define SECTOR_SIZE      4096u
#define PROTECTED_BELOW  0x100000u               /* boot stage + kernel image */
#define CHUNK_BYTES      64u

/*
 * While the flash chip erases or programs it cannot serve reads, so code and data fetched through
 * the cache would be garbage. Interrupts are masked and the cache is switched off around the ROM
 * call; everything that runs in between (this file, the ROM) lives in IRAM/DRAM.
 */
#ifdef ARC_FLASH_ROM_HOOKS
#define FLASH_BUSY_BEGIN() 0u
#define FLASH_BUSY_END(ps) ((void)(ps))
#else
static inline uint32_t FLASH_BUSY_BEGIN(void)
{
    uint32_t ps = arc_arch_irq_save();

    arc_soc_cache_off();
    return ps;
}
static inline void FLASH_BUSY_END(uint32_t ps)
{
    arc_soc_cache_on();
    arc_arch_irq_restore(ps);
}
#endif

static int32_t g_last_rom_rc;                   /* last non-zero ROM result, for diagnostics */

int32_t arc_flash_last_rom_error(void)
{
    return g_last_rom_rc;
}

#ifdef ARC_FLASH_ROM_HOOKS                        /* host tests substitute the ROM */
extern int32_t arc_test_rom_erase_sector(uint32_t sector);
extern int32_t arc_test_rom_write(uint32_t addr, const uint32_t *src, int32_t len);
extern int32_t arc_test_rom_read(uint32_t addr, uint32_t *dst, int32_t len);
extern int32_t arc_test_rom_config(uint32_t chip_size);
#define ROM_ERASE_SECTOR(s)        arc_test_rom_erase_sector(s)
#define ROM_WRITE(a, src, len)     arc_test_rom_write(a, src, len)
#define ROM_READ(a, dst, len)      arc_test_rom_read(a, dst, len)
#define ROM_CONFIG(size)           arc_test_rom_config(size)
#else
typedef int32_t (*rom_erase_sector_fn)(uint32_t sector_num);
typedef int32_t (*rom_write_fn)(uint32_t target, const uint32_t *src, int32_t len);
typedef int32_t (*rom_read_fn)(uint32_t src, uint32_t *dst, int32_t len);
#define ROM_ERASE_SECTOR(s)        ((rom_erase_sector_fn)0x40062CCCu)(s)
#define ROM_WRITE(a, src, len)     ((rom_write_fn)0x40062D50u)(a, src, len)
#define ROM_READ(a, dst, len)      ((rom_read_fn)0x40062ED8u)(a, dst, len)

/*
 * The ROM erase/write code checks addresses against its own flash-chip descriptor, which the
 * ESP-IDF bootloader fills in at start-up. Our boot stage does not, so do the same here:
 * esp_rom_spiflash_config_param(device id, size, 64 KiB block, 4 KiB sector, 256 B page, 0xFFFF).
 */
typedef int32_t (*rom_config_fn)(uint32_t id, uint32_t size, uint32_t block, uint32_t sector, uint32_t page, uint32_t mask);
#define ROM_FLASHCHIP_DEVICE_ID    (*(volatile const uint32_t *)0x3FFAE270u)      /* g_rom_flashchip.device_id */
#define ROM_CONFIG(size)           ((rom_config_fn)0x40063238u)(ROM_FLASHCHIP_DEVICE_ID, (size), 0x10000u, 0x1000u, 0x100u, 0xFFFFu)
#endif

static arc_status_t region_read(void *ctx, uint32_t off, void *dst, size_t n)
{
    const arc_flash_region_t *r = ctx;
    uint8_t *out = dst;
    uint32_t buf[CHUNK_BYTES / 4u + 1u];

    if (off > r->size || n > r->size - off) {
        return ARC_E_INVAL;
    }
    uint32_t abs = r->base + off;
    while (n > 0u) {
        uint32_t a = abs & ~3u;                               /* the ROM wants aligned address and length */
        uint32_t head = abs - a;
        uint32_t chunk = (n > CHUNK_BYTES - 4u) ? CHUNK_BYTES - 4u : (uint32_t)n;
        uint32_t words = (head + chunk + 3u) / 4u;
        int32_t rrc = ROM_READ(a, buf, (int32_t)(words * 4u));
        if (rrc != 0) {
            g_last_rom_rc = rrc;
            return ARC_E_IO;
        }
        memcpy(out, (const uint8_t *)buf + head, chunk);
        out += chunk;
        abs += chunk;
        n -= chunk;
    }
    return ARC_OK;
}

static arc_status_t region_write(void *ctx, uint32_t off, const void *src, size_t n)
{
    const arc_flash_region_t *r = ctx;
    const uint8_t *in = src;
    uint32_t buf[CHUNK_BYTES / 4u];

    if (((off | (uint32_t)n) & 3u) != 0u || off > r->size || n > r->size - off) {
        return ARC_E_INVAL;
    }
    uint32_t abs = r->base + off;
    while (n > 0u) {
        uint32_t chunk = (n > CHUNK_BYTES) ? CHUNK_BYTES : (uint32_t)n;
        memcpy(buf, in, chunk);                               /* source may be unaligned: bounce through aligned RAM */
        uint32_t ps = FLASH_BUSY_BEGIN();
        int32_t wrc = ROM_WRITE(abs, buf, (int32_t)chunk);
        FLASH_BUSY_END(ps);
        if (wrc != 0) {
            g_last_rom_rc = wrc;
            return ARC_E_IO;
        }
        in += chunk;
        abs += chunk;
        n -= chunk;
    }
    return ARC_OK;
}

static arc_status_t region_erase(void *ctx, uint32_t sector)
{
    const arc_flash_region_t *r = ctx;

    if (sector >= r->size / SECTOR_SIZE) {
        return ARC_E_INVAL;
    }
    uint32_t ps = FLASH_BUSY_BEGIN();
    int32_t erc = ROM_ERASE_SECTOR((r->base / SECTOR_SIZE) + sector);
    FLASH_BUSY_END(ps);
    if (erc != 0) {
        g_last_rom_rc = erc;
        return ARC_E_IO;
    }
    return ARC_OK;
}

arc_status_t arc_flash_region_init(arc_flash_region_t *r, arc_flash_dev_t *dev, uint32_t base,
                                   uint32_t sectors, uint32_t flash_size)
{
    if (r == NULL || dev == NULL || sectors < 2u || (base % SECTOR_SIZE) != 0u || base < PROTECTED_BELOW ||
        sectors > (0xFFFFFFFFu - base) / SECTOR_SIZE || base + sectors * SECTOR_SIZE > flash_size) {
        return ARC_E_INVAL;
    }
    if (ROM_CONFIG(flash_size) != 0) {
        return ARC_E_IO;
    }
    r->base = base;
    r->size = sectors * SECTOR_SIZE;
    dev->sector_size = SECTOR_SIZE;
    dev->sector_count = sectors;
    dev->read = region_read;
    dev->write = region_write;
    dev->erase = region_erase;
    dev->ctx = r;
    return ARC_OK;
}
