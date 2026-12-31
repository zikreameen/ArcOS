# ZarkOS - top level build
# Two images: the boot stage (flash 0x1000) and the signed kernel image (flash 0x10000).
# Usage: make [BOARD=wroom32_devkit] [CROSS=xtensa-esp32-elf-] [V=1]
#        all | flash-image | run-qemu | test | size | clean | keys
.DEFAULT_GOAL := all
BOARD    ?= wroom32_devkit
BUILD    ?= build/$(BOARD)
V        ?= 0
include board/$(BOARD)/board.mk
include soc/$(SOC)/soc.mk
include arch/$(ARCH)/arch.mk
CROSS    ?= $(CROSS_DEFAULT)
CC       := $(CROSS)gcc
SIZE     := $(CROSS)size
ESPTOOL  ?= python3 -m esptool
PYTHON   ?= python3
# Signing. Development key is generated on first build and is git-ignored.
KEYDIR         ?= keys
SIGN_KEY       ?= $(KEYDIR)/arc_dev.key
PUB_KEY        ?= $(KEYDIR)/arc_dev.pub
KERNEL_VERSION ?= 1
SENSORS_CFG    ?= board/$(BOARD)/sensors.cfg
# Z-Lock administrator key (the board only trusts commands signed by it). Dev key is generated on first build.
ADMIN_KEY      ?= $(KEYDIR)/zarc_admin.key
ADMIN_PUB      ?= $(KEYDIR)/zarc_admin.pub
GEN            := $(BUILD)/generated
ARC_VERSION  := $(shell cat VERSION)
ARC_BUILD_ID := $(shell git rev-parse --short=12 HEAD 2>/dev/null || echo nogit)
# Extra defines for both images: make EXTRA_DEFS="-DARC_BOOT_SELFTEST=1"
EXTRA_DEFS ?=
BOOT_SRCS   := boot/arc_boot.c boot/image_loader.c
KERNEL_SRCS := kernel/init/main.c kernel/init/banner.c kernel/init/selftest.c \
               kernel/init/selftest_sched.c kernel/init/selftest_svc.c kernel/init/selftest_sensors.c \
               kernel/irq/irq.c kernel/time/tick.c kernel/mm/heap.c \
               kernel/sched/sched.c kernel/sched/sync.c \
               kernel/sched/queue.c kernel/sched/evt.c kernel/sched/timer.c kernel/sched/wdt.c \
               kernel/drivers/i2c.c kernel/drivers/i2c_soft.c kernel/sensors/cfg.c kernel/sensors/channel.c \
               kernel/sensors/sensor.c kernel/sensors/bmx280.c kernel/sensors/gpio_sensor.c kernel/sensors/sim.c \
               kernel/storage/kv.c kernel/net/at.c kernel/net/modem.c kernel/sensors/adc_sensor.c kernel/init/config.c kernel/net/at_uart.c \
               kernel/security/lock.c kernel/security/admin_proto.c kernel/security/security.c \
               kernel/weather/wx_fx.c kernel/weather/wx_calc.c kernel/weather/wx_hist.c kernel/weather/wx_forecast.c \
               kernel/weather/wx_alert.c kernel/weather/wx_ind.c kernel/weather/wx_cfg.c kernel/weather/wx_engine.c kernel/weather/wx_rec.c \
               kernel/weather/wx_station.c kernel/sensors/simval.c kernel/storage/flog.c kernel/app/zarc_vm.c kernel/app/zarc_loader.c \
               $(GEN)/sensors_cfg.c
SHARED_SRCS := kernel/log/console.c kernel/log/klog.c kernel/panic/panic.c \
               lib/string.c lib/printf.c $(ARCH_SRCS) $(SOC_SRCS) $(BOARD_SRCS)
TP_SRCS     := third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c
INCLUDES := -Ikernel/include -Ilib/include $(ARCH_INC) $(SOC_INC) -Iboard/$(BOARD) \
               -Iboot -Ikernel/init -Ikernel/sensors -I$(GEN) -Ithird_party/monocypher
DEFS := -DARC_VERSION_STRING=\"$(ARC_VERSION)\" -DARC_BUILD_ID=\"$(ARC_BUILD_ID)\" \
               -DARC_BOARD_NAME=\"$(BOARD)\" -DARC_SOC_NAME=\"$(SOC)\" $(EXTRA_DEFS)
