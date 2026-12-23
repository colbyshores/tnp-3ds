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
BIN := menu_selftest
.PHONY: all test clean
all: $(BIN)
$(BIN): menu_selftest.c ../menu.c ../menu.h $(ENGINE)/text/text.c $(RES)/resource.c
	$(CC) $(CPPFLAGS) menu_selftest.c ../menu.c $(ENGINE)/text/text.c $(RES)/resource.c \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@
test: $(BIN)
	@./$(BIN)
clean:
	rm -f $(BIN)
