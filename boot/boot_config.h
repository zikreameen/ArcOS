#ifndef ARC_BOOT_CONFIG_H
#define ARC_BOOT_CONFIG_H
/* Flash offset of the kernel image (partition table arrives in a later stage).
*/
#define ARC_KERNEL_FLASH_OFFSET   0x10000u
/* Oldest kernel image version the boot stage accepts (rollback floor). */
#ifndef ARC_MIN_KERNEL_VERSION
#define ARC_MIN_KERNEL_VERSION    1u
#endif
/*
 * RAM the kernel image may occupy. The boot stage's own IRAM/DRAM lies below
 * these windows, so loading can never overwrite running boot code.
 */
#define ARC_KERNEL_IRAM_BASE      0x40090000u
#define ARC_KERNEL_IRAM_SIZE      0x00010000u
#define ARC_KERNEL_DRAM_BASE      0x3FFC0000u
#define ARC_KERNEL_DRAM_SIZE      0x00020000u
/*
 * Flash-mapped (XIP) windows: code and read-only data that stay in flash and are read through the
 * cache/MMU. The MMU maps 64 KiB pages, so an XIP segment's virtual address must have the same
 * offset inside its 64 KiB page as its data has in flash (the image builder guarantees this).
 */
#define ARC_KERNEL_IROM_BASE      0x400D0000u
#define ARC_KERNEL_IROM_SIZE      0x00330000u
#define ARC_KERNEL_DROM_BASE      0x3F400000u
#define ARC_KERNEL_DROM_SIZE      0x00400000u
#define ARC_XIP_PAGE_SIZE         0x00010000u
#if (ARC_KERNEL_FLASH_OFFSET % ARC_XIP_PAGE_SIZE) != 0u
#error "the kernel image must start on a 64 KiB flash page"
#endif
#endif /* ARC_BOOT_CONFIG_H */
