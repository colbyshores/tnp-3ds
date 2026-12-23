# src/engine/anim/tests — SPRITE ANIMATION CLOCK lane validation
#
#   make check                  synthetic, asset-less selftest (terminal chain,
#                                 ring wrap, -1 hold, self-loop, zero-duration
#                                 skip, malformed foreign cycle, bad inputs)
#   make probe VPK=/path/TNP.VPK
#                               real ANIMS.SEQ: chain census (207 rings / 792
#                                 end-in--1 / 0 malformed), a known looping
#                                 animation wraps, a terminal animation holds
#   make clean
#
# Nothing is bundled: the pack path is a required argument (PROJECT-SPEC §0.3).
# anim.o/seq.o/resource.o compile from their own directories with the same flags
# src/engine uses, proving the lane compiles standalone. libpal.a and libasset.a
# must exist: run `make -C ../../../pal` and `make -C ../../../asset` first.
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

ANIMDIR := ..
ENGD    := ../..
PAL     := ../../../pal
ASSET   := ../../../asset

PKGCONFIG ?= pkg-config
SDL2_LIBS  := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null)
MIXER_LIBS := $(shell $(PKGCONFIG) --libs SDL2_mixer 2>/dev/null)
LDLIBS     := $(SDL2_LIBS) $(MIXER_LIBS) -lm

CPPFLAGS := $(CSTD) $(WARN) -I$(ANIMDIR) -I$(ENGD) -I$(ENGD)/resource \
            -I$(PAL) -I$(ASSET)

SELF  := anim_selftest
PROBE := anim_probe

.PHONY: all check probe clean

all: $(SELF) $(PROBE)

anim.o: $(ANIMDIR)/anim.c $(ANIMDIR)/anim.h $(ENGD)/seq/seq.h
	$(CC) $(CPPFLAGS) -c $(ANIMDIR)/anim.c -o anim.o

seq.o: $(ENGD)/seq/seq.c $(ENGD)/seq/seq.h
	$(CC) $(CPPFLAGS) -c $(ENGD)/seq/seq.c -o seq.o

resource.o: $(ENGD)/resource/resource.c $(ENGD)/resource/resource.h
	$(CC) $(CPPFLAGS) -c $(ENGD)/resource/resource.c -o resource.o

$(SELF): anim_selftest.c anim.o seq.o resource.o $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) anim_selftest.c anim.o seq.o resource.o \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

$(PROBE): anim_probe.c anim.o seq.o resource.o $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) anim_probe.c anim.o seq.o resource.o \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

check: $(SELF)
	./$(SELF)

probe: $(PROBE)
	@test -n "$(VPK)" || { echo "usage: make probe VPK=/path/TNP.VPK"; exit 2; }
	./$(PROBE) $(VPK)

clean:
	rm -f $(SELF) $(PROBE) anim.o seq.o resource.o
