# src/engine/hud/tests — HUD / status-bar lane validation (Phase 3 C11)
#
#   make check    build and run the synthetic selftests (no game data, no PAL,
#                 no libasset)
#   make clean
#
# hud.c is platform-free (no PAL, no libc beyond <stdint.h>/<stddef.h>), but since
# the pinned text origins were recovered Hud_Draw also composes the lane's text
# half, so the binaries that call it link hud_text.c + hud_effects.c + text.c and
# the two Resource stubs in text_stubs.c. hud_player_test is the exception: the
# player-info lane does not touch the compositor, so it stays hud_player.c +
# entity.c only.
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter
CFLAGS  := $(CSTD) $(WARN) -I..

# Include paths the text/effects half needs: engine root (net/net_effects.h,
# text/text.h) plus the headers dispatch.h pulls in.
TEXTINC := -I.. -I../.. -I../../entity -I../../zone -I../../map -I../../text -I../../resource

HUDDIR  := ..
OBJS    := hud.o hud_selftest.o
BIN     := hud_selftest
PLAYER  := hud_player_test
EFFECTS := hud_effects_test
ICONS   := hud_icons_test
TEXT    := hud_text_test
FRAMES  := hud_frames_test
GLYPHS  := hud_glyphs_test
STATBAR := hud_statbar_test
PDD     := hud_pdd_test

# Sources every binary that calls Hud_Draw must link (the text composition).
TEXTLINK := $(HUDDIR)/hud_text.c $(HUDDIR)/hud_effects.c ../../text/text.c text_stubs.c

# hud_frames.c runs the pcode Translate* services and maps the SEQ state, so it
# links the pcode loader/interpreter and the SEQ reader. frames_stubs.c supplies
# the PAL + Resource stubs those need (and replaces text_stubs.c here, since it
# also provides Resource_LoadFile/Free for text.c). Real data is optional: the
# guard tier runs with no assets; the real tier reads the shipped RPC/SEQ.
PCODELINK := ../../pcode/object.c ../../pcode/vm.c ../../pcode/values.c \
             ../../pcode/opcodes.c ../../pcode/prims.c
SEQC      := ../../seq/seq.c
FRAMESINC := $(TEXTINC) -I../../pcode -I../../../pal
RPC ?= ../../../../unpacked/TNP/SCRIPTS.RPC
SEQDIR ?= ../../../../unpacked/TNP

# hud_glyphs.c is the default glyph provider: it links the real sprite lane
# (Sprite_LoadSFD/Sprite_GetFrame) over the PAL + Resource stubs in frames_stubs.c.
# The frame->glyph mapping is tested with a blob-loaded sheet (no pack needed).
SPRITEC := ../../render/sprite/sprite.c
GLYPHINC := -I.. -I../.. -I../../render -I../../render/sprite -I../../resource -I../../../pal

.PHONY: all check clean

all: $(BIN)

hud.o: $(HUDDIR)/hud.c $(HUDDIR)/hud.h
	$(CC) $(CFLAGS) -I../.. -I../../text -c $(HUDDIR)/hud.c -o hud.o

hud_selftest.o: hud_selftest.c $(HUDDIR)/hud.h $(HUDDIR)/hud_text.h $(HUDDIR)/hud_effects.h
	$(CC) $(CSTD) $(WARN) $(TEXTINC) -c hud_selftest.c -o hud_selftest.o

$(BIN): $(OBJS) $(HUDDIR)/hud_text.c $(HUDDIR)/hud_effects.c ../../text/text.c text_stubs.c
	$(CC) $(CSTD) $(WARN) $(TEXTINC) hud_selftest.c $(HUDDIR)/hud.c $(TEXTLINK) -o $@

$(PLAYER): hud_player_test.c $(HUDDIR)/hud_player.c $(HUDDIR)/hud_player.h ../../entity/entity.c
	$(CC) $(CSTD) $(WARN) -I.. -I../.. -I../../entity -I../../zone -I../../map hud_player_test.c $(HUDDIR)/hud_player.c ../../entity/entity.c -o $@

# hud_effects.c plugs into the net_effects.h provider seam (types only — the
# router/store call no net function), so it needs the engine-root include path
# plus the entity/zone/map headers dispatch.h pulls in. No net .c is linked.
$(EFFECTS): hud_effects_test.c $(HUDDIR)/hud_effects.c $(HUDDIR)/hud_effects.h
	$(CC) $(CSTD) $(WARN) -I.. -I../.. -I../../entity -I../../zone -I../../map hud_effects_test.c $(HUDDIR)/hud_effects.c -o $@

