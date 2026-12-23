# Provenance: original.
CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter
ENGINE  := ../..
CPPFLAGS := $(CSTD) $(WARN) -I$(ENGINE)

BIN := console_selftest

.PHONY: all test clean
all: $(BIN)

$(BIN): console_selftest.c ../console.c ../console.h
	$(CC) $(CPPFLAGS) console_selftest.c ../console.c -o $@

test: $(BIN)
	@./$(BIN)

clean:
	rm -f $(BIN)
