# src/engine/render/tests — span rasteriser core + frame structure validation
#
# Builds render_selftest, which exercises the span core on synthetic input and
# asserts EXACT byte outputs (no reference framebuffer exists for this slice):
# solid spans clip-exact, 1x1/2x2 affine texture patterns, per-edge clipping
# with coordinate advance, 16-bit Z test/write, the chop fixed-point helper,
# the pinned mip clamp formula, headless PAL attach, and the frame structure
# including the x87 bracket placement (control word probed inside the passes
# on x86 targets).
#
#   make          build the selftest
#   make check    build and run it (no arguments, no assets, headless)
#   make clean
#
# render.o/span.o/fb.o compile from ../ with the same flags src/engine uses
# (-Wall -Wextra -Wno-unused-parameter), proving the subsystem compiles
# standalone. libpal.a must exist: run `make -C ../../../pal` first if not.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

RENDDIR := ..
PAL     := ../../../pal

PKGCONFIG ?= pkg-config
SDL2_LIBS  := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null)
MIXER_LIBS := $(shell $(PKGCONFIG) --libs SDL2_mixer 2>/dev/null)
LDLIBS     := $(SDL2_LIBS) $(MIXER_LIBS) -lm

CPPFLAGS := $(CSTD) $(WARN) -I$(RENDDIR) -I$(PAL)

SELF := render_selftest

.PHONY: all check clean

all: $(SELF)

fb.o: $(RENDDIR)/fb.c $(RENDDIR)/fb.h
	$(CC) $(CPPFLAGS) -c $(RENDDIR)/fb.c -o fb.o

span.o: $(RENDDIR)/span.c $(RENDDIR)/span.h $(RENDDIR)/fb.h
	$(CC) $(CPPFLAGS) -c $(RENDDIR)/span.c -o span.o

render.o: $(RENDDIR)/render.c $(RENDDIR)/render.h $(RENDDIR)/span.h $(RENDDIR)/fb.h
	$(CC) $(CPPFLAGS) -c $(RENDDIR)/render.c -o render.o

video_sink.o: $(RENDDIR)/video_sink.c $(RENDDIR)/video_sink.h $(RENDDIR)/fb.h
	$(CC) $(CPPFLAGS) -c $(RENDDIR)/video_sink.c -o video_sink.o

$(SELF): render_selftest.c render.o span.o fb.o video_sink.o $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) render_selftest.c render.o span.o fb.o video_sink.o \
		$(PAL)/libpal.a $(LDLIBS) -o $@

check: $(SELF)
	./$(SELF)

clean:
	rm -f $(SELF) render.o span.o fb.o video_sink.o
