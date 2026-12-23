# Take No Prisoners — Phase 3 zone allocator (subsystem 2)
#
# Builds the Zone allocator (src/engine/zone/zone.c) and its standalone test
# driver. The allocator's only platform surface is the PAL, so the test binary
# links against ../../pal/libpal.a exactly the way the engine will.
#
# The engine Makefile globs `*/ *.c` one level deep, so the test driver lives in
# tests/ on purpose: it must not be swept into libengine.a.
#
# Usage:
#   make          # compile zone.c only (what libengine.a would take)
#   make test     # build and run the test driver
#   make layout32 # compile zone.c with -m32 to prove the pinned ILP32 layout
#   make clean
#
# Provenance: original.

CC      ?= cc
AR      ?= ar
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter
CPPBASE := -D_DEFAULT_SOURCE -I. -I../../pal

PKGCONFIG ?= pkg-config

# PAL_Log / PAL_FatalError live in pal_desktop.o, which references SDL2 when the
# PAL was built with it. Match that configuration so the test link resolves.
HAVE_SDL2 := $(shell $(PKGCONFIG) --exists sdl2 2>/dev/null && echo yes)

CPPFLAGS_EXTRA :=
LDLIBS         :=

ifeq ($(HAVE_SDL2),yes)
  CPPFLAGS_EXTRA += -DPAL_HAVE_SDL2 $(shell $(PKGCONFIG) --cflags sdl2)
  LDLIBS         += $(shell $(PKGCONFIG) --libs sdl2)
endif

LIBPAL := ../../pal/libpal.a

CFLAGS := $(CSTD) $(WARN) $(CPPBASE) $(CPPFLAGS_EXTRA)

.PHONY: all test layout32 clean

all: zone.o

$(LIBPAL):
	$(MAKE) -C ../../pal

zone.o: zone.c zone.h
	$(CC) $(CFLAGS) -c zone.c -o $@

tests/test_zone: tests/test_zone.c zone.c zone.h $(LIBPAL)
	$(CC) $(CFLAGS) tests/test_zone.c zone.c $(LIBPAL) $(LDLIBS) -o $@

test: tests/test_zone
	@./tests/test_zone

# The 0x28 MemBlock header is pinned from the x86 image. Compiling for ILP32
# exercises the _Static_asserts in zone.h that pin it; no 32-bit PAL is needed
# because this only compiles.
layout32:
	@mkdir -p /tmp/kilo/zone32
	$(CC) $(CFLAGS) -m32 -c zone.c -o /tmp/kilo/zone32/zone.o
	@echo "layout32: ILP32 layout assertions hold"

clean:
	rm -f zone.o tests/test_zone
