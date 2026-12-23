# src/engine/trace/tests — `.tnptrace` writer validation harness
#
# Builds trace_writer_test, which drives the writer core (PAL_FS_* + PAL_Mem_*
# only) and writes .tnptrace files under /tmp/kilo. The proof is external: the
# Python parity reader (tools/parity) must parse the C output byte-for-byte.
#
#   make            build the test
#   make run        build and write the traces to /tmp/kilo
#   make clean
#
# trace_writer.o is compiled from ../trace_writer.c with the same flags the
# engine uses (-Wall -Wextra), so this also proves the writer core compiles
# standalone.
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

TRACE   := ..
PAL     := ../../../pal

PKGCONFIG ?= pkg-config
SDL2_LIBS  := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null)
MIXER_LIBS := $(shell $(PKGCONFIG) --libs SDL2_mixer 2>/dev/null)
LDLIBS     := $(SDL2_LIBS) $(MIXER_LIBS) -lm

CPPFLAGS := $(CSTD) $(WARN) -I$(TRACE) -I$(PAL)

SELF := trace_writer_test

.PHONY: all run clean

all: $(SELF)

trace_writer.o: $(TRACE)/trace_writer.c $(TRACE)/trace.h
	$(CC) $(CPPFLAGS) -c $(TRACE)/trace_writer.c -o trace_writer.o

$(SELF): trace_writer_test.c trace_writer.o $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) trace_writer_test.c trace_writer.o $(PAL)/libpal.a $(LDLIBS) -o $@

run: $(SELF)
	@mkdir -p /tmp/kilo
	./$(SELF)

clean:
	rm -f $(SELF) trace_writer.o
