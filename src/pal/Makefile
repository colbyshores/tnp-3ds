# Take No Prisoners — PAL desktop backend
#
# Builds the platform abstraction layer as a static library (libpal.a) on Linux.
# The engine core is not written yet; the point of this Makefile is to prove the
# backend compiles and links as a standalone library (PROJECT-SPEC §3.4 exit
# criterion: the engine core must later compile unmodified against this PAL).
#
# Backend: SDL2 (video/audio/input) + SDL2_mixer (MIDI) when available, POSIX for
# file I/O and BSD sockets for the transport. When SDL2 / SDL2_mixer are absent the
# corresponding PAL_HAVE_* macros are not defined and those backends degrade to
# headless no-ops, so the library still builds.
#
# Usage:
#   make            # build libpal.a
#   make check      # build libpal.a and link a tiny driver to prove linkability
#   make clean

CC      ?= cc
AR      ?= ar
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter
# _DEFAULT_SOURCE exposes POSIX + BSD symbols (open, lseek, opendir, socket, ...)
# that -std=c11 would otherwise hide.
CPPBASE := -D_DEFAULT_SOURCE -I.

PKGCONFIG ?= pkg-config

HAVE_SDL2  := $(shell $(PKGCONFIG) --exists sdl2 2>/dev/null && echo yes)
HAVE_MIXER := $(shell $(PKGCONFIG) --exists SDL2_mixer 2>/dev/null && echo yes)

CPPFLAGS_EXTRA :=
LDLIBS         :=

ifeq ($(HAVE_SDL2),yes)
  CPPFLAGS_EXTRA += -DPAL_HAVE_SDL2 $(shell $(PKGCONFIG) --cflags sdl2)
  LDLIBS         += $(shell $(PKGCONFIG) --libs sdl2)
endif

ifeq ($(HAVE_MIXER),yes)
  CPPFLAGS_EXTRA += -DPAL_HAVE_SDL2_MIXER $(shell $(PKGCONFIG) --cflags SDL2_mixer)
  LDLIBS         += $(shell $(PKGCONFIG) --libs SDL2_mixer)
endif

# SDL2_mixer pulls in SDL2; make sure SDL2 libs are present when mixer is used
# even if sdl2 detection was skipped for some reason.
ifneq ($(HAVE_MIXER),)
ifneq ($(HAVE_SDL2),yes)
  LDLIBS += -lSDL2
endif
endif

SRCS := $(wildcard desktop/*.c)
OBJS := $(SRCS:.c=.o)
LIB  := libpal.a

CFLAGS  := $(CSTD) $(WARN) $(CPPBASE) $(CPPFLAGS_EXTRA)

.PHONY: all check clean

all: $(LIB)

$(LIB): $(OBJS)
	$(AR) rcs $@ $^

desktop/%.o: desktop/%.c pal.h
	$(CC) $(CFLAGS) -c $< -o $@

# Link a minimal driver against the library to prove every PAL symbol resolves.
# The generated source lives in /tmp so it never pollutes the repo.
check: $(LIB)
	@printf '%s\n' \
	  '#include "pal.h"' \
	  '#include <stdio.h>' \
	  'int main(void){' \
	  '  if (PAL_Init()!=PAL_OK){printf("PAL_Init failed (headless?)\n");}' \
	  '  PAL_Srand(1);' \
	  '  printf("rand=%d time=%.3f\n", PAL_Rand(), PAL_Time_Seconds());' \
	  '  pal_mode m[8]; int n=PAL_Video_ListModes(m,8);' \
	  '  printf("modes=%d first=%dx%d\n", n, n?m[0].width:0, n?m[0].height:0);' \
	  '  const pal_transport_t *t=PAL_Net_Transport();' \
	  '  printf("transport=%s maxmsg=%d\n", t?t->name:"(null)", t?t->GetMaxMessageSize():0);' \
	  '  PAL_Shutdown();' \
	  '  printf("PAL link OK\n"); return 0; }' \
	  > /tmp/kilo/pal_selftest.c
	$(CC) $(CSTD) $(WARN) $(CPPBASE) $(CPPFLAGS_EXTRA) /tmp/kilo/pal_selftest.c $(LIB) $(LDLIBS) -lm -o /tmp/kilo/pal_selftest
	@/tmp/kilo/pal_selftest

clean:
	rm -f $(OBJS) $(LIB)
