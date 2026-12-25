# Open-UV5R-Mini build. Needs only the open pi32v2 LLVM toolchain
# (https://github.com/jvitkauskas/pi32v2-llvm/releases).
#
#   make TOOLCHAIN=/path/to/pi32v2-llvm/bin
#
# Output: build/fw/firmware.elf and build/fw/firmware.bin (raw image for the app.bin slot at 0x01E00100).
#
# With JieLi's libraries in build/sdk/ (tools/sdk/fm_libs.sh) it has the FM radio and Bluetooth, without them neither;
# see docs/BLUETOOTH.md.

TOOLCHAIN ?=
CC      := $(if $(TOOLCHAIN),$(TOOLCHAIN)/,)clang
LD      := $(if $(TOOLCHAIN),$(TOOLCHAIN)/,)ld.lld
OBJCOPY := $(if $(TOOLCHAIN),$(TOOLCHAIN)/,)llvm-objcopy
SIZE    := $(if $(TOOLCHAIN),$(TOOLCHAIN)/,)llvm-size

BUILD := build/fw
TARGET := $(BUILD)/firmware

# The sources, and which ones each feature switch leaves out: sources.mk, shared with the Bluetooth edition's build
# inside JieLi's SDK (tools/sdk/open_uv5r.mk).
include features.mk
include sources.mk
SRC := $(FW_SRC)
# The image is in parts (docs/PATCH-UPDATE.md): the core (start-up, the cable update mode, the patch copier), the
# system, and one module per app, each linked on its own at its own place, then put together by src/module/image.ld.
.DEFAULT_GOAL := all
include src/module/modules.mk
SYS_SRC := $(filter-out $(MODULE_SRC) src/update/update.c src/update/update_radio.c,$(FW_SRC))
SYS_ASM := src/start.S src/module/api.S
CORE_SRC := src/core/core.c src/patch/patch.c src/update/update.c src/update/update_radio.c src/app/scratch.c \
            src/variant/nrf.c src/board.c src/ui/font.c src/ui/helper.c \
            src/driver/uart.c src/driver/flash.c src/driver/gpio.c src/driver/keyboard.c src/driver/st7735s.c \
            src/driver/spi1.c src/driver/extflash.c src/driver/system.c src/driver/mem.c src/driver/io.c
CORE_ASM := src/core/start.S src/update/handover.S
# FM: our files, then JieLi's libraries at link time (link-time optimised: they are LLVM bitcode) and the
# compiler's helper library for their 64-bit and float arithmetic
ifeq ($(ENABLE_APP_FM),1)
LIBS := --start-group build/sdk/cpu.a build/sdk/media.a $(if $(filter 1,$(ENABLE_BT_LE)),build/sdk/btctrler.a,) --end-group \
        $(wildcard $(if $(TOOLCHAIN),$(TOOLCHAIN)/../lib/clang/*/lib/pi32v2/libclang_rt.builtins.a,))
else
LIBS :=
endif
BUILTINS := $(wildcard $(if $(TOOLCHAIN),$(TOOLCHAIN)/../lib/clang/*/lib/pi32v2/libclang_rt.builtins.a,))

BASE_CFLAGS := --target=pi32v2 -Os -ffreestanding -fno-builtin -ffunction-sections -fdata-sections \
               -std=c11 -Wall -Wextra -Isrc -DSPLIT_IMAGE=1
CFLAGS := $(BASE_CFLAGS) $(FEATURE_FLAGS)
# the core is the same in every build: no feature switch reaches it
CORE_CFLAGS := $(BASE_CFLAGS) -DCORE_BUILD=1
LDFLAGS := -T src/firmware.ld --gc-sections --wrap=clk_set_default_osc_cap --wrap=ccm_memory_v2
# the size of each of classic Bluetooth's two ACL pools (src/firmware.ld): none without classic
LDFLAGS += --defsym=__bt_pool=0
# The debug build is the tightest one: fold identical code there only.
ifeq ($(ENABLE_DEBUGGING),1)
LDFLAGS += --icf=all
endif

