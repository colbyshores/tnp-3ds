# Take No Prisoners — engine core (Phase 3 slice 2 skeleton)
#
# Builds tnp_engine: the engine-core skeleton linked against the slice-1 PAL
# static library (../pal/libpal.a). The binary runs a bounded number of no-op
# frames through the PAL and exits 0 (headless-safe).
#
# The engine core objects reference ONLY pal_* symbols for platform effects.
# The final link still needs SDL2 / SDL2_mixer because libpal.a's desktop
# backend wraps them (nm -u ../pal/libpal.a shows the undefined SDL_* /
# Mix_* symbols) — that is the PAL backend's dependency, not the engine's.
# Verify the boundary on the ENGINE OBJECTS, not the linked binary -- the
# binary legitimately shows SDL_* because libpal.a's backend needs them:
#   make boundary   ->  prints the undefined symbols of the engine objects and
#                       fails if any is not Engine_*/EngineAudio_*/Audio_*/Input_*/Console_*/ConsoleUI_*/Text_*/Menu_*/Clactors_*/
#                       Config_*/PAL_*/Resource_*/Zone_*/vpk_* (i.e. engine-internal
#                       entry points, never a platform symbol) or a compiler
#                       intrinsic. Audio_*/EngineAudio_* are this repo's own
#                       engine audio library/provider; platform audio is still
#                       reached only through PAL_Audio_*.
#
# Usage:
#   make            # build tnp_engine
#   make run        # build, then ./tnp_engine --frames 3
#   make clean
#
# Provenance: original.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter
CPPFLAGS := $(CSTD) $(WARN) -MMD -MP -I. -I../pal

PKGCONFIG ?= pkg-config
PAL_LIB   := ../pal/libpal.a

# Mirror src/pal/Makefile's detection: add the SDL link flags only when
# pkg-config finds them (same condition under which libpal.a was built with
# PAL_HAVE_SDL2 / PAL_HAVE_SDL2_MIXER).
SDL2_LIBS  := $(shell $(PKGCONFIG) --libs sdl2 2>/dev/null)
MIXER_LIBS := $(shell $(PKGCONFIG) --libs SDL2_mixer 2>/dev/null)
LDLIBS     := $(SDL2_LIBS) $(MIXER_LIBS) -lm

SRCS := $(filter-out tests/%,$(wildcard *.c) $(wildcard */*.c)) $(wildcard render/view/*.c render/world/*.c render/project/*.c render/munge/*.c render/sprite/*.c)
INCS := -I. -Irender -Iresource -Izone -Imap -Itex -I../asset -Irender/view -Irender/world -Irender/project -I../third_party/enet/include
OBJS := $(SRCS:.c=.o)
BIN  := tnp_engine

.PHONY: all run clean

all: $(BIN)

ASSET_LIB := $(wildcard ../asset/libasset.a)

$(BIN): $(OBJS) $(PAL_LIB) $(ASSET_LIB)
	$(CC) $(CPPFLAGS) $(INCS) $(OBJS) $(PAL_LIB) $(ASSET_LIB) $(LDLIBS) -o $@

# Everything but main(), for tests that need most of the engine: link this instead of
# listing engine sources by hand, which goes stale.
libengine.a: $(filter-out engine_main.o,$(OBJS))
	rm -f $@ && $(AR) rcs $@ $^

%.o: %.c
	$(CC) $(CPPFLAGS) $(INCS) -c $< -o $@

-include $(OBJS:.o=.d)




run: $(BIN)
	./$(BIN) --frames 3

# Engine-internal prefixes plus the C runtime the engine may use.
BOUNDARY_OK := ^(Save_|Automap_|Lower_|Bind_|Inventory_|Userdef_|primi_|memchr|strcspn|strspn|strtod|strtof|strrchr|strstr|memcmp|__[a-z]+_chk|sincosf|Engine_|EngineAudio_|Audio_|Input_|Console_|ConsoleUI_|Text_|Menu_|Clactors_|Config_|Hud_|Anim_|Object_|Entity_|Phys_|EntityPool_|PcodeVm|PcodePrim|Pcode_|Msg_|Net|enet_protocol_command_size|enet_(host|peer|packet|list|time)_|Camera_|memset|strcmp|strncmp|strlen|memcpy|memmove|strncpy|strncat|strcat|strchr|snprintf|lrintf|llrint|PAL_|Resource_|Zone_|Gpu_|GpuWalk_|GpuLight_|GpuAtlas_|GpuPack_|vpk_|Map_|Munge_|Ren_|Scene_|Tex_|Trace_|View_|World_|WorldCollide_|WorldEffects_|WorldQuery_|EnginePlayers_|EngineLevel_|EngineScript_|EngineRules_|EngineCamera_|EngineBots_|EngineNet_|EngineChat_|EngineUpdate_|EngineDemo_|Demo_|Proj_|Seq_|Sprite_|getenv|atexit|cosf|sinf|sqrtf|tanf|atan2f|fabsf|fmod|floorf|ceilf|powf|fmodf|acosf|asinf|atanf|expf|logf|__stack_chk|_GLOBAL_OFFSET)

boundary: $(OBJS)
	@echo "engine-object undefined symbols:"; \
	 nm -u $(OBJS) | awk '$$1=="U"{print $$2}' | sort -u | grep -vE '$(BOUNDARY_OK)' || true; \
	 bad=$$(nm -u $(OBJS) | awk '$$1=="U"{print $$2}' | grep -vE '$(BOUNDARY_OK)' || true); \
	 test -z "$$bad" || { echo "VIOLATION: platform symbols in engine objects: $$bad"; exit 1; }; \
	 echo "PAL boundary OK"

clean:
	rm -f $(OBJS) $(OBJS:.o=.d) $(BIN) libengine.a
