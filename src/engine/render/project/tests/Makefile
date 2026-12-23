# src/engine/render/project — face projection + polygon span emission
#
# Builds project_selftest, which exercises Proj_Face (world -> view -> screen,
# near-plane clip) and Proj_DrawFace (convex scan conversion -> span core) on
# synthetic input and asserts EXACT values: a hand-computed screen rectangle,
# rejection of a face behind the camera, the clipped vertex count and depths for
# a near-plane straddle, exact framebuffer byte patterns for a 2x2 texture and a
# solid fill, clip-rect behaviour with coordinate advance, the rounded affine
# texture step, and a guard buffer that must survive concave, degenerate,
# off-screen and non-finite polygons.
#
#   make          build the selftest
#   make check    build and run it (no arguments, no assets, headless)
#   make clean
#
# project.c/span.o/fb.o compile from ../ and ../../render with the same flags
# src/engine uses (-Wall -Wextra -Wno-unused-parameter), proving the lane
# compiles standalone. map.h is included for MapFace but no Map_ function is
# called, so the harness needs no zone/resource objects. libpal.a must exist:
# run `make -C ../../../../pal` first if not.
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

# Paths are relative to this directory (make runs here), like render/tests.
PROJDIR := ..
RENDDIR := ../..
MAPDIR  := ../../../map
ZONEDIR := ../../../zone
PAL     := ../../../../pal

PKGCONFIG ?= pkg-config
SDL2_LIBS  := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null)
MIXER_LIBS := $(shell $(PKGCONFIG) --libs SDL2_mixer 2>/dev/null)
LDLIBS     := $(SDL2_LIBS) $(MIXER_LIBS) -lm

CPPFLAGS := $(CSTD) $(WARN) -I$(PROJDIR) -I$(RENDDIR) -I$(MAPDIR) -I$(ZONEDIR) -I$(PAL)

SELF := project_selftest

.PHONY: all check clean

all: $(SELF)

project.o: $(PROJDIR)/project.c $(PROJDIR)/project.h \
           $(RENDDIR)/r3d.h $(RENDDIR)/span.h $(MAPDIR)/map.h
	$(CC) $(CPPFLAGS) -c $(PROJDIR)/project.c -o project.o

span.o: $(RENDDIR)/span.c $(RENDDIR)/span.h $(RENDDIR)/fb.h
	$(CC) $(CPPFLAGS) -c $(RENDDIR)/span.c -o span.o

fb.o: $(RENDDIR)/fb.c $(RENDDIR)/fb.h
	$(CC) $(CPPFLAGS) -c $(RENDDIR)/fb.c -o fb.o

$(SELF): project_selftest.c project.o span.o fb.o $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) project_selftest.c project.o span.o fb.o \
		$(PAL)/libpal.a $(LDLIBS) -o $@

check: $(SELF)
	./$(SELF)

clean:
	rm -f $(SELF) project.o span.o fb.o