OBJ := $(addprefix $(BUILD)/,$(SYS_SRC:.c=.o) $(SYS_ASM:.S=.o))
CORE_OBJ := $(addprefix $(BUILD)/core/,$(CORE_SRC:.c=.o) $(CORE_ASM:.S=.o))
MODULE_BIN := $(addprefix $(BUILD)/mod/,$(addsuffix .bin,$(MODULE_LIST)))
EMPTY_OBJ := $(BUILD)/src/module/empty.o

# The kind of radio is chosen at link time (src/variant.h; AGENTS.md rule 4). Everything is compiled once; the NRF
# image (stock V0.27, the default) has variant/nrf.o, the NRFB one (stock V0.04: make nrfb) variant/nrfb.o instead.
NRFB_TARGET := $(BUILD)/firmware-nrfb
NRFB_OBJ := $(subst src/variant/nrf.o,src/variant/nrfb.o,$(OBJ))
NRFB_CORE_OBJ := $(subst src/variant/nrf.o,src/variant/nrfb.o,$(CORE_OBJ))

all: $(TARGET).bin

# The switches' values as a short hex code, in the build name so a page can rebuild this exact system anywhere
# (docs/PATCH-UPDATE.md): one bit per switch in features.mk order, two for REGION. The value is the one the build was
# given (what `make ENABLE_X=...` passed, from MAKEOVERRIDES), else features.mk's default: features.mk may force a switch off afterwards
# (FM transmit and Bluetooth need the FM radio), and that must not change the code. web/lib/cfg.js is the page's copy
# of this; tests/web_make_host.py checks the two agree.
CFG_NAMES := $(shell sed -n 's/^\([A-Z][A-Z0-9_]*\)[[:space:]]*?=.*/\1/p' features.mk)
CFG_DEFS := $(shell sed -n 's/^\([A-Z][A-Z0-9_]*\)[[:space:]]*?=[[:space:]]*\([0-9]*\).*/\1=\2/p' features.mk)
cfgdef = $(patsubst $(1)=%,%,$(filter $(1)=%,$(CFG_DEFS)))
cfgval = $(if $(filter $(1)=%,$(MAKEOVERRIDES)),$(patsubst $(1)=%,%,$(filter $(1)=%,$(MAKEOVERRIDES))),$(call cfgdef,$(1)))
CFG_BITS := $(foreach n,$(CFG_NAMES),$(if $(filter REGION,$(n)),$(if $(filter 2 3,$(call cfgval,$(n))),1,0) $(if $(filter 1 3,$(call cfgval,$(n))),1,0),$(if $(filter 1,$(call cfgval,$(n))),1,0)))
CFG_HEX := $(if $(CFG_BITS),$(shell v=0; for b in $(CFG_BITS); do v=$$((v*2+b)); done; printf '%x' $$v))

# The build id in MENU -> ABOUT: the git commit, "-dirty" with uncommitted changes, the switches' code. version.o is
# always rebuilt.
FW_BUILD := $(shell git describe --always --dirty --abbrev=7 2>/dev/null || echo dev)$(if $(CFG_HEX),-c$(CFG_HEX))
$(BUILD)/src/app/version.o: CFLAGS += -DFW_BUILD='"$(FW_BUILD)"'
# what the screens show (app/version.c): v1.0.21 or v1.0.21-web as 1.0.21; a commit (v1.0.20-3-g1ed9e7e, 1ed9e7e-web) as 1ed9e7e
FW_PARTS = $(subst -, ,$(FW_BUILD))
FW_SHOW = $(patsubst v%,%,$(if $(filter g%,$(FW_PARTS)),$(patsubst g%,%,$(lastword $(filter g%,$(FW_PARTS)))),$(firstword $(FW_PARTS))))
$(BUILD)/src/app/version.o: CFLAGS += -DFW_SHOW='"$(FW_SHOW)"'

