/*
 * seq.h — Take No Prisoners (Vampire engine) SEQ lane: the `.SEQ` animation
 * registry reader, Phase 3 C11.
 *
 * `.SEQ` (`ANIMS.SEQ`) is the engine's animation + asset registry: one blob that
 * names every `.SFD` sprite sheet, every sound, and every named animation, and
 * defines each animation as a singly-linked chain of 24-byte frame records that
 * point at a specific frame of a specific `.SFD`. This lane reads it and answers
 * the one question the sprite pass needs: given a world-actor `type` string,
 * which `.SFD` and which frame inside it should be drawn.
 *
 * EVIDENCE (cited as §n for the notes under research/notes/):
 *   - Container + header + four tables: formats/seq.md §1/§2, types/sprite-seq.md
 *     "SeqHeader", analysis/animation.md §2 (arithmetic closes exactly at EOF).
 *   - Frame record (stride 0x18) {sfdNameIndex, sfdFrameIndex, soundIndex,
 *     next, duration, flags, sprtype}: animation.md §4, types/sprite-seq.md
 *     "SeqFrame". `sfdNameIndex == -1` => default.sfd; `next == -1` ends the
 *     chain; `soundIndex == -1` silent.
 *   - name -> state index is a case-insensitive linear scan of the animation-name
 *     table (the dead retail helper SEQ_StateFromName 0x4757d0, actor-defs.md
 *     §1.3/§5). The port implements that scan directly: the observable result is
 *     identical regardless of which pcode mechanism produced it in retail.
 *   - `.SFD` name -> path: the loader formats "sprites\%s.sfd" from the table
 *     name (actor-defs.md §2, tnp_decompiled.c:106907).
 *   - The two acceptance props (b_gurney_pillow -> Sprite2c frame 2, p_toilet ->
 *     Sprite1r frame 0) are pinned end-to-end in actor-defs.md §3.
 *
 * WHAT THIS LANE IS, AND IS NOT.
 *   IN  — load ANIMS.SEQ through Resource_LoadFile, validate the header and the
 *         four-table arithmetic (the same closure the asset tool's seq_validate
 *         checks: 999 animations / 464 `.SFD` names / 397 sounds / 3922 frames
 *         on retail), and expose name->state, state->frame, frame->`.SFD`
 *         name/path, the frame record's `next`, and the authored sound records
 *         (name + the 3 SND_Register parameter bytes) for the audio provider.
 *   OUT — the `.SFD` frame's pixel rect/size/origin. Those live in the `.SFD`,
 *         not in `.SEQ`: the SEQ frame carries only (sfdNameIndex, sfdFrameIndex).
 *         The caller resolves the name through the sprite lane (Sprite_LoadSFD +
 *         Sprite_GetFrame) to get width/height/originX/originY. That split is the
 *         pinned chain (actor-defs.md §2), not a shortcut.
 *   OUT — the load-time fixups the retail loader applies in place (`.SFD` name
 *         index -> resource id, sprtype -> message type). This reader keeps the
 *         authored on-disk indices (animation.md §3 portability note: "keep the
 *         authored file immutable"); the sprite pass resolves the name itself.
 *
 * LIFETIME. One process-wide registry (the engine has exactly one anims.seq,
 * animation.md §1). Seq_Init loads it (idempotent); Seq_Shutdown releases it.
 * The blob and the derived name/start tables are PAL_Mem/Resource allocations
 * owned here and freed by Seq_Shutdown, so a caller that brackets its use is
 * leak-free under ASan/valgrind.
 *
 * Platform surface: PAL_Mem_Alloc/PAL_Mem_Free + Resource_LoadFile/Resource_Free
 * + PAL_Log. No libc beyond <stdint.h>/<stddef.h>; little-endian fields decoded
 * byte-by-byte, so host byte order does not matter. Portable C11.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The
 * decompiled tnp.exe bodies cited by address are specification only — nothing
 * here is copied from the binary.
 */
#ifndef TNP_SEQ_H
#define TNP_SEQ_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The default `.SFD` name the loader substitutes for sfdNameIndex == -1
 * (animation.md §3 step 6, formats/seq.md §1.4). */
#define SEQ_DEFAULT_SFD "default"

/* The resource name the registry is loaded under (normalised by the resource
 * layer, so case/slash form does not matter). */
#define SEQ_RESOURCE_NAME "ANIMS.SEQ"

/* Result codes (mirrors the map/tex lanes' vocabulary). */
typedef enum seq_result {
    SEQ_OK           =  0,
    SEQ_ERR_RESOURCE = -1,  /* Resource_LoadFile failed for ANIMS.SEQ            */
    SEQ_ERR_FORMAT   = -2,  /* bad magic/version, or a table that does not close  */
    SEQ_ERR_MEMORY   = -3,  /* PAL_Mem_Alloc refused                            */
    SEQ_ERR_ARG      = -4   /* NULL argument                                    */
} seq_result;

/*
 * One decoded frame record (on-disk layout, stride 0x18). The fields are the
 * authored on-disk values, NOT the retail load-time fixups: `sfdNameIndex` is
 * the index into the `.SFD` name table (`-1` => SEQ_DEFAULT_SFD), not a resolved
 * resource id. `next` is the next frame in the chain (`-1` ends it).
 */
