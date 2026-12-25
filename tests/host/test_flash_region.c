/* Host test of the ESP32 flash window wrapper against a fake ROM (NOR semantics, alignment checks). */
#include <arc/soc/flash_region.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FLASH_SIZE 0x400000u
static uint8_t *g_flash;
static int g_failures;
static int g_erase_calls, g_write_calls;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL %s (line %d)\n", m, __LINE__); g_failures++; } } while (0)

static bool g_configured;
int32_t arc_test_rom_config(uint32_t chip_size) { g_configured = (chip_size == FLASH_SIZE); return 0; }

int32_t arc_test_rom_erase_sector(uint32_t sector)
{
    g_erase_calls++;
    if (!g_configured) { return 1; }                          /* like the real ROM before esp_rom_spiflash_config_param */
    if ((sector + 1u) * 4096u > FLASH_SIZE) { return 1; }
    memset(g_flash + sector * 4096u, 0xFF, 4096u);
    return 0;
}
int32_t arc_test_rom_write(uint32_t addr, const uint32_t *src, int32_t len)
{
    g_write_calls++;
    if (!g_configured) { return 1; }
    if ((addr & 3u) != 0u || (len & 3) != 0 || ((uintptr_t)src & 3u) != 0u) { printf("ROM contract violated (write)\n"); abort(); }
    if (addr + (uint32_t)len > FLASH_SIZE) { return 1; }
    const uint8_t *s = (const uint8_t *)src;
    for (int32_t i = 0; i < len; i++) { g_flash[addr + (uint32_t)i] &= s[i]; }
    return 0;
}
int32_t arc_test_rom_read(uint32_t addr, uint32_t *dst, int32_t len)
{
    if ((addr & 3u) != 0u || (len & 3) != 0 || ((uintptr_t)dst & 3u) != 0u) { printf("ROM contract violated (read)\n"); abort(); }
    if (addr + (uint32_t)len > FLASH_SIZE) { return 1; }
    memcpy(dst, g_flash + addr, (size_t)len);
    return 0;
}

int main(void)
{
    arc_flash_region_t r;
    arc_flash_dev_t d;
    uint8_t out[300], in[300];

    g_flash = malloc(FLASH_SIZE);
    memset(g_flash, 0xFF, FLASH_SIZE);
    memcpy(g_flash, "BOOTSTAGE", 9);                             /* must never be touched */
    memcpy(g_flash + 0x10000, "KERNEL", 6);

    CHECK(arc_flash_region_init(&r, &d, 0x10000u, 4u, FLASH_SIZE) == ARC_E_INVAL && !g_configured, "a refused window does not touch the ROM");
    CHECK(arc_flash_region_init(&r, &d, 0x3F0000u, 4u, FLASH_SIZE) == ARC_OK && g_configured && d.sector_count == 4u && d.sector_size == 4096u, "valid window");
    CHECK(arc_flash_region_init(&r, &d, 0x10000u, 4u, FLASH_SIZE) == ARC_E_INVAL, "window over the kernel refused");
    CHECK(arc_flash_region_init(&r, &d, 0x0u, 4u, FLASH_SIZE) == ARC_E_INVAL, "window over the boot stage refused");
    CHECK(arc_flash_region_init(&r, &d, 0x3F0100u, 4u, FLASH_SIZE) == ARC_E_INVAL, "unaligned base refused");
    CHECK(arc_flash_region_init(&r, &d, 0x3F0000u, 100u, FLASH_SIZE) == ARC_E_INVAL, "window past the end of flash refused");
    CHECK(arc_flash_region_init(&r, &d, 0x3F0000u, 1u, FLASH_SIZE) == ARC_E_INVAL, "single sector refused");
    CHECK(arc_flash_region_init(&r, &d, 0x3F0000u, 4u, FLASH_SIZE) == ARC_OK, "re-init");

    CHECK(d.erase(d.ctx, 0u) == ARC_OK && d.erase(d.ctx, 3u) == ARC_OK && d.erase(d.ctx, 4u) == ARC_E_INVAL, "erase inside the window only");
    for (size_t i = 0; i < sizeof(in); i++) { in[i] = (uint8_t)(i * 7u + 1u); }
    CHECK(d.write(d.ctx, 8u, in, 292u) == ARC_OK, "aligned write of 292 bytes (multi-chunk, unaligned source buffer)");
    CHECK(d.read(d.ctx, 8u, out, 292u) == ARC_OK && memcmp(in, out, 292u) == 0, "read-back identical");
    CHECK(d.read(d.ctx, 11u, out, 13u) == ARC_OK && memcmp(out, in + 3, 13u) == 0, "unaligned read of 13 bytes at offset 11");
    CHECK(d.read(d.ctx, 1u, out, 1u) == ARC_OK && out[0] == 0xFFu, "single byte read");
    CHECK(d.write(d.ctx, 2u, in, 4u) == ARC_E_INVAL && d.write(d.ctx, 4u, in, 3u) == ARC_E_INVAL, "unaligned write refused");
    CHECK(d.write(d.ctx, 16384u - 4u, in, 8u) == ARC_E_INVAL && d.read(d.ctx, 16380u, out, 8u) == ARC_E_INVAL, "access past the window refused");
    uint8_t zero[4] = { 0 };
    CHECK(d.write(d.ctx, 8u, zero, 4u) == ARC_OK && d.read(d.ctx, 8u, out, 4u) == ARC_OK && out[0] == 0 && out[3] == 0, "write only clears bits");
    CHECK(memcmp(g_flash, "BOOTSTAGE", 9) == 0 && memcmp(g_flash + 0x10000, "KERNEL", 6) == 0, "boot stage and kernel untouched");
    CHECK(g_erase_calls > 0 && g_write_calls > 4, "the ROM routines were used (chunked writes)");

    printf(g_failures == 0 ? "flash region host tests: ALL PASS\n" : "flash region host tests: %d FAILURE(S)\n", g_failures);
    free(g_flash);
    return g_failures != 0;
}
