# Provenance: original.
CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter
ENGINE  := ../..
RES     := ../../resource
PAL     := ../../../pal
ASSET   := ../../../asset
CPPFLAGS := $(CSTD) $(WARN) -I$(ENGINE) -I$(RES) -I$(PAL) -I$(ASSET)
LDLIBS  := $(shell pkg-config --libs sdl2 2>/dev/null) -lm
BIN := text_selftest
VPK ?= ../../../../TC/TNP.VPK
.PHONY: all test clean
all: $(BIN)
$(BIN): text_selftest.c ../text.c ../text.h $(RES)/resource.c
	$(CC) $(CPPFLAGS) text_selftest.c ../text.c $(RES)/resource.c \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@
test: $(BIN)
	@./$(BIN) "$(VPK)"
clean:
	rm -f $(BIN)