typedef struct SeqFrame {
    int32_t  sfdNameIndex;   /* +0x00  index into the .SFD name table; -1 = default */
    int32_t  sfdFrameIndex;  /* +0x04  frame index within that .SFD                 */
    int32_t  soundIndex;     /* +0x08  sound id; -1 = silent                        */
    int32_t  next;           /* +0x0c  next frame in the chain; -1 = end            */
    float    duration;       /* +0x10  seconds this frame is shown                  */
    uint16_t flags;          /* +0x14  render flag bits (low word)                  */
    int16_t  sprType;        /* +0x16  authored sprtype (NOT remapped)              */
} SeqFrame;

/*
 * Seq_Init — load and parse ANIMS.SEQ into the process-wide registry. Idempotent:
 * a second call after a successful one is a no-op returning SEQ_OK. Requires a
 * mounted pack (Resource_Init). Validates magic ".seq", version == 4 (enforced,
 * unlike the retail build which only logs), and the four-table arithmetic closure
 * (sound -> .SFD -> frames -> anims -> EOF) exactly as the asset tool does.
 * Returns SEQ_OK or a negative seq_result.
 */
seq_result Seq_Init(void);

/* Seq_Shutdown — release the registry (blob + derived tables). Idempotent. */
void Seq_Shutdown(void);

/* Non-zero once the registry is loaded. */
int Seq_IsLoaded(void);

/*
 * Seq_StateFromName — case-insensitive linear scan of the animation-name table,
 * the port of the dead retail SEQ_StateFromName 0x4757d0 (actor-defs.md §1.3).
 * Returns the state index (>= 0) or -1 when the name is absent. Requires a
 * loaded registry (returns -1 otherwise).
 */
int Seq_StateFromName(const char *type);

/*
 * Seq_FrameForState — fill *out with the START frame record of animation `state`
 * (animHdr[state].startFrame, animation.md §6.2). Returns 1 on success, 0 for a
 * bad state index, NULL out, or an unloaded registry.
 */
int Seq_FrameForState(int state, SeqFrame *out);

/*
 * Seq_StartFrameForState — the authored start frame INDEX of animation `state`, what
 * retail reads at DAT_0068e590 + 4 + state * 8 (0x475c70, decomp 103758; 0x475910,
 * 103514). Returns 1 and writes *startFrameOut, or 0 (and -1) for a bad state or an
 * unloaded registry. startFrameOut may be NULL.
 */
int Seq_StartFrameForState(int state, int *startFrameOut);

/*
 * Seq_FrameAt — fill *out with the frame record at absolute frame-table index
 * `frameIndex`. Returns 1 on success, 0 for out-of-range/NULL/unloaded.
 */
int Seq_FrameAt(int frameIndex, SeqFrame *out);

/*
 * Seq_SfdName — the `.SFD` name a frame points at, i.e. the bare name stored in
 * the `.SFD` name table (e.g. "Sprite2c"); SEQ_DEFAULT_SFD for sfdNameIndex == -1.
 * Returns "" for a NULL frame or an out-of-range index. The returned pointer is
 * into the registry blob and stays valid until Seq_Shutdown.
 */
const char *Seq_SfdName(const SeqFrame *frame);

/*
 * Seq_SfdPath — build the resource name the sprite lane resolves for a frame:
 * "sprites\<name>.sfd" (the loader's own construction, actor-defs.md §2).
 * Returns SEQ_OK, or SEQ_ERR_ARG for a NULL/bad frame or a buffer too small.
 */
seq_result Seq_SfdPath(const SeqFrame *frame, char *out, size_t cap);

/* The next frame in the chain (frame->next); -1 ends it. -1 for a NULL frame. */
int Seq_NextFrame(const SeqFrame *frame);

/*
 * Sound table (the `.SEQ` sound registry). Each record is `name\0` + 3 authored
 * bytes, which the retail SEQ loader passes straight to
 * SND_Register(index, resid, p0, p1, p2, name) (tnp_decompiled.c:106894); the
 * SND_Register body stores them at SoundRecord +0x04 (priority), +0x05
 * (instanceCount) and +0x07 (flags, bit0 = loop) (tnp_decompiled.c:108095).
 * The audio provider interprets them; this reader only exposes the authored
 * values (formats/seq.md §1.2).
 *
 *   Seq_SoundCount        — record count (0 when unloaded).
 *   Seq_SoundName         — bare base name (e.g. "swim2"), "" when out of range.
 *   Seq_SoundParams       — out[0..2] = p0,p1,p2; 1 on success, 0 on bad args.
 *   Seq_SoundIndexFromName— case-insensitive scan. Retail SEQ_SoundIndexFromName
 *                           (FUN_00475f30) returns 0 on a miss; this reader
 *                           returns -1 so index 0 stays addressable (PD).
 *   Seq_SoundPath         — the loader's own resource name, "sounds\<name>.wav"
 *                           (tnp_decompiled.c:106868).
 */
int         Seq_SoundCount(void);
const char *Seq_SoundName(int index);
int         Seq_SoundParams(int index, uint8_t out[3]);
int         Seq_SoundIndexFromName(const char *name);
seq_result  Seq_SoundPath(int index, char *out, size_t cap);

/* The name of animation `state` ("security_walk"), "" when out of range. */
const char *Seq_AnimName(int state);

/* Table counts (0 when unloaded) — for validating against the asset tool's
 * census (retail: 999 animations / 464 .SFD names / 3922 frames). */
int Seq_AnimCount(void);
int Seq_SfdCount(void);
int Seq_FrameCount(void);

/* Stable text for a seq_result. Static storage, never NULL. */
const char *Seq_StatusText(seq_result r);

/* Last load failure ("" when the last load succeeded). Static storage. */
const char *Seq_LastError(void);

#ifdef __cplusplus
}
#endif

#endif /* TNP_SEQ_H */
