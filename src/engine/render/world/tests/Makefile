# src/engine/render/world/tests — BSP world-face collection validation
#
# Builds world_selftest. The synthetic half needs nothing; the real half mounts a
# USER-SUPPLIED pack through the engine's Resource/Zone subsystems, loads one
# `.VBM` with Map_Load and traverses it (see the header comment in
# world_selftest.c). Nothing is bundled: the pack path is an argument.
#
#   make                                            build (synthetic tests run
#                                                   with no assets)
#   make check VPK=/path/to/TC/MAPS.VPK             run everything, real map too
#   make check VPK=... MAP='MAPS\COMPANY.VBM'      pick the map entry
#   make clean
#
# world.o compiles from ../world.c with the same flags src/engine uses
# (-Wall -Wextra -Wno-unused-parameter), which also proves the module stays
# libc-free: `make boundary` in src/engine whitelists no math or string symbols.
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

WDIR    := ..
RENDIR  := ../..
MAPDIR  := ../../../map
ENGINE  := ../../..
ASSET   := ../../../../asset
PAL     := ../../../../pal

PKGCONFIG ?= pkg-config
SDL2_LIBS  := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null)
MIXER_LIBS := $(shell $(PKGCONFIG) --libs SDL2_mixer 2>/dev/null)
LDLIBS     := $(SDL2_LIBS) $(MIXER_LIBS) -lm

CPPFLAGS := $(CSTD) $(WARN) -I$(WDIR) -I$(RENDIR) -I$(MAPDIR) -I$(ENGINE) \
            -I$(ENGINE)/resource -I$(ENGINE)/zone -I$(PAL) -I$(ASSET)

SELF := world_selftest

.PHONY: all check clean

all: $(SELF)

world.o: $(WDIR)/world.c $(WDIR)/world.h $(WDIR)/../r3d.h $(MAPDIR)/map.h
	$(CC) $(CPPFLAGS) -c $(WDIR)/world.c -o world.o

map.o: $(MAPDIR)/map.c $(MAPDIR)/map.h
	$(CC) $(CPPFLAGS) -c $(MAPDIR)/map.c -o map.o

# The harness owns the zone the map is built in, so it links the zone and
# resource subsystems directly rather than through src/engine's tnp_engine.
zone.o: $(ENGINE)/zone/zone.c $(ENGINE)/zone/zone.h
	$(CC) $(CPPFLAGS) -c $(ENGINE)/zone/zone.c -o zone.o

resource.o: $(ENGINE)/resource/resource.c $(ENGINE)/resource/resource.h
	$(CC) $(CPPFLAGS) -c $(ENGINE)/resource/resource.c -o resource.o

$(SELF): world_selftest.c world.o map.o zone.o resource.o \
         $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) world_selftest.c world.o map.o zone.o resource.o \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

check: $(SELF)
	@test -n "$(VPK)" || { echo "usage: make check VPK=/path/to/TC/MAPS.VPK [MAP='MAPS\\COMPANY.VBM']"; exit 2; }
	./$(SELF) "$(VPK)" $(if $(MAP),--map "$(MAP)")

clean:
	rm -f $(SELF) world.o map.o zone.o resource.o