WARN := -Wall -Wextra -Werror -Wshadow -Wundef -Wvla -Wformat=2 -Wstrict-prototypes \
               -Wmissing-prototypes -Wold-style-definition -Wredundant-decls -Wcast-align
COMMON_CFLAGS := -std=c17 -Os -g3 -ffreestanding -fno-common -fno-pic -fno-stack-protector \
               -ffunction-sections -fdata-sections -fno-delete-null-pointer-checks \
               $(CPU_FLAGS) $(INCLUDES) $(DEFS) -MMD -MP
CFLAGS    := $(COMMON_CFLAGS) $(WARN)
TP_CFLAGS := $(COMMON_CFLAGS) -w -DBLAKE2_NO_UNROLLING   # vetted third-party code (not held to our warnings); compact BLAKE2b: -17 KiB of IRAM
ASFLAGS   := -x assembler-with-cpp $(CPU_FLAGS) $(INCLUDES) $(DEFS) -MMD -MP
LDFLAGS   := -nostdlib -static -Wl,--gc-sections -Wl,--no-warn-rwx-segments $(CPU_FLAGS)
ifeq ($(V),0)
  Q := @
endif
# $(1)=image name  $(2)=sources  $(3)=linker defs  $(4)=C entry symbol
define IMAGE_RULES
$(1)_OBJS := $$(patsubst %.S,$$(BUILD)/$(1)/%.o,$$(patsubst %.c,$$(BUILD)/$(1)/%.o,$(2)))
$$(BUILD)/$(1)/%.o: %.c | $$(GEN)/arc_pubkey.h $$(GEN)/arc_admin_pub.h
	@mkdir -p $$(dir $$@)
	@echo "  CC   [$(1)] $$<"
	$$(Q)$$(CC) $$(CFLAGS) -c $$< -o $$@
$$(BUILD)/$(1)/third_party/%.o: third_party/%.c
	@mkdir -p $$(dir $$@)
	@echo "  CC   [$(1)] $$<"
	$$(Q)$$(CC) $$(TP_CFLAGS) -c $$< -o $$@
$$(BUILD)/$(1)/%.o: %.S | $$(GEN)/arc_pubkey.h $$(GEN)/arc_admin_pub.h
	@mkdir -p $$(dir $$@)
	@echo "  AS   [$(1)] $$<"
	$$(Q)$$(CC) $$(ASFLAGS) -DARC_C_ENTRY=$(4) -c $$< -o $$@
$$(BUILD)/$(1)/image.ld: $$(LD_TEMPLATE)
	@mkdir -p $$(dir $$@)
	$$(Q)$$(CC) -E -P -x c $(3) $$< -o $$@
$$(BUILD)/$(1)/arc_$(1).elf: $$($(1)_OBJS) $$(BUILD)/$(1)/image.ld
	@echo "  LD   $$@"
	$$(Q)$$(CC) $$(LDFLAGS) -T $$(BUILD)/$(1)/image.ld -Wl,-Map=$$(BUILD)/$(1)/arc_$(1).map \
	  $$($(1)_OBJS) -lgcc -o $$@
-include $$($(1)_OBJS:.o=.d)
endef
$(eval $(call IMAGE_RULES,boot,$(BOOT_SRCS) $(SHARED_SRCS) $(TP_SRCS),$(BOOT_LD_DEFS),arc_boot_main))
$(eval $(call IMAGE_RULES,kernel,$(KERNEL_SRCS) $(SHARED_SRCS) $(TP_SRCS),$(KERNEL_LD_DEFS),arc_kernel_entry))
.PHONY: all image flash-image run-qemu test test-host test-qemu size clean keys
all: image
image: $(BUILD)/boot/arc_boot.bin $(BUILD)/kernel/arc_kernel.arcimg
keys: $(SIGN_KEY) $(ADMIN_KEY)
$(SIGN_KEY) $(PUB_KEY):
	$(PYTHON) tools/arc_keygen.py gen --out $(basename $(SIGN_KEY))

$(GEN)/sensors_cfg.c: $(SENSORS_CFG) tools/embed_text.py
	@mkdir -p $(dir $@)
	$(Q)$(PYTHON) tools/embed_text.py $(SENSORS_CFG) $@ arc_sensors_cfg_text

$(ADMIN_KEY) $(ADMIN_PUB):
	$(PYTHON) tools/zarc_admin.py gen-key --out $(basename $(ADMIN_KEY)) --no-passphrase

