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
#
# Provenance: original.

CC      ?= cc
AR      ?= ar
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter
# _DEFAULT_SOURCE exposes POSIX + BSD symbols (open, lseek, opendir, socket, ...)
# that -std=c11 would otherwise hide.
CPPBASE := -D_DEFAULT_SOURCE -I. -I../third_party/enet/include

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

SRCS := $(wildcard desktop/*.c) $(wildcard common/*.c)
# ENet, unmodified: with what this system has, and without our warnings.
ENET := $(wildcard ../third_party/enet/*.c)
MOBI := ../third_party/mobiclip/mobiclip.o
OBJS := $(SRCS:.c=.o) $(ENET:.c=.o) $(MOBI)
LIB  := libpal.a

CFLAGS  := $(CSTD) $(WARN) $(CPPBASE) $(CPPFLAGS_EXTRA)

.PHONY: all check clean

all: $(LIB)

$(LIB): $(OBJS)
	$(AR) rcs $@ $^

HEADERS := $(wildcard common/*.h desktop/*.h)
common/%.o: common/%.c pal.h $(HEADERS)
	$(CC) $(CFLAGS) -O2 -c $< -o $@

../third_party/enet/%.o: ../third_party/enet/%.c $(wildcard ../third_party/enet/include/enet/*.h)
	$(CC) -std=gnu11 -w -O2 -DHAS_POLL -DHAS_SOCKLEN_T -DHAS_FCNTL -DHAS_MSGHDR_FLAGS -I../third_party/enet/include -c $< -o $@

../third_party/mobiclip/%.o: ../third_party/mobiclip/%.c $(wildcard ../third_party/mobiclip/*.h)
	$(CC) -std=c11 $(WARN) -O2 -c $< -o $@

desktop/%.o: desktop/%.c pal.h $(HEADERS)
	$(CC) $(CFLAGS) -c $< -o $@

# Link a minimal driver against the library to prove every PAL symbol resolves.
# The generated source lives in /tmp so it never pollutes the repo.
check: $(LIB) tests/selftest tests/logbuf_selftest tests/pace_selftest tests/texels_selftest tests/padkeys_selftest tests/n3ds_files_selftest \
       tests/jobs_selftest tests/jobs_selftest_two tests/sound_selftest
	@./tests/sound_selftest
	@./tests/jobs_selftest
	@./tests/jobs_selftest_two
	@./tests/logbuf_selftest
	@./tests/pace_selftest
	@./tests/texels_selftest
	@./tests/padkeys_selftest
	@./tests/n3ds_files_selftest
	@./tests/selftest

tests/logbuf_selftest: tests/logbuf_selftest.c n3ds/logbuf.h
	$(CC) $(CSTD) $(WARN) $< -o $@

tests/pace_selftest: tests/pace_selftest.c n3ds/pace.h
	$(CC) $(CSTD) $(WARN) $< -o $@

tests/texels_selftest: tests/texels_selftest.c n3ds/texels.h
	$(CC) $(CSTD) $(WARN) $< -o $@

tests/padkeys_selftest: tests/padkeys_selftest.c n3ds/padkeys.h pal.h
	$(CC) $(CSTD) $(WARN) -I. $< -o $@

tests/n3ds_files_selftest: tests/n3ds_files_selftest.c n3ds/pal_n3ds.c pal.h
	sed -n '/---- files ---/,/---- absent hardware/p' n3ds/pal_n3ds.c | sed '$$d' > tests/n3ds_files.inc
	$(CC) $(CSTD) $(WARN) -I. -Itests $< -o $@

tests/jobs_selftest: tests/jobs_selftest.c common/jobs.c common/jobs.h pal.h
	$(CC) $(CSTD) $(WARN) $(CPPBASE) -O2 $< common/jobs.c -o $@

tests/jobs_selftest_two: tests/jobs_selftest.c common/jobs.c common/jobs.h pal.h
	$(CC) $(CSTD) $(WARN) $(CPPBASE) -O2 -DPAL_JOBS_PTHREAD -DJOBS_PAUSE=jobs_pause $< common/jobs.c -lpthread -o $@

tests/sound_selftest: tests/sound_selftest.c desktop/pal_audio.c common/sfxmix.h common/dspfile.h pal.h
	$(CC) $(CSTD) $(WARN) $(CPPBASE) $(CPPFLAGS_EXTRA) -O2 $< $(LDLIBS) -lm -o $@

tests/selftest: tests/selftest.c $(LIB) pal.h
	$(CC) $(CSTD) $(WARN) $(CPPBASE) $(CPPFLAGS_EXTRA) $< $(LIB) $(LDLIBS) -lm -o $@

clean:
	rm -f $(OBJS) $(LIB) tests/selftest tests/logbuf_selftest tests/pace_selftest tests/texels_selftest tests/padkeys_selftest \
	      tests/n3ds_files_selftest tests/n3ds_files.inc tests/jobs_selftest tests/jobs_selftest_two tests/sound_selftest
