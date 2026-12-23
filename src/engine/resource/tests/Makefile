# src/engine/resource/tests — RES subsystem validation harness
#
# Builds resource_selftest, which mounts a USER-SUPPLIED .VPK through the engine
# subsystem (PAL_FS_* + PAL_Mem_* only) and dumps what it loads, and then
# compares every dump byte-for-byte against `vpktool get` from tools/assets —
# the independent slice-1 oracle that was itself validated by byte-exact repack
# of both shipped archives.
#
#   make                                    build both harnesses
#   make check VPK=/path/to/TNP.VPK         run it and diff against vpktool
#   make check-multi VPK=/path/to/TNP.VPK VPK2=/path/to/MAPS.VPK
#   make clean
#
# Nothing here is bundled: the pack paths are required arguments.
#
# resource.o is compiled from ../resource.c with the same flags src/engine uses
# (-Wall -Wextra), so this target also proves the subsystem compiles standalone
# even while another lane's directory in src/engine is mid-flight.
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

ENGINE  := ../..
ASSET   := ../../../asset
PAL     := ../../../pal
VPKTOOL ?= ../../../../tools/assets/build/vpktool

PKGCONFIG ?= pkg-config
SDL2_LIBS  := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null)
MIXER_LIBS := $(shell $(PKGCONFIG) --libs SDL2_mixer 2>/dev/null)
LDLIBS     := $(SDL2_LIBS) $(MIXER_LIBS) -lm

CPPFLAGS := $(CSTD) $(WARN) -I$(ENGINE) -I$(ENGINE)/resource -I$(PAL) -I$(ASSET)

SELF := resource_selftest
MULTI := resource_multipack_test

.PHONY: all check check-multi clean

all: $(SELF) $(MULTI)

resource.o: ../resource.c ../resource.h
	$(CC) $(CPPFLAGS) -c ../resource.c -o resource.o

$(SELF): resource_selftest.c resource.o $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) resource_selftest.c resource.o \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

# Multi-pack mount: precedence over synthetic two-pack sets (built by the test
# itself, so a shared name exists to arbitrate) plus cross-pack lookups against
# the two shipped archives when both paths are supplied.
$(MULTI): resource_multipack_test.c resource.o $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) resource_multipack_test.c resource.o \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

check: $(SELF)
	@VPK="$(VPK)" VPKTOOL="$(VPKTOOL)" ./check_vs_vpktool.sh

check-multi: $(MULTI)
	./$(MULTI) $(VPK) $(VPK2)

clean:
	rm -f $(SELF) $(MULTI) resource.o