$(GEN)/arc_admin_pub.h: $(ADMIN_PUB) tools/zarc_admin.py
	@mkdir -p $(dir $@)
	$(Q)$(PYTHON) tools/zarc_admin.py header --pub $(ADMIN_PUB) --out $@

$(GEN)/arc_pubkey.h: $(PUB_KEY) tools/arc_keygen.py
	@mkdir -p $(dir $@)
	$(Q)$(PYTHON) tools/arc_keygen.py header --pub $(PUB_KEY) --out $@
# Boot stage: ESP image format, loaded by the chip ROM from 0x1000.
$(BUILD)/boot/arc_boot.bin: $(BUILD)/boot/arc_boot.elf
	@echo "  IMG  $@"
	$(Q)$(ESPTOOL) --chip $(ESPTOOL_CHIP) elf2image --flash-mode $(FLASH_MODE) \
               --flash-freq $(FLASH_FREQ) --flash-size $(FLASH_SIZE) -o $@ $< >/dev/null
# Kernel: signed ARCK image, verified by the boot stage.
$(BUILD)/kernel/arc_kernel.arcimg: $(BUILD)/kernel/arc_kernel.elf $(SIGN_KEY) tools/arc_mkimage.py
	@echo "  SIGN $@"
	$(Q)$(PYTHON) tools/arc_mkimage.py $< --key $(SIGN_KEY) --version $(KERNEL_VERSION) -o $@
$(BUILD)/flash.bin: image
	@echo "  FLASH $@"
	$(Q)$(ESPTOOL) --chip $(ESPTOOL_CHIP) merge-bin -o $@ --pad-to-size $(FLASH_SIZE) \
	  --flash-mode $(FLASH_MODE) --flash-freq $(FLASH_FREQ) --flash-size $(FLASH_SIZE) \
	  $(BOOT_OFFSET) $(BUILD)/boot/arc_boot.bin $(KERNEL_OFFSET) $(BUILD)/kernel/arc_kernel.arcimg >/dev/null
flash-image: $(BUILD)/flash.bin
run-qemu: $(BUILD)/flash.bin
	tools/run_qemu.sh $(BUILD)/flash.bin
HOSTCC ?= gcc

test: test-host test-qemu

# Host-side unit tests (AddressSanitizer + UBSan) for hardware-independent kernel code.
test-host:
	@mkdir -p build/host
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
	  -fno-sanitize-recover=undefined -Itests/host/shim -Ikernel/include -Ilib/include \
	  tests/host/test_heap.c kernel/mm/heap.c -o build/host/test_heap
	build/host/test_heap
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
	  -fno-sanitize-recover=undefined -Itests/host/shim -Ikernel/include -Ilib/include -Ikernel/sensors \
	  tests/host/test_sensors.c kernel/sensors/cfg.c kernel/sensors/channel.c kernel/sensors/bmx280.c \
	  kernel/sensors/gpio_sensor.c kernel/drivers/i2c.c kernel/drivers/i2c_soft.c kernel/mm/heap.c -lm \
	  -o build/host/test_sensors
	build/host/test_sensors
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
	  -fno-sanitize-recover=undefined -Itests/host/shim -Ikernel/include -Ilib/include \
	  tests/host/test_kv.c kernel/storage/kv.c -o build/host/test_kv
	build/host/test_kv
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
	  -fno-sanitize-recover=undefined -Itests/host/shim -Ikernel/include -Ilib/include \
	  tests/host/test_at.c kernel/net/at.c kernel/net/modem.c lib/printf.c lib/string.c -o build/host/test_at
	build/host/test_at
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
	  -fno-sanitize-recover=undefined -Itests/host/shim -Ikernel/include -Ilib/include \
	  tests/host/test_adc_sensor.c kernel/sensors/adc_sensor.c kernel/sensors/channel.c kernel/sensors/cfg.c \
	  kernel/mm/heap.c lib/printf.c lib/string.c -o build/host/test_adc_sensor
	build/host/test_adc_sensor
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
	  -fno-sanitize-recover=undefined -DARC_FLASH_ROM_HOOKS -Itests/host/shim -Ikernel/include -Ilib/include \
	  -Isoc/esp32/include tests/host/test_flash_region.c soc/esp32/src/flash_region.c lib/string.c \
	  -o build/host/test_flash_region
	build/host/test_flash_region
	$(HOSTCC) -std=c17 -O1 -w -c third_party/monocypher/monocypher.c -o build/host/mc.o
	$(HOSTCC) -std=c17 -O1 -w -Ithird_party/monocypher -c third_party/monocypher/monocypher-ed25519.c -o build/host/mc25519.o
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
	  -fno-sanitize-recover=undefined -Itests/host/shim -Ikernel/include -Ilib/include -Ithird_party/monocypher \
	  tests/host/test_lock.c kernel/security/lock.c kernel/security/admin_proto.c lib/printf.c lib/string.c \
	  build/host/mc.o build/host/mc25519.o -o build/host/test_lock
	build/host/test_lock
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
	  -fno-sanitize-recover=undefined -Itests/host/shim -Ikernel/include -Ilib/include tests/host/test_wx_calc.c \
	  kernel/weather/wx_fx.c kernel/weather/wx_calc.c -lm -o build/host/test_wx_calc
	build/host/test_wx_calc
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
	  -fno-sanitize-recover=undefined -Itests/host/shim -Ikernel/include -Ilib/include tests/host/test_wx.c \
	  kernel/weather/wx_fx.c kernel/weather/wx_calc.c kernel/weather/wx_hist.c kernel/weather/wx_forecast.c \
	  kernel/weather/wx_alert.c kernel/weather/wx_ind.c kernel/weather/wx_cfg.c kernel/weather/wx_engine.c \
	  kernel/weather/wx_rec.c lib/printf.c lib/string.c -o build/host/test_wx
	build/host/test_wx
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
	  -fno-sanitize-recover=undefined -Itests/host/shim -Ikernel/include -Ilib/include \
	  tests/host/test_zarc.c kernel/app/zarc_vm.c lib/string.c \
	  -o build/host/test_zarc
	build/host/test_zarc
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
	  -fno-sanitize-recover=undefined -Itests/host/shim -Ikernel/include -Ilib/include tests/host/test_flog.c \
	  kernel/storage/flog.c lib/string.c -o build/host/test_flog
	build/host/test_flog

