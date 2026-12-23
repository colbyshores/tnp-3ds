# src/asset — libasset.a: shared VPK container + sentinel-RLE codec
#
# Phase 3 slice 3. This library is the single codec/container implementation
# used by both the engine's RES subsystem (src/engine/resource/) and the host
# tool (tools/assets/). It is deliberately standalone:
#
#   * no src/pal dependency (the PAL is the engine's platform seam, not this
#     library's — see src/asset/vpk.h "LAYERING"),
#   * no stdio and no file I/O in the core (vpk.c/vpk.h),
#   * no allocation: parse functions return views into caller-owned buffers.
#
# Usage:
#   make            # build libasset.a
#   make test       # build and run the asset-less unit tests
#   make check-core # mechanical proof of "no stdio / no file I/O in the core"
#   make clean
#
# Provenance: original.

CC      ?= cc
AR      ?= ar
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wpedantic -Wshadow

SRCS := vpk.c
OBJS := $(SRCS:.c=.o)
LIB  := libasset.a

CFLAGS := $(CSTD) $(WARN) -I.

.PHONY: all test check-core clean

all: $(LIB)

$(LIB): $(OBJS)
	$(AR) rcs $@ $^

%.o: %.c vpk.h
	$(CC) $(CFLAGS) -c $< -o $@

# Asset-less unit tests: synthetic archives built in memory, no game content.
tests/test_asset: tests/test_asset.c $(LIB) vpk.h
	$(CC) $(CFLAGS) tests/test_asset.c $(LIB) -o $@

test: tests/test_asset
	@./tests/test_asset

# The core must stay I/O-agnostic. Two independent checks:
#   1. the source never names <stdio.h>, fopen, malloc or the POSIX file calls;
#   2. the linked object's undefined symbols are only <string.h> helpers.
check-core: $(LIB)
	@if grep -nE '#include[[:space:]]*<(stdio|unistd|fcntl|io|sys/)[.a-z]*>|(^|[^[:alnum:]_])(fopen|fread|fwrite|fseek|ftell|malloc|calloc|realloc|free|open|close|read|write|lseek)[[:space:]]*\(' vpk.c vpk.h; then \
		echo "VIOLATION: file I/O or allocation in the libasset core"; exit 1; \
	 fi
	@echo "libasset core undefined symbols:"; \
	nm -u $(OBJS) | awk '$$1=="U"{print $$2}' | sort -u | tee /dev/stderr \
		| grep -vE '^(memset|memcpy|memmove|memcmp|strlen|strrchr|__stack_chk|_GLOBAL_OFFSET)' \
		&& { echo "VIOLATION: libasset core references non-<string.h> symbols"; exit 1; } || \
		echo "core is I/O-agnostic: OK"

clean:
	rm -f $(OBJS) $(LIB) tests/test_asset
