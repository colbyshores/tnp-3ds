# Take No Prisoners — Nintendo 3DS build (devkitARM + libctru).
#
#   make            tnp.3dsx (homebrew launcher)
#   make cia        tnp.cia  (needs makerom; no assets inside)
#   make movies     your movies as the console's own kind, build/AVIS/*.moflex (part of "make" when they are there)
#   make textures   build/HD_3ds.pak, the pack of the remade textures in assets/hd
#   make package    build/3ds/tnp/: the program, the movies, the recordings behind the menu, the HD textures; for sdmc:/3ds/tnp/
#   make clean
#
# The engine core and src/asset compile UNMODIFIED: only src/pal/n3ds is specific.
# Put your own TNP.VPK and MAPS.VPK in sdmc:/3ds/tnp/ — nothing is bundled.
# The movies and recordings are taken from your copy of the game: GAME=directory with DEMO1.DEM and TNP/AVIS (default TC/).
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
# ENet, unmodified; unix.c is the desktop's, the sockets here are pal_n3ds_net.c.
ENET    := $(SRC)/third_party/enet
ENETSRC := $(filter-out %/unix.c %/win32.c,$(wildcard $(ENET)/*.c))
INCS    := -I$(E) -I$(E)/render -I$(E)/resource -I$(E)/zone -I$(E)/map -I$(E)/tex -I$(SRC)/asset \
           -I$(E)/render/view -I$(E)/render/world -I$(E)/render/project -I$(SRC)/pal -I$(ENET)/include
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
# The GPU renderer: textures at a time, a picture's own corners and its triangles; sprite pictures kept.
CFLAGS  += -DPAL_GPU_TEXTURES=2048 -DPAL_GPU_VERTICES=16384 -DPAL_GPU_INDICES="(3*28672)" \
           -DGPU_SPRITE_BYTES="(4u*1024u*1024u)"
OBJS    := $(patsubst $(SRC)/%.c,$(OUT)/%.o,$(ENGINE) $(wildcard $(SRC)/asset/*.c) $(wildcard $(SRC)/pal/common/*.c) $(ENETSRC) $(SRC)/third_party/mobiclip/mobiclip.c) \
           $(patsubst %.c,$(OUT)/n3ds/%.o,$(wildcard *.c)) $(OUT)/n3ds/gpu.shbin.o

.PHONY: all cia clean movies textures package
all: $(OUT)/tnp.3dsx movies

# Only what is missing or older than its .AVI is made again; without the game or ffmpeg this says so and goes on.
GAME    ?= $(SRC)/../TC
AVIS    ?= $(firstword $(wildcard $(GAME)/TNP/AVIS $(GAME)/tnp/avis $(GAME)/AVIS))
movies:
	@if [ -z "$(AVIS)" ] || [ ! -d "$(AVIS)" ]; then echo "movies: none in GAME=$(GAME), left out"; \
	elif ! command -v ffmpeg >/dev/null; then echo "movies: ffmpeg is missing, left out"; \
	else python3 $(SRC)/../tools/moflex/make.py "$(AVIS)" $(OUT)/AVIS; fi

# The remade textures: assets/hd's pictures as one pack in the chip's own format.
textures:
	@$(SRC)/../tools/hd/packs.sh $(OUT) "$(GAME)" 3ds

P       := $(OUT)/3ds/tnp
package: all textures
	@mkdir -p $(P)/AVIS $(P)/Textures
	cp $(OUT)/tnp.3dsx $(P)/
	for f in $(OUT)/AVIS/*.moflex; do [ ! -f "$$f" ] || cp "$$f" $(P)/AVIS/; done
	for f in "$(GAME)"/[Dd][Ee][Mm][Oo][123].[Dd][Ee][Mm]; do [ ! -f "$$f" ] || cp "$$f" $(P)/; done
	[ ! -f $(OUT)/HD_3ds.pak ] || cp $(OUT)/HD_3ds.pak $(P)/Textures/HD.pak

# engine_main.c carries the desktop main(); the console has its own.
$(OUT)/third_party/%.o: CFLAGS += -w
$(OUT)/engine/engine_main.o: CFLAGS += -Dmain=tnp_desktop_main

$(OUT)/n3ds/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INCS) -MMD -MP -c $< -o $@
$(OUT)/%.o: $(SRC)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INCS) -MMD -MP -c $< -o $@

$(OUT)/n3ds/gpu.shbin.o: gpu.v.pica
	@mkdir -p $(dir $@)
	$(TOOLS)/picasso -o $(OUT)/n3ds/gpu.shbin $<
	$(TOOLS)/bin2s $(OUT)/n3ds/gpu.shbin > $(OUT)/n3ds/gpu.shbin.s
	$(CC) $(ARCH) -c $(OUT)/n3ds/gpu.shbin.s -o $@

$(OUT)/tnp.elf: $(OBJS)
	$(CC) -specs=3dsx.specs $(ARCH) -g -Wl,--gc-sections -Wl,-Map,$(OUT)/tnp.map $^ -L$(CTRU)/lib -lcitro3d -lctru -lm -o $@
$(OUT)/tnp.smdh:
	$(TOOLS)/smdhtool --create "Take No Prisoners" "Vampire engine reconstruction" "tnp-3ds" \
	    $(CTRU)/default_icon.png $@
$(OUT)/tnp.3dsx: $(OUT)/tnp.elf $(OUT)/tnp.smdh
	$(TOOLS)/3dsxtool $< $@ --smdh=$(OUT)/tnp.smdh

cia: $(OUT)/tnp.cia
# The banner (assets/banner, made by tools/banner) is a scene in 3D, which the HOME Menu shows only if a flag says so that smdhtool does not know.
BANNER  := $(SRC)/../assets/banner/banner.bnr
$(OUT)/tnp_cia.smdh: $(OUT)/tnp.smdh
	python3 -c "import sys; d = bytearray(open(sys.argv[1], 'rb').read()); d[0x2028] |= 0x20; open(sys.argv[2], 'wb').write(d)" $< $@
$(OUT)/tnp.cia: $(OUT)/tnp.elf $(OUT)/tnp_cia.smdh app.rsf $(BANNER)
	makerom -f cia -o $@ -elf $(OUT)/tnp.elf -rsf app.rsf -icon $(OUT)/tnp_cia.smdh -banner $(BANNER) -target t -exefslogo

clean:
	rm -rf $(OUT)
-include $(OBJS:.o=.d)
