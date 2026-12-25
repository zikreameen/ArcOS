#ifndef ARC_BOOT_IMAGE_LOADER_H
#define ARC_BOOT_IMAGE_LOADER_H
#include <stdint.h>
typedef enum {
    ARC_IMG_OK = 0,
    ARC_IMG_E_READ,        /* flash read failed */
    ARC_IMG_E_NO_IMAGE,    /* magic/format not recognised (blank or foreign flash) */
    ARC_IMG_E_SIGNATURE,   /* header signature invalid */
    ARC_IMG_E_VERSION,     /* image older than the minimum allowed (rollback)
*/
    ARC_IMG_E_LAYOUT,      /* segment/entry outside the permitted memory */
    ARC_IMG_E_HASH         /* payload does not match the signed hash */
} arc_image_status_t;
typedef struct {
    uint32_t entry;
    uint32_t image_version;
    uint32_t payload_size;
    uint8_t payload_sha512[64];
    uint32_t xip_bytes;          /* bytes of the image that stay in flash (mapped, not copied) */
} arc_image_info_t;
/*
 * Verify and load the image stored at flash_offset into RAM. On any failure the
 * destination memory is wiped and nothing is executed.
 */
arc_image_status_t arc_image_load(uint32_t flash_offset, const uint8_t pubkey[32],
                                  uint32_t min_version, arc_image_info_t *info);
/*
 * After a successful arc_image_load(): map the image's flash-resident segments (code and
 * read-only data) into the CPU address space and enable the cache. Returns 0 on success.
 */
int arc_image_map_xip(uint32_t flash_offset);
const char *arc_image_status_str(arc_image_status_t status);
#endif /* ARC_BOOT_IMAGE_LOADER_H */
