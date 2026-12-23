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
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

CLACTORS := ..
ENGINE   := ../..

CPPFLAGS := $(CSTD) $(WARN) -I$(CLACTORS) -I$(ENGINE)

TEST := clactors_test clactors_entity_test

.PHONY: all test clean

all: $(TEST)

clactors_test: clactors_test.c $(CLACTORS)/clactors.c $(CLACTORS)/clactors.h
	$(CC) $(CPPFLAGS) clactors_test.c $(CLACTORS)/clactors.c -o $@
clactors_entity_test: clactors_entity_test.c $(CLACTORS)/clactors_entity.c $(CLACTORS)/clactors.c $(ENGINE)/entity/entity.c
	$(CC) $(CPPFLAGS) -I$(ENGINE)/zone -I$(ENGINE)/map clactors_entity_test.c $(CLACTORS)/clactors_entity.c $(CLACTORS)/clactors.c $(ENGINE)/entity/entity.c -o $@

test: $(TEST)
	@./clactors_test
	@echo
	@./clactors_entity_test

clean:
	rm -f clactors_test clactors_entity_test
