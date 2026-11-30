# tools/assets — VPK reader/writer + format validators (portable C11).
#
#   make            build vpktool and test_core
#   make test       run the asset-less unit tests
#   make assets ASSETS=/path/to/asset/dir   run against user-supplied assets
#   make clean

CC      ?= gcc
CFLAGS  ?= -std=c11 -O2 -g -Wall -Wextra -Wpedantic -Wshadow \
           -D_POSIX_C_SOURCE=200809L
LDFLAGS ?=

BUILD := build
SRC   := src/vpk.c src/formats.c
HDR   := src/vpk.h src/formats.h
TOOL  := $(BUILD)/vpktool
UNIT  := $(BUILD)/test_core

# Default local test input. Never committed: research/bin/ is gitignored and
# every asset path is a CLI argument, so the tool is asset-less by construction.
ASSETS ?= ../../research/bin/tnp_z_extract

.PHONY: all clean test assets help

all: $(TOOL) $(UNIT)

$(BUILD):
	@mkdir -p $(BUILD)

$(TOOL): src/vpktool.c $(SRC) $(HDR) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ src/vpktool.c $(SRC) $(LDFLAGS)

$(UNIT): tests/test_core.c $(SRC) $(HDR) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ tests/test_core.c $(SRC) $(LDFLAGS)

test: $(UNIT)
	@$(UNIT)

assets: $(TOOL)
	@ASSETS=$(ASSETS) tests/run_asset_tests.sh

clean:
	@rm -rf $(BUILD)

help:
	@echo "targets: all test assets clean"
	@echo "ASSETS=$(ASSETS)"
