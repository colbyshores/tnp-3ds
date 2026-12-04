# src/engine/audio/tests — audio mixer + sound loading validation harness
#
# Two drivers:
#   audio_fake_test  links audio.c against a hand-written fake PAL (no libpal.a)
#                    so it can capture every PAL_Audio_* call and drive
#                    PAL_Audio_IsPlaying to test voice reaping headless. Runs
#                    with no assets.
#   audio_vpk_test   links audio.c + the real resource layer + the real PAL and
#                    loads a real .WAV from a user-supplied .VPK. Skips (exit 0)
#                    when no pack is supplied.
#
#   make                       build both
#   make test                  run the fake test (always) + the VPK test if VPK=
#   make test VPK=/path/TNP.VPK
#   make clean
#
# Nothing is bundled: the pack path is a required argument for the VPK driver.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

AUDIO   := ..
RESOURCE := ../../resource
PAL     := ../../../pal
ASSET   := ../../../asset

PKGCONFIG ?= pkg-config
SDL2_LIBS  := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null)
MIXER_LIBS := $(shell $(PKGCONFIG) --libs SDL2_mixer 2>/dev/null)
LDLIBS     := $(SDL2_LIBS) $(MIXER_LIBS) -lm

CPPFLAGS := $(CSTD) $(WARN) -I$(AUDIO) -I$(RESOURCE) -I$(PAL) -I$(ASSET)

FAKE := audio_fake_test
VPKT := audio_vpk_test

.PHONY: all test clean

all: $(FAKE) $(VPKT)

# Fake-PAL driver: audio.c + the test's own PAL/Resource stubs. No libpal.a.
$(FAKE): audio_fake_test.c $(AUDIO)/audio.c $(AUDIO)/audio.h
	$(CC) $(CPPFLAGS) audio_fake_test.c $(AUDIO)/audio.c -lm -o $@

# Real driver: audio.c + resource.c + libasset.a + libpal.a (SDL backend).
$(VPKT): audio_vpk_test.c $(AUDIO)/audio.c $(RESOURCE)/resource.c \
         $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) audio_vpk_test.c $(AUDIO)/audio.c $(RESOURCE)/resource.c \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

test: $(FAKE) $(VPKT)
	@./$(FAKE)
	@echo
	@VPK="$(VPK)" ./$(VPKT)

clean:
	rm -f $(FAKE) $(VPKT)
