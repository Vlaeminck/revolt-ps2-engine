# RE-VOLT PS2 ENGINE — Dual Build System (PS2 EE MIPS R5900 + Host C99)

PS2DEV ?= /usr/local/ps2dev
PS2SDK ?= $(PS2DEV)/ps2sdk
GSKIT  ?= $(PS2DEV)/gsKit

export PS2DEV PS2SDK GSKIT
export PATH := $(PS2DEV)/bin:$(PS2DEV)/ee/bin:$(PS2DEV)/iop/bin:$(PS2DEV)/dvp/bin:$(PS2SDK)/bin:$(PATH)

EE_CC      := $(shell command -v mips64r5900el-ps2-elf-gcc 2>/dev/null || command -v ee-gcc 2>/dev/null || echo mips64r5900el-ps2-elf-gcc)
EE_STRIP   := $(shell command -v mips64r5900el-ps2-elf-strip 2>/dev/null || echo ee-strip)
EE_SIZE    := $(shell command -v mips64r5900el-ps2-elf-size 2>/dev/null || echo size)
BIN2C      := $(PS2SDK)/bin/bin2c
HOST_CC    := gcc
XORRISO    := xorriso

BUILD_DIR  := build
DIST_DIR   := dist
ISO_ROOT   := iso_root

ELF_NAME   := SLHB_000.01
ISO_NAME   := REVOLT_PS2.iso

# User-provided external Re-Volt PC assets directory (never committed to repo)
ASSETS_DIR ?= ..
TRACKS     ?= all
CARS       ?= all

EE_CFLAGS  := -D_EE -std=gnu99 -O2 -G0 -Wall -Wextra -fno-strict-aliasing -mhard-float -fsingle-precision-constant \
              -Isrc -I$(PS2SDK)/ee/include -I$(PS2SDK)/common/include -I$(GSKIT)/include
EE_LDFLAGS := -L$(PS2SDK)/ee/lib -L$(GSKIT)/lib
EE_LIBS    := -lgskit -ldmakit -lpad -laudsrv -lpatches -lcdvd -lm

HOST_CFLAGS := -std=c99 -O2 -Wall -Wextra -Werror -Isrc

FORMAT_SRCS := \
	src/common/rv_arena.c \
	src/formats/w_world.c \
	src/formats/prm_mesh.c \
	src/formats/ncp_collision.c \
	src/formats/fin_taz.c \
	src/formats/fan_fob.c \
	src/formats/params_car.c \
	src/formats/tex_loader.c

ENGINE_SRCS := \
	$(FORMAT_SRCS) \
	src/physics/rv_physics.c \
	src/game/rv_ai.c \
	src/game/rv_weapons.c \
	src/platform/ps2/ps2_platform.c \
	src/platform/ps2/ps2_audio.c \
	src/render/rv_vram.c \
	src/render/rv_render_ps2.c \
	src/game/rv_game.c \
	src/main.c

PHASE2_SRCS := \
	src/common/rv_arena.c \
	src/platform/ps2/ps2_platform.c \
	src/main_phase2.c

AUDSRV_C    := $(BUILD_DIR)/gen/audsrv_irx.c
AUDSRV_O    := $(BUILD_DIR)/ps2/gen/audsrv_irx.o

ENGINE_OBJS := $(patsubst src/%.c,$(BUILD_DIR)/ps2/%.o,$(ENGINE_SRCS)) $(AUDSRV_O)
PHASE2_OBJS := $(patsubst src/%.c,$(BUILD_DIR)/ps2/%.o,$(PHASE2_SRCS))

.PHONY: all check-env host-test phase2 phase2-iso ps2 iso clean

all: host-test iso

