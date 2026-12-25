# Memory map and execute-in-place (XIP)

The boot stage verifies the signed kernel image, copies its RAM segments, **maps its flash segments through the
cache/MMU**, and jumps to the kernel.

| Region | Address | Holds |
|---|---|---|
| IRAM (kernel) | `0x40090000`, 64 KiB | vectors, scheduler, interrupts, tick, heap, flash/cache control |
| DRAM (kernel) | `0x3FFC0000`, 128 KiB | data, bss, stacks, heap |
| IROM (flash, via cache) | `0x400D0000...` | services, drivers, crypto, self-tests (see the linker script) |
| DROM (flash, via cache) | `0x3F400000...` | read-only data of the flash-resident code |

Rules for code that stays in IRAM: it runs in interrupt context, or while the flash chip is busy (erase/write switch the
cache off and mask interrupts), so it must not call into flash-resident code or read flash-resident data.
Which objects go to flash is decided by path patterns at the top of `soc/esp32/ld/esp32.ld.in`.

The image format (version 2) marks flash segments by their address window. They are covered by the signature
and the payload hash like everything else; the image builder checks the 64 KiB page-offset rule that the MMU needs.
`make XIP=0` links everything into RAM (the layout before XIP).
