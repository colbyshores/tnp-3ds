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
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

RENDDIR := ..
ENGINE  := ../..
PAL     := ../../../pal

PKGCONFIG ?= pkg-config
SDL2_LIBS  := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null)
MIXER_LIBS := $(shell $(PKGCONFIG) --libs SDL2_mixer 2>/dev/null)
LDLIBS     := $(SDL2_LIBS) $(MIXER_LIBS) -lm

CPPFLAGS := $(CSTD) $(WARN) -I$(RENDDIR) -I$(PAL)
# The particle / activepulse selftest is pure computation (no PAL): it pulls
# clactors.h for the render-record mirror type, so the engine root is on the path.
FXCPPFLAGS := $(CSTD) $(WARN) -I$(RENDDIR) -I$(ENGINE)
# The colour / software-box selftest links the span core (span.h -> fb.h -> pal.h), so
# PAL is on the include path, but it links no fb.o / libpal.a (the Ren_Framebuffer struct
# is filled directly and span.c calls no PAL function).
COLORCPPFLAGS := $(CSTD) $(WARN) -I$(RENDDIR) -I$(ENGINE) -I$(PAL)

SELF := render_selftest
FXSELF := render_fx_selftest
COLORSELF := render_color_selftest
SMOKE := particle_draw_smoke

.PHONY: all check fxcheck colorcheck smokecheck clean

all: $(SELF) $(FXSELF) $(COLORSELF) $(SMOKE)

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

check: $(SELF) $(FXSELF) $(COLORSELF) $(SMOKE)
	./$(SELF)
	./$(FXSELF)
	./$(COLORSELF)
	./$(SMOKE)

# The particle pool / emit / §7 spawn entry and the ACTIVEPULSE render-record
# reset are pure byte computation: link particle.c + activepulse.c + clactors.c
# against the test only (no PAL). clactors.c backs the render-record mirror the
# test drives (Clactors_Init / SetFlags / GetFlags).
$(FXSELF): render_fx_selftest.c $(RENDDIR)/particle.c $(RENDDIR)/particle.h \
           $(RENDDIR)/activepulse.c $(RENDDIR)/activepulse.h \
           $(ENGINE)/clactors/clactors.c $(ENGINE)/clactors/clactors.h
	$(CC) $(FXCPPFLAGS) render_fx_selftest.c $(RENDDIR)/particle.c $(RENDDIR)/activepulse.c \
		$(ENGINE)/clactors/clactors.c -o $@

fxcheck: $(FXSELF)
	./$(FXSELF)

# The particle colour / software-box selftest is pure computation + the span core: it links
# particle_color.c + particle.c + span.c against the test only (no PAL link, no fb.o).
$(COLORSELF): render_color_selftest.c $(RENDDIR)/particle_color.c $(RENDDIR)/particle_color.h \
              $(RENDDIR)/particle.c $(RENDDIR)/particle.h $(RENDDIR)/r3d.h \
              $(RENDDIR)/span.c $(RENDDIR)/span.h $(RENDDIR)/fb.h
	$(CC) $(COLORCPPFLAGS) render_color_selftest.c $(RENDDIR)/particle_color.c \
		$(RENDDIR)/particle.c $(RENDDIR)/span.c -o $@

colorcheck: $(COLORSELF)
	./$(COLORSELF)

# The phase_render particle draw smoke test: spawn -> think -> project -> span
# fill into a sub-rect-clipped framebuffer. Pure computation + the span core + the
# view builder: links particle.c + particle_color.c + span.c + view/view.c against
# the test only (no PAL link, no fb.o — the Ren_Framebuffer struct is filled
# directly).
$(SMOKE): particle_draw_smoke.c $(RENDDIR)/particle.c $(RENDDIR)/particle_color.c \
          $(RENDDIR)/span.c $(RENDDIR)/span.h $(RENDDIR)/fb.h \
          $(RENDDIR)/view/view.c $(RENDDIR)/view/view.h $(RENDDIR)/r3d.h
	$(CC) $(COLORCPPFLAGS) particle_draw_smoke.c $(RENDDIR)/particle.c \
		$(RENDDIR)/particle_color.c $(RENDDIR)/span.c $(RENDDIR)/view/view.c -lm -o $@

smokecheck: $(SMOKE)
	./$(SMOKE)

clean:
	rm -f $(SELF) $(FXSELF) $(COLORSELF) $(SMOKE) render.o span.o fb.o video_sink.o
