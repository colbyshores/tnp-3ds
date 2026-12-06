# src/engine/hud/tests — HUD / status-bar lane validation (Phase 3 C11)
#
#   make check    build and run the synthetic selftest (no game data, no PAL,
#                 no libasset — the HUD lane is fully self-contained)
#   make clean
#
# hud.c includes only <stdint.h>/<stddef.h>, so the test links hud.o +
# hud_selftest.o and nothing else. That is the point of the lane: it composes an
# INDEX8 status bar from a caller-owned buffer and a caller-supplied glyph blob,
# with no engine or platform dependency to stub out.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter
CFLAGS  := $(CSTD) $(WARN) -I..

HUDDIR  := ..
OBJS    := hud.o hud_selftest.o
BIN     := hud_selftest
PLAYER  := hud_player_test
EFFECTS := hud_effects_test
ICONS   := hud_icons_test
TEXT    := hud_text_test

.PHONY: all check clean

all: $(BIN)

hud.o: $(HUDDIR)/hud.c $(HUDDIR)/hud.h
	$(CC) $(CFLAGS) -c $(HUDDIR)/hud.c -o hud.o

hud_selftest.o: hud_selftest.c $(HUDDIR)/hud.h
	$(CC) $(CFLAGS) -c hud_selftest.c -o hud_selftest.o

$(BIN): $(OBJS)
	$(CC) $(CFLAGS) $(OBJS) -o $(BIN)

$(PLAYER): hud_player_test.c $(HUDDIR)/hud_player.c $(HUDDIR)/hud_player.h ../../entity/entity.c
	$(CC) $(CSTD) $(WARN) -I.. -I../.. -I../../entity -I../../zone -I../../map hud_player_test.c $(HUDDIR)/hud_player.c ../../entity/entity.c -o $@

# hud_effects.c plugs into the net_effects.h provider seam (types only — the
# router/store call no net function), so it needs the engine-root include path
# plus the entity/zone/map headers dispatch.h pulls in. No net .c is linked.
$(EFFECTS): hud_effects_test.c $(HUDDIR)/hud_effects.c $(HUDDIR)/hud_effects.h
	$(CC) $(CSTD) $(WARN) -I.. -I../.. -I../../entity -I../../zone -I../../map hud_effects_test.c $(HUDDIR)/hud_effects.c -o $@

# hud_icons.c reads the NetStatState struct (net/stat.h, header only — no NetStat_*
# call) and blits through hud.c's glyph path, so it links hud_icons.c + hud.c only.
$(ICONS): hud_icons_test.c $(HUDDIR)/hud_icons.c $(HUDDIR)/hud_icons.h $(HUDDIR)/hud.c $(HUDDIR)/hud.h
	$(CC) $(CSTD) $(WARN) -I.. -I../.. hud_icons_test.c $(HUDDIR)/hud_icons.c $(HUDDIR)/hud.c -o $@

# hud_text.c reads the hud_effects rings and draws with text.c's Text_Draw. text.c
# references Resource_LoadFile/Free (the Text_FontLoad path), stubbed in the test.
$(TEXT): hud_text_test.c $(HUDDIR)/hud_text.c $(HUDDIR)/hud_text.h $(HUDDIR)/hud_effects.c ../../text/text.c
	$(CC) $(CSTD) $(WARN) -I.. -I../.. -I../../entity -I../../zone -I../../map -I../../text -I../../resource hud_text_test.c $(HUDDIR)/hud_text.c $(HUDDIR)/hud_effects.c ../../text/text.c -o $@

check: $(BIN) $(PLAYER) $(EFFECTS) $(ICONS) $(TEXT)
	./$(BIN)
	@echo
	@./$(PLAYER)
	@echo
	@./$(EFFECTS)
	@echo
	@./$(ICONS)
	@echo
	@./$(TEXT)

clean:
	rm -f $(OBJS) $(BIN) $(PLAYER) $(EFFECTS) $(ICONS) $(TEXT)
