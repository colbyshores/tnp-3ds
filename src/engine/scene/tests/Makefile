# src/engine/scene/tests — runtime-entity scene pass validation harness
#
# Builds one harness, scene_entity_realtest, and nothing else. It is its own
# makefile so it neither clobbers nor depends on the other lanes' objects.
#
# Unlike the world/pcode harnesses this one is ASSET-BOUND: the behaviour under
# test is "which .SEQ frame does this entity's state resolve to", which cannot be
# answered without the real ANIMS.SEQ, the real .SFD sheets and a real .VBM (the
# `type`/`actortype` fallbacks go through Map_FindKey). So it links the same
# object set as tnp_engine — minus engine_main.c (its own main) and
# engine_frame.c (the frame loop, which the harness does not exercise) — plus the
# real libpal.a and libasset.a, and it needs the shipped packs at run time.
#
#   make            build the harness
#   make realtest   build and run it against the TC packs
#   make asan       rebuild + run under ASan/UBSan
#   make clean
#
# Usage:
#   make -f Makefile realtest
#   make -f Makefile realtest MAPS=../../../../TC/MAPS.VPK \
#                             TNP=../../../../TC/TNP.VPK MAPNAME='MAPS\COMPANY.VBM'
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

ENGINE  := ../..
PAL     := ../../../pal
ASSET   := ../../../asset

INCS := -I$(ENGINE) -I$(ENGINE)/scene -I$(ENGINE)/entity -I$(ENGINE)/map \
        -I$(ENGINE)/resource -I$(ENGINE)/zone -I$(ENGINE)/tex \
        -I$(ENGINE)/render -I$(ENGINE)/render/view -I$(ENGINE)/render/world \
        -I$(ENGINE)/render/project -I$(ENGINE)/render/munge \
        -I$(ENGINE)/render/sprite -I$(ASSET) -I$(PAL)
CPPFLAGS := $(CSTD) $(WARN) $(INCS)

PKGCONFIG  ?= pkg-config
SDL2_LIBS  := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null)
MIXER_LIBS := $(shell $(PKGCONFIG) --libs SDL2_mixer 2>/dev/null)
LDLIBS     := $(SDL2_LIBS) $(MIXER_LIBS) -lm

SRCS := scene_entity_realtest.c

.DEFAULT_GOAL := all
LIBENGINE := $(ENGINE)/libengine.a
.PHONY: engine-lib
engine-lib:
	@$(MAKE) -s -C $(ENGINE) libengine.a
$(LIBENGINE): engine-lib ;

