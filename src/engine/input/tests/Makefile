CC       ?= cc
PKGCONFIG ?= pkg-config
CSTD     := -std=c11
WARN     := -Wall -Wextra -Wno-unused-parameter
ENGINE   := ../..
PAL      := ../../../pal
ASSET    := ../../../asset
CPPFLAGS := $(CSTD) $(WARN) -I.. -I$(ENGINE) -I$(ENGINE)/map -I$(ENGINE)/zone \
            -I$(ENGINE)/render -I$(ENGINE)/tex -I$(PAL) -I$(ASSET)
LDLIBS   := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null) -lm

BIN := input_selftest

.PHONY: all test clean
all: $(BIN)

$(BIN): input_selftest.c ../input.c $(ENGINE)/entity/entity.c \
        $(PAL)/libpal.a $(ASSET)/libasset.a
	$(CC) $(CPPFLAGS) input_selftest.c ../input.c $(ENGINE)/entity/entity.c \
		$(PAL)/libpal.a $(ASSET)/libasset.a $(LDLIBS) -o $@

test: $(BIN)
	@./$(BIN)

clean:
	rm -f $(BIN)
