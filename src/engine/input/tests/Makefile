# Provenance: original.
CC       ?= cc
PKGCONFIG ?= pkg-config
CSTD     := -std=c11
WARN     := -Wall -Wextra -Wno-unused-parameter
ENGINE   := ../..
PAL      := ../../../pal
ASSET    := ../../../asset
RES      := $(ENGINE)/resource
# menu/ + text/ + resource/ are linked for the menu-adjust seam section, which
# drives Menu_Adjust from the input edges exactly as engine_frame.c does.
CPPFLAGS := $(CSTD) $(WARN) -I.. -I$(ENGINE) -I$(ENGINE)/map -I$(ENGINE)/zone \
            -I$(ENGINE)/render -I$(ENGINE)/tex -I$(RES) -I$(PAL) -I$(ASSET)
LDLIBS   := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null) -lm

BIN := input_selftest

.PHONY: all test clean
all: $(BIN)

$(BIN): input_selftest.c ../input.c ../bind.c $(ENGINE)/entity/entity.c \
        $(ENGINE)/menu/menu.c $(ENGINE)/text/text.c $(RES)/resource.c \
        $(PAL)/libpal.a $(ASSET)/libasset.a
	$(CC) $(CPPFLAGS) input_selftest.c ../input.c ../bind.c $(ENGINE)/entity/entity.c \
		$(ENGINE)/menu/menu.c $(ENGINE)/text/text.c $(RES)/resource.c \
		$(PAL)/libpal.a $(ASSET)/libasset.a $(LDLIBS) -o $@

test: $(BIN)
	@./$(BIN)

clean:
	rm -f $(BIN)
