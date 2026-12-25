/* ESP32 hardware random number register (WDEV_RND_REG, ESP-IDF wdev_reg.h). */
#include <arc/soc/regs.h>
#include <arc/soc/soc.h>

#define WDEV_RND_REG 0x60035144u

/*
 * Without the radio running the generator is not a certified TRNG; callers mix in timing and a
 * counter (see Z-Lock) and must not use this alone for long-term secrets.
 */
void arc_soc_random(uint8_t *out, size_t n)
{
    uint32_t word = 0u;

    for (size_t i = 0u; i < n; i++) {
        if ((i & 3u) == 0u) {
            word = arc_reg_read(WDEV_RND_REG);
        }
        out[i] = (uint8_t)(word >> (8u * (i & 3u)));
    }
}
