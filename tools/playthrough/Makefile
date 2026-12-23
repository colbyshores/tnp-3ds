# playbot: the engine plus the bot. The engine's main() steps aside for the bot's.
# Provenance: original.
#   make ENGINE=/path/to/src/engine        (default: this tree's)
ENGINE  ?= ../../src/engine
CC      ?= cc
CFLAGS  ?= -O2 -g
CPPFLAGS = -std=c11 -Wall -Wextra -Wno-unused-parameter -I$(ENGINE) -I$(ENGINE)/../pal \
           $(addprefix -I$(ENGINE)/,render resource zone map tex ../asset render/view render/world render/project)
LDLIBS   = $(shell pkg-config --libs sdl2 2>/dev/null) $(shell pkg-config --libs SDL2_mixer 2>/dev/null) -lm

playbot: bot.c nav.c nav.h $(ENGINE)/libengine.a
	$(CC) $(CPPFLAGS) $(CFLAGS) -Dmain=engine_main_unused -c $(ENGINE)/engine_main.c -o engine_main.bot.o
	$(CC) $(CPPFLAGS) $(CFLAGS) bot.c nav.c engine_main.bot.o $(ENGINE)/libengine.a \
	      $(ENGINE)/../pal/libpal.a $(wildcard $(ENGINE)/../asset/libasset.a) $(LDLIBS) -o $@

clean:
	rm -f playbot engine_main.bot.o
.PHONY: clean