# hud_icons.c reads the NetStatState struct (net/stat.h, header only — no NetStat_*
# call) and blits through hud.c's glyph path; hud.c drags in the text composition.
$(ICONS): hud_icons_test.c $(HUDDIR)/hud_icons.c $(HUDDIR)/hud_icons.h $(HUDDIR)/hud.c $(HUDDIR)/hud.h
	$(CC) $(CSTD) $(WARN) $(TEXTINC) hud_icons_test.c $(HUDDIR)/hud_icons.c $(HUDDIR)/hud.c $(TEXTLINK) -o $@

# hud_text.c reads the hud_effects rings and draws with text.c's Text_Draw. text.c
# references Resource_LoadFile/Free (the Text_FontLoad path), stubbed in text_stubs.c.
$(TEXT): hud_text_test.c $(HUDDIR)/hud_text.c $(HUDDIR)/hud_text.h $(HUDDIR)/hud_effects.c ../../text/text.c text_stubs.c
	$(CC) $(CSTD) $(WARN) $(TEXTINC) hud_text_test.c $(HUDDIR)/hud_text.c $(HUDDIR)/hud_effects.c ../../text/text.c text_stubs.c -o $@

# hud_frames_test links hud_frames.c (pcode + SEQ) over the hud icon/draw path.
# frames_stubs.c provides PAL_Mem/PAL_Log + Resource (so text.c links without
# text_stubs.c). Guard tier needs no assets; the real tier reads $(RPC)/$(SEQDIR).
$(FRAMES): hud_frames_test.c $(HUDDIR)/hud_frames.c $(HUDDIR)/hud_frames.h \
           $(HUDDIR)/hud_icons.c $(HUDDIR)/hud.c frames_stubs.c \
           $(PCODELINK) $(SEQC)
	$(CC) $(CSTD) $(WARN) $(FRAMESINC) hud_frames_test.c $(HUDDIR)/hud_frames.c $(HUDDIR)/hud_statbar.c \
		$(HUDDIR)/hud_icons.c $(HUDDIR)/hud.c $(HUDDIR)/hud_text.c $(HUDDIR)/hud_effects.c \
		../../text/text.c frames_stubs.c $(PCODELINK) $(SEQC) -lm -o $@

# hud_glyphs_test links the default provider over the real sprite.c + the PAL/Resource
# stubs (frames_stubs.c). No pcode/SEQ needed — the mapping is blob-driven.
$(GLYPHS): hud_glyphs_test.c $(HUDDIR)/hud_glyphs.c $(HUDDIR)/hud_glyphs.h \
           $(HUDDIR)/hud_frames.h $(HUDDIR)/hud.h $(SPRITEC) frames_stubs.c glyphs_stubs.c
	$(CC) $(CSTD) $(WARN) $(GLYPHINC) -DSPRITE_CACHE_BYTES=120u hud_glyphs_test.c $(HUDDIR)/hud_glyphs.c \
		$(SPRITEC) frames_stubs.c glyphs_stubs.c -lm -o $@

# hud_statbar_test stubs the Translate* service and the art, so it needs no data.
$(STATBAR): hud_statbar_test.c $(HUDDIR)/hud_statbar.c $(HUDDIR)/hud_statbar.h \
            $(HUDDIR)/hud_icons.c $(HUDDIR)/hud.c
	$(CC) $(CSTD) $(WARN) $(TEXTINC) -I../../render -I../../../pal hud_statbar_test.c $(HUDDIR)/hud_statbar.c \
		$(HUDDIR)/hud_icons.c $(HUDDIR)/hud.c $(TEXTLINK) -o $@

# hud_pdd_test stubs the art, the text files and the Translate* services.
$(PDD): hud_pdd_test.c $(HUDDIR)/hud_pdd.c $(HUDDIR)/hud_pdd.h ../../world/world_players.c
	$(CC) $(CSTD) $(WARN) $(TEXTINC) -I../../../pal hud_pdd_test.c $(HUDDIR)/hud_pdd.c \
		../../world/world_players.c -lm -o $@

check: $(BIN) $(PLAYER) $(EFFECTS) $(ICONS) $(TEXT) $(FRAMES) $(GLYPHS) $(STATBAR) $(PDD)
	./$(BIN)
	@./$(PDD)
	@echo
	@./$(STATBAR)
	@echo
	@./$(PLAYER)
	@echo
	@./$(EFFECTS)
	@echo
	@./$(ICONS)
	@echo
	@./$(TEXT)
	@echo
	@./$(FRAMES)
	@echo
	@./$(GLYPHS)
	@if [ -f "$(RPC)" ] && [ -f "$(SEQDIR)/ANIMS.SEQ" ]; then echo; ./$(FRAMES) "$(RPC)" "$(SEQDIR)"; \
	else echo; echo "hud_frames real tier skipped (no SCRIPTS.RPC/ANIMS.SEQ at $(RPC))"; fi

clean:
	rm -f $(OBJS) $(BIN) $(PLAYER) $(EFFECTS) $(ICONS) $(TEXT) $(FRAMES) $(GLYPHS) $(STATBAR) $(PDD)
