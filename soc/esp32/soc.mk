ARCH := xtensa
CROSS_DEFAULT := xtensa-esp32-elf-
CPU_FLAGS := -mlongcalls -mtext-section-literals
LD_TEMPLATE := soc/esp32/ld/esp32.ld.in
SOC_INC := -Isoc/esp32/include
SOC_SRCS := soc/esp32/src/soc_init.c soc/esp32/src/uart.c soc/esp32/src/wdt.c \
            soc/esp32/src/efuse.c soc/esp32/src/reset.c soc/esp32/src/spi_flash_rom.c \
            soc/esp32/src/clock.c soc/esp32/src/gpio.c soc/esp32/src/adc.c soc/esp32/src/flash_region.c soc/esp32/src/cache.c soc/esp32/src/random.c soc/esp32/src/uart_port.c

# RAM windows. Boot stage runs low; the kernel image is loaded above it
# (keep in sync with boot/boot_config.h).
BOOT_LD_DEFS   := -DIRAM_ORG=0x40080000 -DIRAM_LEN=0x10000 -DDRAM_ORG=0x3FFB0000 -DDRAM_LEN=0x10000 -DSTACK_SIZE=0x3000
KERNEL_LD_DEFS := -DIRAM_ORG=0x40090000 -DIRAM_LEN=0x10000 -DDRAM_ORG=0x3FFC0000 -DDRAM_LEN=0x20000 -DSTACK_SIZE=0x2000
ESPTOOL_CHIP := esp32
FLASH_MODE := dio
FLASH_FREQ := 40m
FLASH_SIZE := 4MB
BOOT_OFFSET := 0x1000
KERNEL_OFFSET := 0x10000

# Execute-in-place: services, drivers and crypto stay in flash and run through the cache, which keeps the
# kernel's 64 KiB of instruction RAM for the scheduler, interrupts and flash control. XIP=0 links everything
# into RAM instead (the layout of releases before XIP; it fits only the smaller, non-self-test kernel).
XIP ?= 1
ifeq ($(XIP),1)
KERNEL_LD_DEFS += -DIROM_ORG=0x400D0000 -DIROM_LEN=0x330000 -DDROM_ORG=0x3F400000 -DDROM_LEN=0x400000
endif
