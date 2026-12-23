# src/engine/render/view — view setup (screen metrics, camera basis, frustum)
#
# Builds view_selftest, which asserts EXACT float values (or fabsf < 1e-6 where
# libm error is unavoidable): the pinned renderer.md §5 constants for 320x200
# and 640x480, the identity / yaw-90 / pitch-90 / roll-90 camera bases,
# unit-length frustum planes, and sphere culling behind-near / inside /
# beyond-side / beyond-top / beyond-far / straddling with the frustum
# translated and rotated.
#
#   make          build the selftest
#   make check    build and run it (no arguments, no assets, headless)
#   make clean
#
# view.c compiles from ../ with the same flags src/engine uses
# (-Wall -Wextra -Wno-unused-parameter), proving the module builds standalone:
# it depends on nothing but <math.h> and r3d.h.
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

VIEWDIR := ..
RENDDIR := ../..

CPPFLAGS := $(CSTD) $(WARN) -I$(VIEWDIR) -I$(RENDDIR)
LDLIBS   := -lm

SELF := view_selftest

.PHONY: all check clean

all: $(SELF)

view.o: $(VIEWDIR)/view.c $(VIEWDIR)/view.h $(RENDDIR)/r3d.h
	$(CC) $(CPPFLAGS) -c $(VIEWDIR)/view.c -o view.o

$(SELF): view_selftest.c view.o
	$(CC) $(CPPFLAGS) view_selftest.c view.o $(LDLIBS) -o $@

check: $(SELF)
	./$(SELF)

clean:
	rm -f $(SELF) view.o
