# src/engine/map/tests — MAP subsystem validation harness
#
# Builds map_selftest, which mounts a USER-SUPPLIED pack through the engine's
# Resource/Zone subsystems, loads every `.VBM` entry it contains with Map_Load,
# and checks the structures Phase 2 pinned (see the header comment in
# map_selftest.c). Nothing is bundled: the pack path is a required argument.
#
#   make                                    build the selftest
#   make check VPK=/path/to/TC/MAPS.VPK     run it over every map in that pack
#   make header                             the dead header fields; no pack needed
#   make layout                             prove the ILP32 record strides
#   make clean
#
# map.o is compiled from ../map.c with the same flags src/engine uses
# (-Wall -Wextra -Wno-unused-parameter), so this target also proves the
# subsystem compiles standalone while the engine tree is mid-flight.
#
# `layout` compiles the same translation unit for a 32-bit target. The record
# offsets in map.h are the retail ILP32 offsets, and map.h asserts them with
# _Static_assert; a clean -m32 build is what proves those asserts hold rather
# than that they were written down.
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

MAPDIR  := ..
ENGINE  := ../..
ASSET   := ../../../asset
PAL     := ../../../pal

PKGCONFIG ?= pkg-config
SDL2_LIBS  := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null)
MIXER_LIBS := $(shell $(PKGCONFIG) --libs SDL2_mixer 2>/dev/null)
LDLIBS     := $(SDL2_LIBS) $(MIXER_LIBS) -lm

CPPFLAGS := $(CSTD) $(WARN) -I$(MAPDIR) -I$(ENGINE) -I$(ENGINE)/resource -I$(ENGINE)/zone -I$(PAL) -I$(ASSET)

SELF := map_selftest

.PHONY: all check header layout clean

all: $(SELF) map_header_test

# The dead header fields, on a map made in the test: no pack needed.
map_header_test: map_header_test.c $(MAPDIR)/map.c $(MAPDIR)/map.h $(ENGINE)/zone/zone.c
	$(CC) $(CPPFLAGS) map_header_test.c $(MAPDIR)/map.c $(ENGINE)/zone/zone.c -lm -o $@

header: map_header_test
	./map_header_test

map.o: $(MAPDIR)/map.c $(MAPDIR)/map.h
	$(CC) $(CPPFLAGS) -c $(MAPDIR)/map.c -o map.o

# The harness owns the zone the map is built in, so it links the zone and
# resource subsystems directly rather than through src/engine's tnp_engine.
zone.o: $(ENGINE)/zone/zone.c $(ENGINE)/zone/zone.h
	$(CC) $(CPPFLAGS) -c $(ENGINE)/zone/zone.c -o zone.o

resource.o: $(ENGINE)/resource/resource.c $(ENGINE)/resource/resource.h
	$(CC) $(CPPFLAGS) -c $(ENGINE)/resource/resource.c -o resource.o

$(SELF): map_selftest.c map.o zone.o resource.o $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) map_selftest.c map.o zone.o resource.o \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

check: $(SELF) header
	@test -n "$(VPK)" || { echo "usage: make check VPK=/path/to/TC/MAPS.VPK"; exit 2; }
	./$(SELF) "$(VPK)"

# The retail struct offsets are ILP32. Prove the asserts in map.h hold there.
layout:
	$(CC) $(CPPFLAGS) -m32 -c $(MAPDIR)/map.c -o /tmp/map_layout32.o
	@echo "map.h record offsets hold for a 32-bit target"

clean:
	rm -f $(SELF) map_header_test map.o zone.o resource.o
