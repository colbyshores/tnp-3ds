# Take No Prisoners — Nintendo 3DS build (devkitARM + libctru).
#
#   make            tnp.3dsx (homebrew launcher)
#   make cia        tnp.cia, the installed game: complete, with your copy's packs, movies, music, recordings and the HD textures inside, some
#                   300 MB (needs makerom)
#   make public     build/public/tnp.cia, the program to install with nothing of the game in it: the one that is published and that the
#                   updater fetches. It reads the game from the player's card, as the .3dsx does
#   make romfs      build/romfs/, what goes into the complete one
#   make movies     your movies as the console's own kind, assets/cache/AVIS/*.moflex (part of "make" when they are there)
#   make textures   assets/cache/HD_3ds.pak, the pack of the remade textures in assets/hd
#   make package    build/3ds/tnp/: the program, the movies, the recordings behind the menu, the HD textures; for sdmc:/3ds/tnp/
#   make clean
#
# The engine core and src/asset compile UNMODIFIED: only src/pal/n3ds is specific.
# The .3dsx has nothing of the game in it: put your own TNP.VPK and MAPS.VPK in sdmc:/3ds/tnp/.
# What is taken from your copy of the game: GAME=directory with TNP.VPK, MAPS.VPK, DEMO1.DEM, TNP/AVIS and Music (default TC/).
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
# What is converted from your copy of the game and from assets/hd: kept here between builds, for every OUT, and by "make clean". Not in git.
CACHE   ?= $(SRC)/../assets/cache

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

# The updates of the installed game (pal_n3ds_update.cpp) need devkitPro's 3ds-curl and 3ds-mbedtls; without them the game is made without.
PORTLIBS := $(DEVKITPRO)/portlibs/3ds
UPDATER := $(SRC)/third_party/3ds-updater
CXXFLAGS := $(ARCH) -std=gnu++17 -O2 -g -fno-exceptions -fno-rtti -fno-math-errno -ffunction-sections -fdata-sections -D__3DS__ \
            -I$(OUT) -isystem $(CTRU)/include
OBJS    += $(OUT)/n3ds/pal_n3ds_update.o
ifeq ($(words $(wildcard $(PORTLIBS)/lib/libcurl.a $(PORTLIBS)/lib/libmbedtls.a $(PORTLIBS)/lib/libz.a)),3)
CXXFLAGS += -DTHREEDS_UPDATER -isystem $(UPDATER)/include -isystem $(PORTLIBS)/include
OBJS    += $(OUT)/n3ds/updater_3ds.o
# The library's own poll() for curl: without the wrap curl waits inside the socket service and a download crawls.
UPDLIBS := -Wl,--wrap=poll -L$(PORTLIBS)/lib -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lz
else
$(warning no 3ds-curl: the game is made without its updater)
endif

.PHONY: all cia public clean movies music textures package romfs
all: $(OUT)/tnp.3dsx movies

# Only what is missing or older than its .AVI is made again; without the game or ffmpeg this says so and goes on.
GAME    ?= $(SRC)/../TC
AVIS    ?= $(firstword $(wildcard $(GAME)/TNP/AVIS $(GAME)/tnp/avis $(GAME)/AVIS))
movies:
	@if [ -z "$(AVIS)" ] || [ ! -d "$(AVIS)" ]; then echo "movies: none in GAME=$(GAME), left out"; \
	elif ! command -v ffmpeg >/dev/null; then echo "movies: ffmpeg is missing, left out"; \
	else python3 $(SRC)/../tools/moflex/make.py "$(AVIS)" $(CACHE)/AVIS; fi

# The remade textures: assets/hd's pictures as one pack in the chip's own format.
textures:
	@$(SRC)/../tools/hd/packs.sh $(CACHE) "$(GAME)" 3ds

