# Take No Prisoners — Nintendo 3DS build (devkitARM + libctru).
#
#   make            tnp.3dsx (homebrew launcher)
#   make cia        tnp.cia  (needs makerom; no assets inside)
#   make clean
#
# The engine core and src/asset compile UNMODIFIED: only src/pal/n3ds is specific.
# Put your own TNP.VPK and MAPS.VPK in sdmc:/3ds/tnp/ — nothing is bundled.
#
# Provenance: original.
ifeq ($(strip $(DEVKITARM)),)
$(error DEVKITARM is not set)
endif
CTRU    := $(DEVKITPRO)/libctru
CC      := $(DEVKITARM)/bin/arm-none-eabi-gcc
TOOLS   := $(DEVKITPRO)/tools/bin
SRC     := ../..
OUT     ?= build

ARCH    := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mfpu=vfp -mtp=soft
CFLAGS  := $(ARCH) -std=gnu11 -O2 -g -fno-math-errno -fomit-frame-pointer \
           -ffunction-sections -fdata-sections -Wall -Wno-unused-parameter -Wno-format-truncation \
           -Wno-stringop-truncation -D__3DS__ -I$(CTRU)/include
E       := $(SRC)/engine
INCS    := -I$(E) -I$(E)/render -I$(E)/resource -I$(E)/zone -I$(E)/map -I$(E)/tex -I$(SRC)/asset \
           -I$(E)/render/view -I$(E)/render/world -I$(E)/render/project -I$(SRC)/pal
# Memory budgets for the 64 MB Old 3DS (measured: ~30 MB resident on the heaviest maps).
# The coverage buffer for the 320 x 200 frame (its default is sized for 640 x 480).
CFLAGS  += -DPROJ_COVER_WIDTH=320 -DPROJ_COVER_ROWS=240
# No lines per frame in the log unless --profile or --trace-player asks for them.
CFLAGS  += -DSCENE_FRAME_LOG=0 -DENGINE_FRAME_LOG=0
# A frame may bake roughly 10 ms worth of surfaces; the rest shows a coarser mip until then.
CFLAGS  += -DSCENE_BAKE_BUDGET="(64u*1024u)"
CFLAGS  += -DSCENE_MUNGE_CACHE_BYTES="(8u*1024u*1024u)" -DSPRITE_CACHE_BYTES="(6u*1024u*1024u)"
ENGINE  := $(foreach f,$(wildcard $(E)/*.c $(E)/*/*.c $(E)/render/*/*.c),$(if $(findstring /tests/,$(f)),,$(f)))
SRCS    := $(ENGINE) $(wildcard $(SRC)/asset/*.c) $(wildcard $(SRC)/pal/common/*.c) $(wildcard *.c)
OBJS    := $(patsubst $(SRC)/%.c,$(OUT)/%.o,$(ENGINE) $(wildcard $(SRC)/asset/*.c) $(wildcard $(SRC)/pal/common/*.c)) \
           $(patsubst %.c,$(OUT)/n3ds/%.o,$(wildcard *.c))

.PHONY: all cia clean
all: $(OUT)/tnp.3dsx

# engine_main.c carries the desktop main(); the console has its own.
$(OUT)/engine/engine_main.o: CFLAGS += -Dmain=tnp_desktop_main

$(OUT)/n3ds/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INCS) -MMD -MP -c $< -o $@
$(OUT)/%.o: $(SRC)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INCS) -MMD -MP -c $< -o $@

$(OUT)/tnp.elf: $(OBJS)
	$(CC) -specs=3dsx.specs $(ARCH) -g -Wl,--gc-sections -Wl,-Map,$(OUT)/tnp.map $^ -L$(CTRU)/lib -lctru -lm -o $@
$(OUT)/tnp.smdh:
	$(TOOLS)/smdhtool --create "Take No Prisoners" "Vampire engine reconstruction" "tnp-3ds" \
	    $(CTRU)/default_icon.png $@
$(OUT)/tnp.3dsx: $(OUT)/tnp.elf $(OUT)/tnp.smdh
	$(TOOLS)/3dsxtool $< $@ --smdh=$(OUT)/tnp.smdh

cia: $(OUT)/tnp.cia
$(OUT)/tnp.cia: $(OUT)/tnp.elf $(OUT)/tnp.smdh app.rsf
	makerom -f cia -o $@ -elf $(OUT)/tnp.elf -rsf app.rsf -icon $(OUT)/tnp.smdh -target t -exefslogo

clean:
	rm -rf $(OUT)
-include $(OBJS:.o=.d)
