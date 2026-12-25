#ifndef ARC_SOC_FLASH_REGION_H
#define ARC_SOC_FLASH_REGION_H

#include <arc/flash_dev.h>

/* A writable window of the SPI flash (for the KV store, logs, OTA staging). */
typedef struct {
    uint32_t base;              /* absolute flash address, sector aligned */
    uint32_t size;
} arc_flash_region_t;

/*
 * Bind dev to the flash window [base, base + sectors * 4096). Refuses windows that are not sector
 * aligned, lie below 1 MiB (boot stage and kernel image live there) or exceed flash_size.
 * Not re-entrant: access one region from one task at a time (erase takes up to ~400 ms).
 */
arc_status_t arc_flash_region_init(arc_flash_region_t *r, arc_flash_dev_t *dev, uint32_t base,
                                   uint32_t sectors, uint32_t flash_size);

/* Last error code returned by the mask-ROM flash routines (0 = none), for diagnostics. */
int32_t arc_flash_last_rom_error(void);

#endif /* ARC_SOC_FLASH_REGION_H */
