# src/engine/tex/tests — TEX subsystem validation harness
#
# Builds tex_selftest, which mounts a USER-SUPPLIED pack through the engine's
# Resource/Zone subsystems, loads every `.TEX` entry it contains with Tex_Load,
# loads the shared colour tables with Tex_Init, and checks the invariants
# formats/tex.md and textures.md pin (see the header comment in tex_selftest.c).
# Nothing is bundled: the pack path is a required argument.
#
#   make                                    build the selftest
#   make check VPK=/path/to/TC/TNP.VPK      run it over every texture in that pack
#   make clean
#
# tex.o is compiled from ../tex.c with the same flags src/engine uses
# (-Wall -Wextra -Wno-unused-parameter), so this target also proves the subsystem
# compiles standalone while the engine tree is mid-flight.
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter

TEXDIR  := ..
ENGINE  := ../..
ASSET   := ../../../asset
PAL     := ../../../pal

PKGCONFIG ?= pkg-config
SDL2_LIBS  := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null)
MIXER_LIBS := $(shell $(PKGCONFIG) --libs SDL2_mixer 2>/dev/null)
LDLIBS     := $(SDL2_LIBS) $(MIXER_LIBS) -lm

CPPFLAGS := $(CSTD) $(WARN) -I$(TEXDIR) -I$(ENGINE) -I$(ENGINE)/resource -I$(ENGINE)/zone -I$(ENGINE)/map -I$(PAL) -I$(ASSET)

SELF := tex_selftest
HOSTILE := liquid_hostile_test

.PHONY: all check clean

all: $(SELF)

tex.o: $(TEXDIR)/tex.c $(TEXDIR)/tex.h
	$(CC) $(CPPFLAGS) -c $(TEXDIR)/tex.c -o tex.o

liquid.o: $(TEXDIR)/liquid.c $(TEXDIR)/liquid.h $(TEXDIR)/tex.h
	$(CC) $(CPPFLAGS) -c $(TEXDIR)/liquid.c -o liquid.o

# The harness owns the zone the textures are built in, so it links the zone and
# resource subsystems directly rather than through src/engine's tnp_engine.
zone.o: $(ENGINE)/zone/zone.c $(ENGINE)/zone/zone.h
	$(CC) $(CPPFLAGS) -c $(ENGINE)/zone/zone.c -o zone.o

resource.o: $(ENGINE)/resource/resource.c $(ENGINE)/resource/resource.h
	$(CC) $(CPPFLAGS) -c $(ENGINE)/resource/resource.c -o resource.o

$(SELF): tex_selftest.c tex.o liquid.o zone.o resource.o $(ASSET)/libasset.a $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) tex_selftest.c tex.o liquid.o zone.o resource.o \
		$(ASSET)/libasset.a $(PAL)/libpal.a $(LDLIBS) -o $@

# Includes liquid.c, with its own pack and textures.
$(HOSTILE): liquid_hostile_test.c $(TEXDIR)/liquid.c $(TEXDIR)/liquid.h $(PAL)/libpal.a
	$(CC) $(CPPFLAGS) liquid_hostile_test.c $(PAL)/libpal.a $(LDLIBS) -o $@

check: $(SELF) $(HOSTILE)
	./$(HOSTILE)
	@test -n "$(VPK)" || { echo "usage: make check VPK=/path/to/TC/TNP.VPK"; exit 2; }
	./$(SELF) "$(VPK)" --quiet

clean:
	rm -f $(SELF) $(HOSTILE) tex.o liquid.o zone.o resource.o
