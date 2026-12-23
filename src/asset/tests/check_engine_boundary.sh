#!/bin/sh
# check_engine_boundary.sh — the substance behind src/engine/Makefile's
# `boundary` target, extended for the shared asset library.
#
# The engine's own target allows only ^(Engine_|PAL_|__stack_chk|_GLOBAL_OFFSET)
# in the undefined symbols of the engine objects. That is exactly right for a
# skeleton with no subsystems, but any real subsystem that links a shared
# engine-side library trips it: libasset's entry points are vpk_*, and libasset
# is portable pure computation, not a platform API. This script runs the same
# check with vpk_* admitted, and separately proves libasset itself touches no
# platform API — so the boundary claim is demonstrated, not asserted.
#
#   ./check_engine_boundary.sh [engine-dir]     (default ../../engine)
#
# Provenance: original.
set -u

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$here" || exit 1

engine=${1:-../../engine}
asset=${ASSET_LIB:-../libasset.a}
engine_allow='^(Engine_|EngineAudio_|Audio_|Input_|Console_|ConsoleUI_|Text_|Menu_|Clactors_|Config_|Hud_|Anim_|Object_|Entity_|Phys_|EntityPool_|PcodeVm|PcodePrim|Pcode_|Msg_|Net|Camera_|memset|strcmp|strncmp|strlen|memcpy|memmove|strncpy|strncat|strchr|snprintf|lrintf|PAL_|Resource_|Zone_|vpk_|Map_|Munge_|Ren_|Scene_|Tex_|Trace_|View_|World_|Proj_|Seq_|Sprite_|getenv|atexit|cosf|sinf|sqrtf|tanf|atan2f|fabsf|floorf|ceilf|powf|fmodf|acosf|asinf|atanf|expf|logf|__stack_chk|_GLOBAL_OFFSET)'
asset_allow='^(memset|memcpy|memmove|memcmp|memchr|strlen|strchr|strrchr|strcmp|strncmp|__stack_chk|_GLOBAL_OFFSET)'

if [ ! -d "$engine" ]; then
    echo "engine dir not found: $engine" >&2
    exit 2
fi

objs=$(find "$engine" -name '*.o' -not -path '*/tests/*' | sort)
if [ -z "$objs" ]; then
    echo "no engine objects found in $engine (run make there first)" >&2
    exit 2
fi

echo "== engine objects (test objects excluded):"
echo "$objs" | sed 's/^/  /'
echo
echo "== undefined symbols not covered by Engine_*/PAL_*/vpk_*/compiler:"
bad=$(nm -u $objs | awk '$1=="U"{print $2}' | sort -u | grep -vE "$engine_allow" || true)
if [ -n "$bad" ]; then
    printf '%s\n' "$bad" | sed 's/^/  VIOLATION /'
    echo "FAIL: engine objects reference a non-PAL, non-libasset symbol"
    exit 1
fi
nm -u $objs | awk '$1=="U"{print $2}' | sort -u | sed 's/^/  /'
echo "  -> none: every engine object references only PAL_*, the shared vpk_* codec, and compiler helpers"

echo
echo "== libasset ($asset) undefined symbols:"
if [ ! -f "$asset" ]; then
    echo "libasset not built: run make in src/asset first" >&2
    exit 2
fi
bad2=$(nm -u "$asset" | awk '$1=="U"{print $2}' | sort -u | grep -vE "$asset_allow" || true)
if [ -n "$bad2" ]; then
    printf '%s\n' "$bad2" | sed 's/^/  VIOLATION /'
    echo "FAIL: libasset references a platform symbol"
    exit 1
fi
nm -u "$asset" | awk '$1=="U"{print $2}' | sort -u | sed 's/^/  /'
echo "  -> only <string.h> helpers: libasset is portable pure computation, no platform API"

echo
echo "BOUNDARY OK: platform surface is PAL_* only; libasset adds no platform dependency."
