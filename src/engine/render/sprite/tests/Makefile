# src/engine/render/sprite/tests — SPRITE billboard lane validation
#
#   make check                     synthetic, asset-less selftest (SFD parse,
#                                  exact-byte camera billboard, colormap,
#                                  transparency, clipping, Z test, types)
#   make probe VPK=/path/TNP.VPK   load REAL .SFD sheets through Resource
#   make census VPK=/path/TNP.VPK  parse EVERY .SFD in the pack and compare
#                                  against the published census
#   make pixels VPK=/path/TNP.VPK SHEET='SPRITES\SPRITE1R.SFD' FRAME=0 \
#                [PNG=out.png] [REF=extracted.sfd]
#                                  per-frame PIXEL evidence: distinct palette
#                                  indices, transparency, entropy, opaque bbox,
#                                  ASCII preview, indexed PNG in VAMPIRE.PAL
#   make verify VPK=/path/TNP.VPK  assert the compressed (Sprite1r) and stored
#                                  (Sprite2c) audit cases on shipped data
#   make coherence VPK=/path/TNP.VPK
#                                  decode EVERY .SFD and compare the archive-
#                                  compressed sheets against the stored ones
#   make clean
#
# Nothing is bundled: the pack paths are required arguments (PROJECT-SPEC
# §0.3). sprite.o/span.o/fb.o/view.o/resource.o compile from their own
# directories with the same flags src/engine uses, proving the lane compiles
# standalone. libpal.a and libasset.a must exist: run `make -C ../../../../pal`
# and `make -C ../../../../asset` first if not.
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

SPRITEDIR := ..
RENDDIR   := ../..
ENGD      := ../../..
ASSET     := ../../../../asset
PAL       := ../../../../pal

PKGCONFIG ?= pkg-config
SDL2_LIBS  := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null)
MIXER_LIBS := $(shell $(PKGCONFIG) --libs SDL2_mixer 2>/dev/null)
LDLIBS     := $(SDL2_LIBS) $(MIXER_LIBS) -lm

CPPFLAGS := $(CSTD) $(WARN) -I$(SPRITEDIR) -I$(RENDDIR) -I$(ENGD)/resource \
            -I$(PAL) -I$(ASSET)

FRAME ?= 0

SELF  := sprite_selftest
SPAN  := sprite_span_test
PROBE := sfd_probe
PIXELS := sfd_pixels

.PHONY: all check probe census pixels verify coherence clean

all: $(SELF) $(PROBE) $(PIXELS)

sprite.o: $(SPRITEDIR)/sprite.c $(SPRITEDIR)/sprite.h
	$(CC) $(CPPFLAGS) -c $(SPRITEDIR)/sprite.c -o sprite.o

span.o: $(RENDDIR)/span.c $(RENDDIR)/span.h $(RENDDIR)/fb.h
	$(CC) $(CPPFLAGS) -c $(RENDDIR)/span.c -o span.o

fb.o: $(RENDDIR)/fb.c $(RENDDIR)/fb.h
	$(CC) $(CPPFLAGS) -c $(RENDDIR)/fb.c -o fb.o

project.o: $(RENDDIR)/project/project.c $(RENDDIR)/project/project.h
	$(CC) $(CPPFLAGS) -I$(ENGD)/zone -c $(RENDDIR)/project/project.c -o project.o

view.o: $(RENDDIR)/view/view.c $(RENDDIR)/view/view.h
	$(CC) $(CPPFLAGS) -c $(RENDDIR)/view/view.c -o view.o

resource.o: $(ENGD)/resource/resource.c $(ENGD)/resource/resource.h
	$(CC) $(CPPFLAGS) -c $(ENGD)/resource/resource.c -o resource.o

$(SELF): sprite_selftest.c sprite.o span.o fb.o view.o project.o resource.o \
         $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) -I$(ENGD)/zone sprite_selftest.c sprite.o span.o fb.o view.o project.o \
		resource.o $(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

$(PROBE): sfd_probe.c sprite.o span.o fb.o resource.o $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) sfd_probe.c sprite.o span.o fb.o resource.o \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

$(PIXELS): sfd_pixels.c sprite.o span.o fb.o resource.o \
           $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) sfd_pixels.c sprite.o span.o fb.o resource.o \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

# Includes sprite.c, for the static scanline filler.
$(SPAN): sprite_span_test.c $(SPRITEDIR)/sprite.c $(SPRITEDIR)/sprite.h span.o fb.o view.o project.o \
         resource.o $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) -O1 -I$(ENGD)/zone sprite_span_test.c span.o fb.o view.o project.o \
		resource.o $(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

check: $(SELF) $(SPAN)
	./$(SPAN)
	./$(SELF)

probe: $(PROBE)
	@test -n "$(VPK)" || { echo "usage: make probe VPK=/path/TNP.VPK [NAME ...]"; exit 2; }
	./$(PROBE) $(VPK) $(ARGS)

census: $(PROBE)
	@test -n "$(VPK)" || { echo "usage: make census VPK=/path/TNP.VPK"; exit 2; }
	./$(PROBE) $(VPK) --all

pixels: $(PIXELS)
	@test -n "$(VPK)" || { echo "usage: make pixels VPK=/path/TNP.VPK SHEET='SPRITES\\SHEET.SFD' FRAME=0 [PNG=out.png] [REF=extracted.sfd]"; exit 2; }
	./$(PIXELS) $(VPK) "$(SHEET)" $(FRAME) \
		$(if $(PNG),--png $(PNG)) $(if $(REF),--ref $(REF))

verify: $(PIXELS)
	@test -n "$(VPK)" || { echo "usage: make verify VPK=/path/TNP.VPK"; exit 2; }
	./$(PIXELS) $(VPK) --verify

coherence: $(PIXELS)
	@test -n "$(VPK)" || { echo "usage: make coherence VPK=/path/TNP.VPK"; exit 2; }
	./$(PIXELS) $(VPK) --coherence

clean:
	rm -f $(SELF) $(SPAN) $(PROBE) $(PIXELS) sprite.o span.o fb.o view.o project.o resource.o
