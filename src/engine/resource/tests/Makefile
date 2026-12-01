# src/engine/resource/tests — RES subsystem validation harness
#
# Builds resource_selftest, which mounts a USER-SUPPLIED .VPK through the engine
# subsystem (PAL_FS_* + PAL_Mem_* only) and dumps what it loads, and then
# compares every dump byte-for-byte against `vpktool get` from tools/assets —
# the independent slice-1 oracle that was itself validated by byte-exact repack
# of both shipped archives.
#
#   make                                    build the selftest
#   make check VPK=/path/to/TNP.VPK         run it and diff against vpktool
#   make clean
#
# Nothing here is bundled: the pack path is a required argument.
#
# resource.o is compiled from ../resource.c with the same flags src/engine uses
# (-Wall -Wextra), so this target also proves the subsystem compiles standalone
# even while another lane's directory in src/engine is mid-flight.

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

.PHONY: all check clean

all: $(SELF)

resource.o: ../resource.c ../resource.h
	$(CC) $(CPPFLAGS) -c ../resource.c -o resource.o

$(SELF): resource_selftest.c resource.o $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) resource_selftest.c resource.o \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

check: $(SELF)
	@VPK="$(VPK)" VPKTOOL="$(VPKTOOL)" ./check_vs_vpktool.sh

clean:
	rm -f $(SELF) resource.o
