# tools/assets — VPK reader/writer + format validators (portable C11).
#
#   make            build vpktool and test_core
#   make test       run the asset-less unit tests
#   make asan       the unit tests again under address + undefined sanitizers
#   make author     new content end to end: tools -> pack -> the engine's readers
#   make verify PACK=/path/to/x.vpk         decode and re-encode a real pack
#   make demo DEMO1=/dir     compile DEMO1.RA1 and compare with DEMO1.VBM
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

# The authoring tools (assettool) and what checks them.
ASRC  := $(addprefix src/,common.c image.c mipgen.c sprclip.c seqman.c mid2strm.c tri.c level.c \
            bsp.c facify.c)
AHDR  := $(ASRC:.c=.h) src/geom.h
ATOOL := $(BUILD)/assettool
AUNIT := $(BUILD)/test_author
ENGCK := $(BUILD)/engine_check
SAN   := -fsanitize=address,undefined -fno-sanitize-recover=undefined

# The container + sentinel-RLE codec is NOT duplicated here: it is libasset,
# built from src/asset and linked in (src/vpk.h includes src/asset/vpk.h).
ASSET_INC := -I../../src
ASSET_LIB := ../../src/asset/libasset.a

# Default local test input. Never committed: research/bin/ is gitignored and
# every asset path is a CLI argument, so the tool is asset-less by construction.
ASSETS ?= ../../research/bin/tnp_z_extract

.PHONY: all clean test asan author verify demo assets help

all: $(TOOL) $(UNIT) $(ATOOL) $(AUNIT) $(ENGCK)

$(BUILD):
	@mkdir -p $(BUILD)

$(ASSET_LIB): ../../src/asset/vpk.c ../../src/asset/vpk.h
	@$(MAKE) -s -C ../../src/asset

$(TOOL): src/vpktool.c $(SRC) $(HDR) $(ASSET_LIB) | $(BUILD)
	$(CC) $(CFLAGS) $(ASSET_INC) -o $@ src/vpktool.c $(SRC) $(ASSET_LIB) $(LDFLAGS)

$(UNIT): tests/test_core.c $(SRC) $(HDR) $(ASSET_LIB) | $(BUILD)
	$(CC) $(CFLAGS) $(ASSET_INC) -o $@ tests/test_core.c $(SRC) $(ASSET_LIB) $(LDFLAGS)

$(ATOOL): src/assettool.c $(ASRC) $(AHDR) $(SRC) $(HDR) $(ASSET_LIB) | $(BUILD)
	$(CC) $(CFLAGS) $(ASSET_INC) -o $@ src/assettool.c $(ASRC) $(SRC) $(ASSET_LIB) $(LDFLAGS) -lm

$(AUNIT): tests/test_author.c $(ASRC) $(AHDR) src/formats.c $(HDR) | $(BUILD)
	$(CC) $(CFLAGS) $(ASSET_INC) -o $@ tests/test_author.c $(ASRC) src/formats.c $(LDFLAGS) -lm

$(BUILD)/test_author_asan: tests/test_author.c $(ASRC) $(AHDR) src/formats.c $(HDR) | $(BUILD)
	$(CC) $(CFLAGS) $(SAN) $(ASSET_INC) -o $@ tests/test_author.c $(ASRC) src/formats.c -lm

# The engine's own readers over stdio; unused renderer code is dropped at link.
ENG    := ../../src/engine
ENGSRC := $(addprefix $(ENG)/,map/map.c tex/tex.c seq/seq.c zone/zone.c \
            resource/resource.c render/sprite/sprite.c) ../../src/pal/common/mds_synth.c
ENGINC := $(ASSET_INC) -I$(ENG) -I$(ENG)/map -I$(ENG)/tex -I$(ENG)/resource \
            -I$(ENG)/zone -I../../src/pal -I../../src/asset

$(ENGCK): tests/engine_check.c src/vpk.c src/vpk.h $(ENGSRC) $(ASSET_LIB) | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L \
	    -ffunction-sections -fdata-sections $(ENGINC) -o $@ tests/engine_check.c src/vpk.c \
	    $(ENGSRC) $(ASSET_LIB) -Wl,--gc-sections -lm

test: $(UNIT) $(AUNIT)
	@$(UNIT)
	@$(AUNIT)

asan: $(BUILD)/test_author_asan
	@$(BUILD)/test_author_asan

author: $(TOOL) $(ATOOL) $(AUNIT) $(ENGCK)
	@tests/run_author_tests.sh

verify: $(ATOOL) $(ENGCK)
	@$(ATOOL) verify $(PACK)
	@$(ENGCK) $(PACK) | grep -v '^  ok'

demo: $(ATOOL)
	@$(ATOOL) level -l 384 -i $(DEMO1)/DEMO1.RA1 $(BUILD)/demo1.vbm
	@python3 tests/compare_levels.py $(BUILD)/demo1.vbm $(DEMO1)/DEMO1.VBM

assets: $(TOOL)
	@ASSETS=$(ASSETS) tests/run_asset_tests.sh

clean:
	@rm -rf $(BUILD)

help:
	@echo "targets: all test asan author verify demo assets clean"
	@echo "ASSETS=$(ASSETS)"
