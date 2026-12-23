# src/engine/physics/tests — PHYSICS slice validation harness
#
# Builds physics_selftest, which checks the collision grids + swept-hull trace
# against hand-built geometry with known answers and against a real COMPANY map
# from a USER-SUPPLIED pack (see the header comment in physics_selftest.c).
# Nothing is bundled: the pack path is a required argument.
#
#   make                                    build the selftest
#   make check VPK=/path/to/TC/MAPS.VPK     run it
#   make layout                             prove the ILP32 move-block/trace layout
#   make clean
#
# physics.o is compiled from ../physics.c with the same flags src/engine uses
# (-Wall -Wextra -Wno-unused-parameter), so this target also proves the subsystem
# compiles standalone while the engine tree is mid-flight.
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

PHYDIR  := ..
ENGINE  := ../..
ASSET   := ../../../asset
PAL     := ../../../pal

PKGCONFIG ?= pkg-config
SDL2_LIBS  := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null)
MIXER_LIBS := $(shell $(PKGCONFIG) --libs SDL2_mixer 2>/dev/null)
LDLIBS     := $(SDL2_LIBS) $(MIXER_LIBS) -lm

CPPFLAGS := $(CSTD) $(WARN) -I$(PHYDIR) -I$(ENGINE)/map -I$(ENGINE) -I$(ENGINE)/resource -I$(ENGINE)/zone -I$(PAL) -I$(ASSET)

SELF := physics_selftest

.PHONY: all check layout clean

all: $(SELF)

physics.o: $(PHYDIR)/physics.c $(PHYDIR)/physics.h
	$(CC) $(CPPFLAGS) -c $(PHYDIR)/physics.c -o physics.o

map.o: $(ENGINE)/map/map.c $(ENGINE)/map/map.h
	$(CC) $(CPPFLAGS) -c $(ENGINE)/map/map.c -o map.o

zone.o: $(ENGINE)/zone/zone.c $(ENGINE)/zone/zone.h
	$(CC) $(CPPFLAGS) -c $(ENGINE)/zone/zone.c -o zone.o

resource.o: $(ENGINE)/resource/resource.c $(ENGINE)/resource/resource.h
	$(CC) $(CPPFLAGS) -c $(ENGINE)/resource/resource.c -o resource.o

$(SELF): physics_selftest.c physics.o map.o zone.o resource.o $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) physics_selftest.c physics.o map.o zone.o resource.o \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

check: $(SELF)
	@test -n "$(VPK)" || { echo "usage: make check VPK=/path/to/TC/MAPS.VPK"; exit 2; }
	./$(SELF) "$(VPK)"

# The retail move-block/trace offsets are ILP32. Prove the asserts in physics.h
# hold there (420-byte block, 80-byte slot, every field offset).
layout:
	$(CC) $(CPPFLAGS) -m32 -c $(PHYDIR)/physics.c -o /tmp/physics_layout32.o
	@echo "physics.h record offsets hold for a 32-bit target"

clean:
	rm -f $(SELF) physics.o map.o zone.o resource.o
