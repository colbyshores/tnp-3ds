# src/engine/pcode/tests — PCODE opcode table + decoder validation harness
#
# Builds pcode_selftest. It proves three things (see the header comment in
# opcodes_selftest.c):
#   1. the table's order, names and operand sizes match rccobj.h — the harness
#      includes the recovered header itself, so order drift or a renamed opcode
#      fails the build or the run rather than being re-typed here;
#   2. the decoder's names / operand sizes / next-pc / branch-target convention and
#      its OOB + unknown-opcode rejections on synthetic code, including the
#      variable-length I_JTAB record chain;
#   3. optionally, a linear scan of a real `.RPC` — nothing is bundled, the path is
#      an argument.
#
#   make                       build the selftest
#   make check                 run the synthetic suite (no assets needed)
#   make rpc RPC=/path/to/SCRIPTS.RPC    also linear-scan that real object
#   make asan                  rebuild + run under ASan/UBSan
#   make clean
#
# opcodes.o is compiled from ../opcodes.c with the same flags src/engine uses
# (-Wall -Wextra -Wno-unused-parameter), so this target also proves the subsystem
# compiles standalone while the engine tree is mid-flight.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

PCODE   := ..
# The recovered compiler header the table is checked against.
RCCDIR  ?= ../../../../research/sources/rtsource/rcc-freeze

CPPFLAGS := $(CSTD) $(WARN) -I$(PCODE) -I$(RCCDIR)

SELF := pcode_selftest

.PHONY: all check rpc asan clean

all: $(SELF)

opcodes.o: $(PCODE)/opcodes.c $(PCODE)/opcodes.h
	$(CC) $(CPPFLAGS) -c $(PCODE)/opcodes.c -o opcodes.o

$(SELF): opcodes_selftest.c opcodes.o
	$(CC) $(CPPFLAGS) opcodes_selftest.c opcodes.o -o $@

check: $(SELF)
	./$(SELF)

rpc: $(SELF)
	@test -n "$(RPC)" || { echo "usage: make rpc RPC=/path/to/SCRIPTS.RPC"; exit 2; }
	./$(SELF) "$(RPC)"

asan: opcodes_selftest.c $(PCODE)/opcodes.c
	$(CC) $(CPPFLAGS) -g -fsanitize=address,undefined \
		opcodes_selftest.c $(PCODE)/opcodes.c -o $(SELF)-asan
	./$(SELF)-asan $(if $(RPC),$(RPC),)

clean:
	rm -f $(SELF) $(SELF)-asan opcodes.o