# The system's files where size matters more than speed: a whole system has to fit the patch stage (tools/mkpatch.py)
SMALL := $(addprefix $(BUILD)/src/,app/app.o app/version.o app/updater.o app/monitor.o app/remset.o app/program.o app/keytest.o \
  app/taskman.o store/name.o store/channels.o store/zones.o app/btpair.o ui/screen_main.o ui/screen_menu.o ui/status.o ui/screen_help.o ui/textentry.o bt/gatt.o bt/smp.o \
  module/loader.o module/shelf.o app/apps.o app/bcast.o app/flat.o app/fmradio.o app/monpic.o app/textcore.o store/settings.o ui/screen_apps.o \
  bt/le_adv.o driver/crash.o driver/aes.o radio/aprs.o radio/ax25.o radio/dtmfseq.o radio/dualwatch.o radio/scan.o radio/scanskip.o radio/txlock.o \
  radio/txt.o radio/txtaes.o platform/jl_sdk/bt_glue.o platform/jl_sdk/fm_glue.o \
  platform/jl_sdk/bt_le.o platform/jl_sdk/bt_ctl.o radio/radio.o radio/rds.o app/rf.o app/apptx.o app/appdata.o driver/extflash.o driver/uart.o driver/crypt.o app/serialguard.o)
$(SMALL): CFLAGS += -Oz
# The screen's colors (ui/theme.c): the system's own units draw with the table it keeps, so COLOR_* read gTheme. A
# module is linked on its own and cannot reach it, so it stays with the constants of ui/theme.h.
$(OBJ): CFLAGS += -DTHEME_DYNAMIC
$(BUILD)/src/app/version.o: FORCE
FORCE:

# -MMD -MP: each object also depends on the headers it includes, so changing a switch in a header (such as
# PROGRAM_ENABLE in app/program.h) rebuilds every file that uses it. Without this a stale app.o was linked.
# A switch changed in features.mk or on the command line: the flags file changes and everything is rebuilt.
FLAGS_FILE := $(BUILD)/flags.txt
$(shell mkdir -p $(BUILD); echo '$(FEATURE_FLAGS)' | cmp -s - $(FLAGS_FILE) || echo '$(FEATURE_FLAGS)' > $(FLAGS_FILE))

# The Bluetooth controller's settings as LLVM bitcode, so link-time optimisation sees their values with JieLi's
# (bitcode) library and drops the parts they switch off (classic Bluetooth, TWS, test modes)
$(BUILD)/src/platform/jl_sdk/bt_glue.o: CFLAGS += -flto
$(BUILD)/%.o: %.c $(FLAGS_FILE)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

-include $(OBJ:.o=.d) $(BUILD)/src/variant/nrfb.d

$(BUILD)/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) --target=pi32v2 -c $< -o $@

$(BUILD)/core/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CORE_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/core/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) --target=pi32v2 -c $< -o $@

-include $(CORE_OBJ:.o=.d) $(addprefix $(BUILD)/,$(MODULE_SRC:.c=.d))

# the core
$(BUILD)/core/core.elf: $(CORE_OBJ) src/core/core.ld
	$(LD) -T src/core/core.ld --gc-sections $(CORE_OBJ) -o $@
	$(SIZE) $@

$(BUILD)/core/core.bin: $(BUILD)/core/core.elf
	$(OBJCOPY) -O binary $< $@

# the modules: an undefined symbol here is something missing in src/module/modules.def
$(BUILD)/mod/%.elf: src/module/module.ld src/module/api.ld src/module/modules.mk
	@mkdir -p $(dir $@)
	$(LD) -T src/module/module.ld --gc-sections $(MOD_ARGS) $(filter %.o,$^) $(BUILTINS) -o $@

$(BUILD)/mod/%.bin: $(BUILD)/mod/%.elf
	$(OBJCOPY) -O binary $< $@
	$(PYTHON) tools/modstamp.py --def src/module/modules.def --baseline tools/api.baseline --bin $@ $(MOD_OBJ_$*)

# the system (its symbols are firmware.elf's)
$(TARGET).elf: $(OBJ) src/firmware.ld src/module/vars.ld src/module/sysapi.ld
	$(LD) $(LDFLAGS) $(OBJ) $(LIBS) -o $@
	$(SIZE) $@

$(BUILD)/system.bin: $(TARGET).elf
	$(OBJCOPY) -O binary $< $@

