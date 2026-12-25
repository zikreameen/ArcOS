#ifndef ARC_SOC_CACHE_H
#define ARC_SOC_CACHE_H

#include <arc/types.h>

/*
 * Flash cache / MMU control (execute-in-place). The boot stage maps the kernel's flash-resident
 * segments with xip_begin / xip_map / xip_end before handing over. The kernel switches the cache
 * off around flash erase/write (code in flash cannot run while the flash chip is busy).
 */
void arc_soc_xip_begin(void);                                  /* cache off, ready to (re)map */
arc_status_t arc_soc_xip_map(uint32_t vaddr, uint32_t flash_off, uint32_t size);
void arc_soc_xip_end(void);                                    /* unmask the buses, cache on */

void arc_soc_cache_off(void);                                  /* around flash erase/write only */
void arc_soc_cache_on(void);

#endif /* ARC_SOC_CACHE_H */
