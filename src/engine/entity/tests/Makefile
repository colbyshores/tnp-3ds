# src/engine/entity/tests — ENT subsystem validation harness
#
# Builds entity_selftest. With no argument it runs the synthetic half only:
# layout, member-range, the pinned initial state, a hand-built world-actor list
# and the pool. With a pack path it also spawns from real `.VBM` world actors
# through the engine's own Resource/Zone/MAP layers. Nothing is bundled: the
# pack path is an argument, never compiled in (docs/PROJECT-SPEC.md §0.3).
#
#   make                                    build the selftest
#   make check VPK=/path/to/TC/MAPS.VPK     run it over one map (COMPANY)
#   make all  VPK=/path/to/TC/MAPS.VPK      run it over every .VBM in the pack
#   make layout                             prove the ILP32 entity layout
#   make clean
#
# entity.o is compiled from ../entity.c with the same flags src/engine uses
# (-Wall -Wextra -Wno-unused-parameter), so this target also proves the
# subsystem compiles standalone while the engine tree is mid-flight. entity.c
# itself links nothing beyond itself: the zone/resource/map objects below are
# here because the HARNESS builds real maps, not because the lane needs them.
#
# `layout` compiles the same translation unit for a 32-bit target. The retail
# offsets are ILP32 and entity.h asserts the size and slot count with
# _Static_assert; a clean -m32 build proves those asserts hold rather than that
# they were written down.
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

ENTDIR  := ..
MAPDIR  := ../../map
ENGINE  := ../..
ASSET   := ../../../asset
PAL     := ../../../pal

PKGCONFIG ?= pkg-config
SDL2_LIBS  := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null)
MIXER_LIBS := $(shell $(PKGCONFIG) --libs SDL2_mixer 2>/dev/null)
LDLIBS     := $(SDL2_LIBS) $(MIXER_LIBS) -lm

CPPFLAGS := $(CSTD) $(WARN) -I$(ENTDIR) -I$(MAPDIR) -I$(ENGINE) \
            -I$(ENGINE)/resource -I$(ENGINE)/zone -I$(PAL) -I$(ASSET)

SELF := entity_selftest
VPK  ?=

.PHONY: all check runall layout clean

all: $(SELF)

entity.o: $(ENTDIR)/entity.c $(ENTDIR)/entity.h
	$(CC) $(CPPFLAGS) -c $(ENTDIR)/entity.c -o entity.o

map.o: $(MAPDIR)/map.c $(MAPDIR)/map.h
	$(CC) $(CPPFLAGS) -c $(MAPDIR)/map.c -o map.o

# The harness owns the zone the maps are built in, so it links the zone and
# resource subsystems directly rather than through src/engine's tnp_engine.
zone.o: $(ENGINE)/zone/zone.c $(ENGINE)/zone/zone.h
	$(CC) $(CPPFLAGS) -c $(ENGINE)/zone/zone.c -o zone.o

resource.o: $(ENGINE)/resource/resource.c $(ENGINE)/resource/resource.h
	$(CC) $(CPPFLAGS) -c $(ENGINE)/resource/resource.c -o resource.o

$(SELF): entity_selftest.c entity.o map.o zone.o resource.o \
         $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) entity_selftest.c entity.o map.o zone.o resource.o \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

# Synthetic half only — no pack, no assets, runs anywhere.
synthetic: $(SELF)
	./$(SELF)

check: $(SELF)
	@test -n "$(VPK)" || { echo "usage: make check VPK=/path/to/TC/MAPS.VPK"; exit 2; }
	./$(SELF) "$(VPK)"

runall: $(SELF)
	@test -n "$(VPK)" || { echo "usage: make runall VPK=/path/to/TC/MAPS.VPK"; exit 2; }
	./$(SELF) "$(VPK)" --all

# The retail entity offsets are ILP32. Prove the asserts in entity.h hold there.
layout:
	$(CC) $(CPPFLAGS) -m32 -c $(ENTDIR)/entity.c -o /tmp/entity_layout32.o
	@echo "entity.h size and slot count hold for a 32-bit target"

clean:
	rm -f $(SELF) entity.o map.o zone.o resource.o