test-qemu:
	$(PYTHON) tests/qemu/test_boot.py
size: image
	$(SIZE) -A $(BUILD)/boot/arc_boot.elf $(BUILD)/kernel/arc_kernel.elf
clean:
	rm -rf build

# Package a production-signed release:
#   make release VERSION=0.1.0 PROD_KEY=~/arc-prod-keys/arc_prod.key.enc
VERSION  ?= 0.1.0
PROD_PUB ?= $(KEYDIR)/arc_prod.pub
PROD_ADMIN_PUB ?= $(KEYDIR)/zarc_admin_prod.pub
.PHONY: release
release:
	@test -n "$(PROD_KEY)" || { echo "ERROR: PROD_KEY is required (e.g. make release VERSION=$(VERSION) PROD_KEY=~/arc-prod-keys/arc_prod.key.enc)"; exit 1; }
	@test -f "$(PROD_KEY)" || { echo "ERROR: PROD_KEY not found: $(PROD_KEY)"; exit 1; }
	@test -f "$(PROD_PUB)" || { echo "ERROR: PROD_PUB not found: $(PROD_PUB). Generate with: python3 tools/arc_prodkey.py gen --key-out $(PROD_KEY) --pub-out $(PROD_PUB)"; exit 1; }
	@test -f "$(PROD_ADMIN_PUB)" || { echo "ERROR: PROD_ADMIN_PUB not found: $(PROD_ADMIN_PUB). Generate the production admin key OFFLINE: python3 tools/zarc_admin.py gen-key --out <offline-dir>/zarc_admin_prod"; exit 1; }
	@if cmp -s "$(PROD_ADMIN_PUB)" "$(KEYDIR)/zarc_admin.pub"; then echo "ERROR: PROD_ADMIN_PUB is the development admin key - refusing to release"; exit 1; fi
	$(MAKE) BOARD=$(BOARD) SIGN_KEY="$(PROD_KEY)" PUB_KEY="$(PROD_PUB)" ADMIN_PUB="$(PROD_ADMIN_PUB)" clean image
	$(PYTHON) tools/arc_release.py --version $(VERSION) --chip esp32 \
	  --boot $(BUILD)/boot/arc_boot.bin --kernel $(BUILD)/kernel/arc_kernel.arcimg \
	  --prod-pub $(PROD_PUB) --flash-script tools/flash.ps1 --out dist
