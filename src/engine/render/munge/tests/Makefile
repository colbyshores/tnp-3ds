# src/engine/render/munge/tests — SURFACE-CACHE LIGHTING validation harness
#
#   make                       build lightmap_probe + munge_selftest
#   make probe MAPS=/path/MAPS.VPK MAP='MAPS\COMPANY.VBM'   run the raw/decoded probe
#   make check                 run the synthetic exact-byte bake test (no assets)
#   make clean
#
# lightmap_probe mounts a USER-SUPPLIED pack through the engine's own
# Resource/Zone/MAP subsystems and reports the per-texel light range two ways
# (raw source bytes vs the stored, halved texels the bake consumes). Nothing is
# bundled: the pack path is a required argument (PROJECT-SPEC §0.3).
#
# munge_selftest is asset-less: it feeds hand-built lightmap/texel arrays to the
# bake and checks exact output bytes, so it runs with no pack mounted.
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

MUNGEDIR := ..
RENDER   := ../..
ENGINE   := ../../..
MAP      := ../../../map
RESOURCE := ../../../resource
ZONE     := ../../../zone
TEX      := ../../../tex
ASSET    := ../../../../asset
PAL      := ../../../../pal

PKGCONFIG ?= pkg-config
SDL2_LIBS  := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null)
MIXER_LIBS := $(shell $(PKGCONFIG) --libs SDL2_mixer 2>/dev/null)
LDLIBS     := $(SDL2_LIBS) $(MIXER_LIBS) -lm

CPPFLAGS := $(CSTD) $(WARN) -I$(MUNGEDIR) -I$(RENDER) -I$(ENGINE) \
            -I$(MAP) -I$(RESOURCE) -I$(ZONE) -I$(TEX) -I$(PAL) -I$(ASSET)

PROBE := lightmap_probe
ORIENT := colormap_orient
SELF  := munge_selftest

.PHONY: all probe check clean

all: $(PROBE) $(ORIENT) $(SELF)

map.o: $(MAP)/map.c $(MAP)/map.h
	$(CC) $(CPPFLAGS) -c $(MAP)/map.c -o map.o

zone.o: $(ZONE)/zone.c $(ZONE)/zone.h
	$(CC) $(CPPFLAGS) -c $(ZONE)/zone.c -o zone.o

resource.o: $(RESOURCE)/resource.c $(RESOURCE)/resource.h
	$(CC) $(CPPFLAGS) -c $(RESOURCE)/resource.c -o resource.o

munge.o: $(MUNGEDIR)/munge.c $(MUNGEDIR)/munge.h
	$(CC) $(CPPFLAGS) -c $(MUNGEDIR)/munge.c -o munge.o

tex.o: $(TEX)/tex.c $(TEX)/tex.h
	$(CC) $(CPPFLAGS) -c $(TEX)/tex.c -o tex.o

$(PROBE): lightmap_probe.c map.o zone.o resource.o $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) lightmap_probe.c map.o zone.o resource.o \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

$(ORIENT): colormap_orient.c tex.o zone.o resource.o $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) colormap_orient.c tex.o zone.o resource.o \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

$(SELF): munge_selftest.c munge.o $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) munge_selftest.c munge.o \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

probe: $(PROBE)
	@test -n "$(MAPS)" || { echo "usage: make probe MAPS=/path/MAPS.VPK MAP='MAPS\\COMPANY.VBM'"; exit 2; }
	./$(PROBE) "$(MAPS)" "$(MAP)"

check: $(SELF)
	./$(SELF)

clean:
	rm -f $(PROBE) $(ORIENT) $(SELF) map.o zone.o resource.o tex.o munge.o