check-env:
	@echo "=== PS2DEV / HOST TOOLCHAIN CHECK ==="
	@command -v $(EE_CC) >/dev/null 2>&1 || (echo "[FAIL] ee-gcc not found in PATH" && exit 1)
	@echo "[OK] ee-gcc   : $$($(EE_CC) --version | head -n 1)"
	@command -v $(HOST_CC) >/dev/null 2>&1 || (echo "[FAIL] host gcc not found" && exit 1)
	@echo "[OK] host gcc : $$($(HOST_CC) --version | head -n 1)"
	@command -v $(XORRISO) >/dev/null 2>&1 || (echo "[FAIL] xorriso not found" && exit 1)
	@echo "[OK] xorriso  : $$($(XORRISO) --version | head -n 1)"
	@test -f "$(PS2SDK)/ee/include/libpad.h" || (echo "[FAIL] missing libpad.h" && exit 1)
	@test -f "$(PS2SDK)/ee/include/audsrv.h" || (echo "[FAIL] missing audsrv.h" && exit 1)
	@test -f "$(PS2SDK)/iop/irx/audsrv.irx" || (echo "[FAIL] missing audsrv.irx" && exit 1)
	@test -f "$(GSKIT)/include/gsKit.h" || (echo "[FAIL] missing gsKit.h" && exit 1)
	@test -f "$(GSKIT)/lib/libgskit.a" || (echo "[FAIL] missing libgskit.a" && exit 1)
	@echo "[OK] PS2SDK   : $(PS2SDK)"
	@echo "[OK] gsKit    : $(GSKIT)"
	@echo "=== ALL WSL/PS2DEV CHECKS PASSED ==="

$(AUDSRV_C): $(PS2SDK)/iop/irx/audsrv.irx
	@mkdir -p $(dir $@)
	$(BIN2C) $< $@ audsrv_irx

$(AUDSRV_O): $(AUDSRV_C)
	@mkdir -p $(dir $@)
	$(EE_CC) $(EE_CFLAGS) -c $< -o $@

$(BUILD_DIR)/ps2/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(EE_CC) $(EE_CFLAGS) -c $< -o $@

ps2: $(ENGINE_OBJS)
	@mkdir -p $(BUILD_DIR)
	$(EE_CC) $(ENGINE_OBJS) $(EE_LDFLAGS) $(EE_LIBS) -o $(BUILD_DIR)/$(ELF_NAME)
	@$(EE_SIZE) $(BUILD_DIR)/$(ELF_NAME)
	@$(EE_STRIP) --strip-debug $(BUILD_DIR)/$(ELF_NAME)
	@ls -lh $(BUILD_DIR)/$(ELF_NAME)

iso: ps2
	@mkdir -p $(DIST_DIR)
	python3 tools/pack_iso.py \
		--assets "$(ASSETS_DIR)" \
		--elf $(BUILD_DIR)/$(ELF_NAME) \
		--elf-name $(ELF_NAME) \
		--iso-root $(ISO_ROOT) \
		--out-iso $(DIST_DIR)/$(ISO_NAME) \
		--tracks "$(TRACKS)" \
		--cars "$(CARS)"
	@echo "=== VERIFYING FINAL ISO-9660 TREE ==="
	$(XORRISO) -indev $(DIST_DIR)/$(ISO_NAME) -find / -exec lsdl -- | head -n 40

phase2: $(PHASE2_OBJS)
	@mkdir -p $(BUILD_DIR)
	$(EE_CC) $(PHASE2_OBJS) $(EE_LDFLAGS) $(EE_LIBS) -o $(BUILD_DIR)/$(ELF_NAME)
	@$(EE_STRIP) --strip-debug $(BUILD_DIR)/$(ELF_NAME)

phase2-iso: phase2
	@rm -rf $(ISO_ROOT)
	@mkdir -p $(ISO_ROOT) $(DIST_DIR)
	python3 tools/make_iso.py --elf $(BUILD_DIR)/$(ELF_NAME) --elf-name $(ELF_NAME) \
		--iso-root $(ISO_ROOT) --out-iso $(DIST_DIR)/$(ISO_NAME) --phase2-test

host-test:
	@mkdir -p $(BUILD_DIR)/host
	$(HOST_CC) $(HOST_CFLAGS) $(FORMAT_SRCS) src/render/rv_vram.c tests/test_formats.c -lm -o $(BUILD_DIR)/host/test_formats
	./$(BUILD_DIR)/host/test_formats --assets "$(ASSETS_DIR)"
	$(HOST_CC) $(HOST_CFLAGS) $(FORMAT_SRCS) src/physics/rv_physics.c src/game/rv_ai.c src/game/rv_weapons.c tests/test_physics.c -lm -o $(BUILD_DIR)/host/test_physics
	./$(BUILD_DIR)/host/test_physics --assets "$(ASSETS_DIR)"

clean:
	rm -rf $(BUILD_DIR) $(DIST_DIR) $(ISO_ROOT)
