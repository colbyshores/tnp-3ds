# src/engine/clactors/tests — CLACTORS render-object array unit tests
#
# Pure unit test: links clactors.c against the test only (no PAL, no resource,
# no pack). Exercises the pinned 0xb0 stride / 512-slot indexing, zero-init, the
# slot<-entity Link/Unlink back-pointer, the +0x24 model handle, and the +0x28
# render-flag accessors.
#
#   make            build the test
#   make test       build and run it
#   make clean

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

CLACTORS := ..
ENGINE   := ../..

CPPFLAGS := $(CSTD) $(WARN) -I$(CLACTORS) -I$(ENGINE)

TEST := clactors_test

.PHONY: all test clean

all: $(TEST)

$(TEST): clactors_test.c $(CLACTORS)/clactors.c $(CLACTORS)/clactors.h
	$(CC) $(CPPFLAGS) clactors_test.c $(CLACTORS)/clactors.c -o $@

test: $(TEST)
	@./$(TEST)

clean:
	rm -f $(TEST)