# the whole image
$(BUILD)/image.elf: $(BUILD)/core/core.bin $(BUILD)/system.bin $(MODULE_BIN) $(EMPTY_OBJ) src/module/image.ld
	$(LD) -T src/module/image.ld -e 0x01E00100 $(EMPTY_OBJ) --format=binary $(BUILD)/core/core.bin $(BUILD)/system.bin $(MODULE_BIN) -o $@

$(TARGET).bin: $(BUILD)/image.elf
	$(OBJCOPY) -O binary --gap-fill=0xff $< $@

nrfb: $(NRFB_TARGET).bin

$(BUILD)/core/core-nrfb.elf: $(NRFB_CORE_OBJ) src/core/core.ld
	$(LD) -T src/core/core.ld --gc-sections $(NRFB_CORE_OBJ) -o $@

$(BUILD)/core/core-nrfb.bin: $(BUILD)/core/core-nrfb.elf
	$(OBJCOPY) -O binary $< $@

$(NRFB_TARGET).elf: $(NRFB_OBJ) src/firmware.ld src/module/vars.ld src/module/sysapi.ld
	$(LD) $(LDFLAGS) $(NRFB_OBJ) $(LIBS) -o $@
	$(SIZE) $@

$(BUILD)/system-nrfb.bin: $(NRFB_TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(BUILD)/image-nrfb.elf: $(BUILD)/core/core-nrfb.bin $(BUILD)/system-nrfb.bin $(MODULE_BIN) $(EMPTY_OBJ) src/module/image.ld
	$(LD) -T src/module/image.ld -e 0x01E00100 $(EMPTY_OBJ) --format=binary $(BUILD)/core/core-nrfb.bin $(BUILD)/system-nrfb.bin $(MODULE_BIN) -o $@

$(NRFB_TARGET).bin: $(BUILD)/image-nrfb.elf
	$(OBJCOPY) -O binary --gap-fill=0xff $< $@

# The update file: our app in the app slot of the stock .ufw with the stock loader added (docs/BUILDING.md).
# The base is made once from the two downloaded files in firmware/ (kept outside git):
#   the stock file                 firmware/stock-nrf-v0.27-hw1.7.ufw
#   MM9PDY's to-stock patch        firmware/uv5rmini-fw-to-stock-nrf-v0.27-hw1.7-1.1.0.patch.json (adds the loader)
# NRFB (make ufw-nrfb): firmware/stock-nrfb-v0.04-hw1.7.ufw and MM9PDY's NRFB to-stock patch 1.0.0 (his NRFB layout loader,
# L1-v2), giving build/open-uv5r-mini-nrfb.ufw.
# python.org's installer gives Windows a python and no python3; most Linux and macOS systems have only python3
ifeq ($(OS),Windows_NT)
PYTHON ?= python
else
PYTHON ?= python3
endif
STOCK_UFW ?= firmware/stock-nrf-v0.27-hw1.7.ufw
TO_STOCK_PATCH ?= firmware/uv5rmini-fw-to-stock-nrf-v0.27-hw1.7-1.1.0.patch.json
REF_UFW := build/stock-flashable-reference.ufw
BASE_UFW ?= $(REF_UFW)
UFW := build/open-uv5r-mini.ufw
NRFB_STOCK_UFW ?= firmware/stock-nrfb-v0.04-hw1.7.ufw
NRFB_TO_STOCK_PATCH ?= firmware/uv5rmini-fw-to-stock-nrfb-v0.04-hw1.7-1.0.0.patch.json
NRFB_REF_UFW := build/stock-nrfb-flashable-reference.ufw
NRFB_UFW := build/open-uv5r-mini-nrfb.ufw
# NRFB radios shipped with V0.05 take the same firmware in their own stock file, with their own loader (make ufw-nrfb05)
NRFB05_STOCK_UFW ?= firmware/stock-nrfb-v0.05-hw1.7.ufw
NRFB05_TO_STOCK_PATCH ?= firmware/uv5rmini-fw-to-stock-nrfb-v0.05-hw1.7-1.1.2.patch.json
NRFB05_REF_UFW := build/stock-nrfb05-flashable-reference.ufw
NRFB05_UFW := build/open-uv5r-mini-nrfb-v0.05.ufw
# NRF radios of hardware V1.0 that came with V0.26: the NRF firmware laid out for their shorter app slot.
# make ufw-nrfhw10 ENABLE_SWAP_PTT=1   (their two PTT buttons are the other way round)
NRFHW10_STOCK_UFW ?= firmware/stock-nrf-v0.26-hw1.0.ufw
NRFHW10_REF_UFW := build/stock-nrfhw10-flashable-reference.ufw
NRFHW10_UFW := build/open-uv5r-mini-nrf-hw1.0.ufw

# Icons: assets/icons/*.txt -> src/ui/icons.c / icons.h (generated, committed; docs/LAYOUT.md).
assets:
	$(PYTHON) tools/mkassets.py

$(REF_UFW): $(STOCK_UFW) $(TO_STOCK_PATCH)
	@mkdir -p build
	$(PYTHON) tools/ufwpatch.py apply $(TO_STOCK_PATCH) $(STOCK_UFW) -o $@

ufw: $(TARGET).bin $(BASE_UFW)
	$(PYTHON) tools/mkufw.py --base $(BASE_UFW) --app $(TARGET).bin -o $(UFW)
	$(PYTHON) tools/ufwcheck.py $(UFW) --app $(TARGET).bin

$(NRFB_REF_UFW): $(NRFB_STOCK_UFW) $(NRFB_TO_STOCK_PATCH)
	@mkdir -p build
	$(PYTHON) tools/ufwpatch.py apply $(NRFB_TO_STOCK_PATCH) $(NRFB_STOCK_UFW) -o $@

$(NRFB05_REF_UFW): $(NRFB05_STOCK_UFW) $(NRFB05_TO_STOCK_PATCH)
	@mkdir -p build
	$(PYTHON) tools/ufwpatch.py apply $(NRFB05_TO_STOCK_PATCH) $(NRFB05_STOCK_UFW) -o $@

$(NRFHW10_REF_UFW): $(NRFHW10_STOCK_UFW) $(TO_STOCK_PATCH)
	@mkdir -p build
	$(PYTHON) tools/ufwpatch.py apply $(TO_STOCK_PATCH) $(NRFHW10_STOCK_UFW) -o $@

ufw-nrfhw10: $(TARGET).bin $(NRFHW10_REF_UFW)
	$(PYTHON) tools/mkufw.py --base $(NRFHW10_REF_UFW) --app $(TARGET).bin -o $(NRFHW10_UFW)
	$(PYTHON) tools/ufwcheck.py $(NRFHW10_UFW) --app $(TARGET).bin

ufw-nrfb05: $(NRFB_TARGET).bin $(NRFB05_REF_UFW)
	$(PYTHON) tools/mkufw.py --base $(NRFB05_REF_UFW) --app $(NRFB_TARGET).bin -o $(NRFB05_UFW)
	$(PYTHON) tools/ufwcheck.py $(NRFB05_UFW) --app $(NRFB_TARGET).bin

ufw-nrfb: $(NRFB_TARGET).bin $(NRFB_REF_UFW)
	$(PYTHON) tools/mkufw.py --base $(NRFB_REF_UFW) --app $(NRFB_TARGET).bin -o $(NRFB_UFW)
	$(PYTHON) tools/ufwcheck.py $(NRFB_UFW) --app $(NRFB_TARGET).bin

# The whole-flash image for the rescue route (uv5r_flash_ours.ps1): your own backup with our app put in.
#   make flashimg BACKUP=firmware/backups/internal-....bin TOOLCHAIN=...
flashimg: ufw
	@test -n "$(BACKUP)" || { echo 'flashimg needs BACKUP=firmware/backups/internal-....bin'; exit 1; }
	$(PYTHON) tools/mkflashimg.py --backup $(BACKUP) --ufw $(UFW) -o build/open-uv5r-mini-flash.bin

# Host syntax check with any GCC/Clang (no pi32v2 toolchain needed).
check:
	$(PYTHON) tests/display_host.py
	$(PYTHON) tests/display_host.py --names16
	$(PYTHON) tools/mkfont9x12.py --check
	$(PYTHON) tests/latin_host.py
	$(PYTHON) tests/battery_full_host.py
	$(PYTHON) tests/vox_host.py
	$(PYTHON) tests/app_keys_host.py
	$(PYTHON) tests/shelf_host.py
	$(PYTHON) tests/pcm_host.py
	$(PYTHON) tests/program_fail_host.py
	$(PYTHON) tests/toneword_host.py
	$(PYTHON) tests/scan_candidate_host.py
	$(PYTHON) tests/scanskip_host.py
	$(PYTHON) tools/mkassets.py --check
	$(PYTHON) tools/mkapi.py --check
	$(PYTHON) tests/help_host.py
	$(PYTHON) tests/api_baseline_host.py
	$(PYTHON) tests/abi_host.py
	$(PYTHON) tests/stamp_host.py
	$(PYTHON) tests/api_doc_host.py
	$(PYTHON) tests/api_scratch_host.py
	$(PYTHON) tests/leave_host.py
	$(PYTHON) tests/input_host.py
	$(PYTHON) tests/feature_host.py
	$(PYTHON) tests/launch_host.py
	$(PYTHON) tools/mkappapi.py --check
	$(PYTHON) tests/appdata_host.py
	$(PYTHON) tests/featureoff_host.py
	$(PYTHON) tests/serial_session_host.py
	$(PYTHON) tests/io_host.py
	$(PYTHON) tests/rf_host.py
	$(PYTHON) tests/cw_chain_host.py
	$(PYTHON) tests/rf_cleanup_host.py
	$(PYTHON) tests/serialguard_host.py
	$(PYTHON) tests/cw_keyer_host.py
	$(PYTHON) tests/cw_app_host.py
	node tests/rf_example_host.mjs
	node tests/pin_example_host.mjs
	$(PYTHON) tests/channel_names_features_host.py
	$(PYTHON) tools/mkfont9x12.py --check
	$(PYTHON) tests/channel_names_host.py
	node tests/cps_host.mjs
	node tests/fontpack_host.mjs
	$(PYTHON) tests/fontpack_c_host.py
	$(PYTHON) tests/pin_host.py
	$(PYTHON) tests/analog_host.py
	$(PYTHON) tests/adc_host.py
	$(PYTHON) tests/version_host.py
	$(PYTHON) tests/scan_view_host.py
	$(PYTHON) tests/ui_preview.py
	$(PYTHON) tests/flasher_guard.py
	$(PYTHON) tests/flasher_serial.py
	$(PYTHON) tests/dump_doctor_host.py
	$(PYTHON) tests/extflash_fence_host.py
	$(PYTHON) tests/extflash_map_host.py
	$(PYTHON) tests/channel_names_program_host.py
	$(PYTHON) tests/ui_preview.py --names16
	$(PYTHON) tests/zones_host.py
	$(PYTHON) tests/theme_host.py
	$(PYTHON) tests/userfont_host.py
	$(PYTHON) tests/trim_wire_host.py
	$(PYTHON) tests/nrfb_regs_host.py
	gcc -fsyntax-only -std=c11 -Wall -Wextra -Isrc $(FEATURE_FLAGS) $(SRC)
	gcc -fsyntax-only -std=c11 -Wall -Wextra -Wno-int-to-pointer-cast -Isrc -DSPLIT_IMAGE=1 $(FEATURE_FLAGS) $(SRC)
	gcc -fsyntax-only -std=c11 -Wall -Wextra -Isrc -DSPLIT_IMAGE=1 -DCORE_BUILD=1 $(CORE_SRC)
	gcc -fsyntax-only -std=c11 -Wall -Wextra -Isrc $(filter-out -DINPUT_ENABLE=%,$(FEATURE_FLAGS)) -DINPUT_ENABLE=0 $(SRC)
	gcc -fsyntax-only -std=c11 -Wall -Wextra -Isrc src/variant/nrfb.c

clean:
	rm -rf $(BUILD)

# Stock v0.27 rebuilt from source byte for byte, plus a flashable image and flasher patch (docs/MATCHING.md).
ISA ?= ../pi32v2-isa
matching:
	$(PYTHON) tools/build_matching.py --toolchain $(TOOLCHAIN) --isa $(ISA)

.PHONY: all nrfb assets check clean ufw ufw-nrfb flashimg matching FORCE