# The sanitizer builds compile the engine sources too: the library is not instrumented.
ENGINE_SRCS := $(filter-out $(ENGINE)/engine_main.c,$(wildcard $(ENGINE)/*.c)) \
        $(filter-out $(ENGINE)/tests/%,$(wildcard $(ENGINE)/*/*.c)) \
        $(foreach d,view world project munge sprite,$(wildcard $(ENGINE)/render/$(d)/*.c))

HDRS := $(ENGINE)/scene/scene.h $(ENGINE)/entity/entity.h $(ENGINE)/map/map.h \
        $(ENGINE)/seq/seq.h $(ENGINE)/tex/tex.h $(ENGINE)/anim/anim.h

BIN := scene_entity_realtest
ANIMBIN := scene_anim_realtest
SINKBIN := scene_sink_selftest
CLEARBIN := scene_clear_realtest
LIGHTBIN := scene_light_realtest
FXBIN := scene_fx_realtest
MEMBIN := scene_memory_test
SEQBIN := seq_memory_test

MAPS    ?= ../../../../TC/MAPS.VPK
TNP     ?= ../../../../TC/TNP.VPK
MAPNAME ?= MAPS\COMPANY.VBM

.PHONY: demotest all realtest asan animtest animtest-asan sinktest clean

all: $(BIN) $(ANIMBIN)

$(BIN): $(SRCS) $(HDRS) $(LIBENGINE)
	$(CC) $(CPPFLAGS) $(SRCS) $(LIBENGINE) $(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

# The animation-tick harness compiles the same engine object set with its own
# main; it reaches the anim clock directly (Anim_FrameAtFrame / Anim_ClassifyChain)
# to cross-check the frames the pass drew against the clock's own answer.
ANIM_SRCS := scene_anim_realtest.c $(filter-out scene_entity_realtest.c,$(SRCS))

$(ANIMBIN): $(ANIM_SRCS) $(HDRS)
	$(CC) $(CPPFLAGS) $(ANIM_SRCS) $(LIBENGINE) $(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

# Includes scene.c, with its own texture loader; libengine.a gives the rest.
$(MEMBIN): scene_memory_test.c $(ENGINE)/scene/scene.c $(HDRS) $(LIBENGINE)
	$(CC) $(CPPFLAGS) scene_memory_test.c $(LIBENGINE) $(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

$(SEQBIN): seq_memory_test.c $(ENGINE)/seq/seq.c $(ENGINE)/seq/seq.h
	$(CC) $(CPPFLAGS) seq_memory_test.c $(PAL)/libpal.a $(LDLIBS) -o $@

realtest: $(BIN) $(CLEARBIN) $(LIGHTBIN) $(FXBIN) $(MEMBIN) $(SEQBIN)
	./$(MEMBIN)
	./$(SEQBIN)
	./$(BIN) "$(MAPS)" "$(TNP)" "$(MAPNAME)"
	./$(CLEARBIN) "$(MAPS)" "$(TNP)"
	./$(LIGHTBIN) "$(MAPS)" "$(TNP)"
	./$(FXBIN) "$(MAPS)" "$(TNP)"

$(CLEARBIN) $(LIGHTBIN) $(FXBIN): %: %.c $(HDRS) $(LIBENGINE)
	$(CC) $(CPPFLAGS) $< $(LIBENGINE) $(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

animtest: $(ANIMBIN)
	./$(ANIMBIN) "$(MAPS)" "$(TNP)" "$(MAPNAME)"

asan: scene_entity_realtest.c $(HDRS)
	$(CC) $(CPPFLAGS) -g -fsanitize=address,undefined $(SRCS) \
	    $(ENGINE_SRCS) $(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $(BIN)-asan
	./$(BIN)-asan "$(MAPS)" "$(TNP)" "$(MAPNAME)"

animtest-asan: scene_anim_realtest.c $(HDRS)
	$(CC) $(CPPFLAGS) -g -fsanitize=address,undefined $(ANIM_SRCS) \
	    $(ENGINE_SRCS) $(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $(ANIMBIN)-asan
	./$(ANIMBIN)-asan "$(MAPS)" "$(TNP)" "$(MAPNAME)"

# The renderer-sink harness exercises only the Video-menu type-4 sinks (scene.h),
# which store pinned globals and touch no assets. It links the same engine object
# set (minus the asset-bound realtest main) so it builds with the lane, but it
# needs NO packs at run time.
SINK_SRCS := scene_sink_selftest.c $(filter-out scene_entity_realtest.c,$(SRCS))

sinktest: $(SINKBIN)
	./$(SINKBIN)

$(SINKBIN): $(SINK_SRCS) $(HDRS)
	$(CC) $(CPPFLAGS) $(SINK_SRCS) $(LIBENGINE) $(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

# A minute of a recording: no opaque face may be drawn without its texture. The zone purges
# texture pixels all the time in play; scene.c has to bring them back.
DEMO ?= ../../../../TC/DEMO1.DEM
demotest:
	@SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy $(ENGINE)/tnp_engine --vpk "$(TNP)" \
	    --vpk "$(MAPS)" --playdemo "$(DEMO)" --frames 1800 2>&1 | \
	  sed -n 's/.*scene: .*fallback=\([0-9]*\).*/\1/p' | \
	  awk '{ n++; bad += $$1 } END { printf "demotest: %d frames, %d untextured faces\n", n, bad; \
	         exit !(n > 1000 && bad == 0) }'

clean:
	rm -f $(CLEARBIN) $(LIGHTBIN) $(FXBIN) $(MEMBIN) $(SEQBIN) $(BIN) $(BIN)-asan $(ANIMBIN) $(ANIMBIN)-asan $(SINKBIN)
