# src/engine/camera/tests — follow-camera POSITION state machine unit tests
#
# Pure unit test: links camera.c against the test only (no PAL, no engine, no
# pack). Exercises the pinned height presets {384,256,128}, the floor clamp
# (player.z + height + 128), the Z spring (rate 5, slew {1200,2400}, dt-scaled
# snap-on-reach), the XY spring (rate 7.5, snap when d < 2*radius), the Z
# sentinel, dt==0, and the "desired XY = target XY" no-behind-offset headline.
#
#   make            build the test
#   make test       build and run it
#   make check      alias for test
#   make clean
#
# camera.c depends only on <math.h>; the test adds <stdio.h>. -lm supplies the
# math symbols (sqrtf/atan2f/cosf/sinf).

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

CAMDIR  := ..
ENGINE  := ../..

CPPFLAGS := $(CSTD) $(WARN) -I$(CAMDIR) -I$(ENGINE)
LDLIBS   := -lm

TEST := camera_test

.PHONY: all test check clean

all: $(TEST)

$(TEST): camera_test.c $(CAMDIR)/camera.c $(CAMDIR)/camera.h
	$(CC) $(CPPFLAGS) camera_test.c $(CAMDIR)/camera.c $(LDLIBS) -o $@

test: $(TEST)
	@./$(TEST)

check: test

clean:
	rm -f $(TEST)