# The CD's music, TrackNN.ogg (or .flac, .wav, .mp3) in GAME/Music, in the sound chip's own format.
MUSIC   ?= $(firstword $(wildcard $(GAME)/Music $(GAME)/music $(GAME)/MUSIC))
music:
	@if [ -z "$(MUSIC)" ]; then echo "music: none in GAME=$(GAME), left out"; \
	elif [ -f $(CACHE)/Music/ready ] && [ -z "$$(find "$(MUSIC)" -newer $(CACHE)/Music/ready | head -1)" ]; then echo "music: up to date"; \
	else $(SRC)/../tools/assets/cdmusic.sh "$(MUSIC)" $(CACHE)/Music && touch $(CACHE)/Music/ready; fi

# All of the game as the installed program carries it. Upper-case names: this file system tells them from lower case.
# If something is missing the build stops, unless PARTIAL=1. Copied over what is there; "make clean" first if something is to be left out that was in before.
ROMFS   := $(OUT)/romfs
romfs: movies music textures
	@[ -f "$(GAME)/TNP.VPK" ] && [ -f "$(GAME)/MAPS.VPK" ] || { echo "romfs: TNP.VPK and MAPS.VPK are needed in GAME=$(GAME)"; exit 1; }
	@mkdir -p $(ROMFS)/AVIS $(ROMFS)/Music $(ROMFS)/Textures
	@cp "$(GAME)/TNP.VPK" "$(GAME)/MAPS.VPK" $(ROMFS)/
	@for n in 1 2 3; do for f in "$(GAME)"/[Dd][Ee][Mm][Oo]$$n.[Dd][Ee][Mm]; do [ ! -f "$$f" ] || cp "$$f" $(ROMFS)/DEMO$$n.DEM; done; done
	@for f in $(CACHE)/AVIS/*.moflex; do [ ! -f "$$f" ] || cp "$$f" $(ROMFS)/AVIS/; done
	@for f in $(CACHE)/Music/*.dsp; do [ ! -f "$$f" ] || cp "$$f" $(ROMFS)/Music/; done
	@[ ! -f $(CACHE)/HD_3ds.pak ] || cp $(CACHE)/HD_3ds.pak $(ROMFS)/Textures/HD.pak
	@[ ! -f $(CACHE)/Original_3ds.pak ] || cp $(CACHE)/Original_3ds.pak $(ROMFS)/Textures/Original.pak
	@cd $(ROMFS) && lost=; \
	for f in AVIS/INTRO1_1.moflex Music/Track02.dsp DEMO1.DEM DEMO2.DEM DEMO3.DEM Textures/HD.pak Textures/Original.pak; do [ -f $$f ] || lost="$$lost $$f"; done; \
	echo "romfs: $$(ls AVIS | wc -l) movies, $$(ls Music | wc -l) tracks, $$(du -sh . | cut -f1)"; \
	if [ -n "$$lost" ]; then echo "romfs: not complete, without$$lost"; [ -n "$(PARTIAL)" ] || { echo "romfs: PARTIAL=1 if it shall be so"; exit 1; }; fi

P       := $(OUT)/3ds/tnp
package: all textures
	@mkdir -p $(P)/AVIS $(P)/Textures
	cp $(OUT)/tnp.3dsx $(P)/
	for f in $(CACHE)/AVIS/*.moflex; do [ ! -f "$$f" ] || cp "$$f" $(P)/AVIS/; done
	for f in "$(GAME)"/[Dd][Ee][Mm][Oo][123].[Dd][Ee][Mm]; do [ ! -f "$$f" ] || cp "$$f" $(P)/; done
	[ ! -f $(CACHE)/HD_3ds.pak ] || cp $(CACHE)/HD_3ds.pak $(P)/Textures/HD.pak
	[ ! -f $(CACHE)/Original_3ds.pak ] || cp $(CACHE)/Original_3ds.pak $(P)/Textures/Original.pak

# engine_main.c carries the desktop main(); the console has its own.
$(OUT)/third_party/%.o: CFLAGS += -w
$(OUT)/engine/engine_main.o: CFLAGS += -Dmain=tnp_desktop_main

$(OUT)/tnp_version.h: VERSION version.py
	@mkdir -p $(OUT)
	python3 version.py --header $@
$(OUT)/n3ds/%.o: %.cpp $(OUT)/tnp_version.h
	@mkdir -p $(dir $@)
	$(CC) $(CXXFLAGS) -Wall -Wextra $(INCS) -MMD -MP -c $< -o $@
$(OUT)/n3ds/updater_3ds.o: $(UPDATER)/src/updater_3ds.cpp
	@mkdir -p $(dir $@)
	$(CC) $(CXXFLAGS) -w -MMD -MP -c $< -o $@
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

ICON    := $(SRC)/../assets/banner/icon.png
$(OUT)/tnp.elf: $(OBJS)
	$(DEVKITARM)/bin/arm-none-eabi-g++ -specs=3dsx.specs $(ARCH) -g -Wl,--gc-sections -Wl,-Map,$(OUT)/tnp.map $^ $(UPDLIBS) -L$(CTRU)/lib -lcitro3d -lctru -lm -o $@
$(OUT)/tnp.smdh: $(ICON) Makefile
	$(TOOLS)/smdhtool --create "Take No Prisoners" "Take No Prisoners" "killprocess" \
	    $(ICON) $@
$(OUT)/tnp.3dsx: $(OUT)/tnp.elf $(OUT)/tnp.smdh
	$(TOOLS)/3dsxtool $< $@ --smdh=$(OUT)/tnp.smdh

cia: $(OUT)/tnp.cia
# The banner (assets/banner, made by tools/banner) is a scene in 3D, which the HOME Menu shows only if a flag says so that smdhtool does not know.
BANNER  := $(SRC)/../assets/banner/banner.bnr
$(OUT)/tnp_cia.smdh: $(OUT)/tnp.smdh
	python3 -c "import sys; d = bytearray(open(sys.argv[1], 'rb').read()); d[0x2028] |= 0x20; open(sys.argv[2], 'wb').write(d)" $< $@
$(OUT)/tnp.cia: $(OUT)/tnp.elf $(OUT)/tnp_cia.smdh app.rsf VERSION $(BANNER) romfs
	makerom -f cia -o $@ -elf $(OUT)/tnp.elf -rsf app.rsf -DAPP_ROMFS=$(ROMFS) -icon $(OUT)/tnp_cia.smdh -banner $(BANNER) -target t -ver $(shell python3 version.py --packed) -exefslogo
	python3 version.py --check $@

# The only file in it besides the program: the licences of what is linked in.
PUBLIC   := $(OUT)/public
LICENCES := $(SRC)/../LICENSE $(foreach d,3ds-updater enet mobiclip,$(SRC)/third_party/$(d)/LICENSE) \
            $(wildcard $(foreach d,curl mbedtls zlib,$(PORTLIBS)/licenses/3ds-$(d)/*))
public: $(OUT)/tnp.elf $(OUT)/tnp_cia.smdh app.rsf VERSION $(BANNER)
	@mkdir -p $(PUBLIC)/romfs
	@tail -n +1 $(LICENCES) > $(PUBLIC)/romfs/LICENCES.txt
	@test "$$(ls $(PUBLIC)/romfs)" = LICENCES.txt || { echo "public: something else is in $(PUBLIC)/romfs"; exit 1; }
	makerom -f cia -o $(PUBLIC)/tnp.cia -elf $(OUT)/tnp.elf -rsf app.rsf -DAPP_ROMFS=$(PUBLIC)/romfs -icon $(OUT)/tnp_cia.smdh -banner $(BANNER) -target t -ver $(shell python3 version.py --packed) -exefslogo
	python3 version.py --check $(PUBLIC)/tnp.cia

clean:
	rm -rf $(OUT)
-include $(OBJS:.o=.d)
