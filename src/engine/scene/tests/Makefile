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

# Everything the scene lane's render path reaches, i.e. the engine's own object
# set minus the two files that belong to the binary rather than to the library.
SRCS := scene_entity_realtest.c \
        $(ENGINE)/scene/scene.c \
        $(ENGINE)/anim/anim.c \
        $(ENGINE)/entity/entity.c \
        $(ENGINE)/map/map.c \
        $(ENGINE)/seq/seq.c \
        $(ENGINE)/tex/tex.c \
        $(ENGINE)/resource/resource.c \
        $(ENGINE)/zone/zone.c \
        $(ENGINE)/render/fb.c \
        $(ENGINE)/render/render.c \
        $(ENGINE)/render/video_sink.c \
        $(ENGINE)/render/span.c \
        $(ENGINE)/render/view/view.c \
        $(ENGINE)/render/world/world.c \
        $(ENGINE)/render/project/project.c \
        $(ENGINE)/render/munge/munge.c \
        $(ENGINE)/render/sprite/sprite.c \
        $(wildcard $(ENGINE)/pcode/*.c)

HDRS := $(ENGINE)/scene/scene.h $(ENGINE)/entity/entity.h $(ENGINE)/map/map.h \
        $(ENGINE)/seq/seq.h $(ENGINE)/tex/tex.h $(ENGINE)/anim/anim.h

BIN := scene_entity_realtest
ANIMBIN := scene_anim_realtest
SINKBIN := scene_sink_selftest

MAPS    ?= ../../../../TC/MAPS.VPK
TNP     ?= ../../../../TC/TNP.VPK
MAPNAME ?= MAPS\COMPANY.VBM

.PHONY: all realtest asan animtest animtest-asan sinktest clean

all: $(BIN) $(ANIMBIN)

$(BIN): $(SRCS) $(HDRS)
	$(CC) $(CPPFLAGS) $(SRCS) $(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

# The animation-tick harness compiles the same engine object set with its own
# main; it reaches the anim clock directly (Anim_FrameAtFrame / Anim_ClassifyChain)
# to cross-check the frames the pass drew against the clock's own answer.
ANIM_SRCS := scene_anim_realtest.c $(filter-out scene_entity_realtest.c,$(SRCS))

$(ANIMBIN): $(ANIM_SRCS) $(HDRS)
	$(CC) $(CPPFLAGS) $(ANIM_SRCS) $(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

realtest: $(BIN)
	./$(BIN) "$(MAPS)" "$(TNP)" "$(MAPNAME)"

animtest: $(ANIMBIN)
	./$(ANIMBIN) "$(MAPS)" "$(TNP)" "$(MAPNAME)"

asan: scene_entity_realtest.c $(HDRS)
	$(CC) $(CPPFLAGS) -g -fsanitize=address,undefined $(SRCS) \
	    $(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $(BIN)-asan
	./$(BIN)-asan "$(MAPS)" "$(TNP)" "$(MAPNAME)"

animtest-asan: scene_anim_realtest.c $(HDRS)
	$(CC) $(CPPFLAGS) -g -fsanitize=address,undefined $(ANIM_SRCS) \
	    $(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $(ANIMBIN)-asan
	./$(ANIMBIN)-asan "$(MAPS)" "$(TNP)" "$(MAPNAME)"

# The renderer-sink harness exercises only the Video-menu type-4 sinks (scene.h),
# which store pinned globals and touch no assets. It links the same engine object
# set (minus the asset-bound realtest main) so it builds with the lane, but it
# needs NO packs at run time.
SINK_SRCS := scene_sink_selftest.c $(filter-out scene_entity_realtest.c,$(SRCS))

sinktest: $(SINKBIN)
	./$(SINKBIN)

$(SINKBIN): $(SINK_SRCS) $(HDRS)
	$(CC) $(CPPFLAGS) $(SINK_SRCS) $(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

clean:
	rm -f $(BIN) $(BIN)-asan $(ANIMBIN) $(ANIMBIN)-asan $(SINKBIN)
