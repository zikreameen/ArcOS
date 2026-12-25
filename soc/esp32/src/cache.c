/*
 * ESP32 flash cache and MMU through the mask-ROM routines (addresses from ESP-IDF's
 * esp32.rom.ld). The sequence mirrors ESP-IDF's bootloader: disable and flush the cache, program
 * the 64 KiB MMU pages, unmask the instruction/data buses, enable the cache.
 */
#include <arc/soc/cache.h>
#include <arc/soc/regs.h>

typedef int (*mmu_set_fn)(int cpu, int pid, unsigned vaddr, unsigned paddr, int psize, int num);
typedef void (*cache_fn)(int cpu);

#define ROM_CACHE_READ_DISABLE   ((cache_fn)0x40009AB8u)
#define ROM_CACHE_READ_ENABLE    ((cache_fn)0x40009A84u)
#define ROM_CACHE_FLUSH          ((cache_fn)0x40009A14u)
#define ROM_CACHE_FLASH_MMU_SET  ((mmu_set_fn)0x400095E0u)

#define DPORT_PRO_CACHE_CTRL1    0x3FF00044u
#define CACHE_MASK_IRAM0         (1u << 0)
#define CACHE_MASK_DRAM1         (1u << 3)
#define CACHE_MASK_DROM0         (1u << 4)
#define PAGE_SIZE                0x10000u

void arc_soc_xip_begin(void)
{
    ROM_CACHE_READ_DISABLE(0);
    ROM_CACHE_FLUSH(0);
}

arc_status_t arc_soc_xip_map(uint32_t vaddr, uint32_t flash_off, uint32_t size)
{
    if (size == 0u || ((vaddr ^ flash_off) & (PAGE_SIZE - 1u)) != 0u) {
        return ARC_E_INVAL;                    /* the MMU maps whole pages: offsets inside the page must agree */
    }
    uint32_t v = vaddr & ~(PAGE_SIZE - 1u);
    uint32_t p = flash_off & ~(PAGE_SIZE - 1u);
    uint32_t pages = ((vaddr - v) + size + PAGE_SIZE - 1u) / PAGE_SIZE;

    return (ROM_CACHE_FLASH_MMU_SET(0, 0, v, p, 64, (int)pages) == 0) ? ARC_OK : ARC_E_IO;
}

void arc_soc_xip_end(void)
{
    arc_reg_write(DPORT_PRO_CACHE_CTRL1,
                  arc_reg_read(DPORT_PRO_CACHE_CTRL1) & ~(CACHE_MASK_IRAM0 | CACHE_MASK_DRAM1 | CACHE_MASK_DROM0));
    ROM_CACHE_READ_ENABLE(0);
}

void arc_soc_cache_off(void)
{
    ROM_CACHE_READ_DISABLE(0);
}

void arc_soc_cache_on(void)
{
    ROM_CACHE_READ_ENABLE(0);
}
