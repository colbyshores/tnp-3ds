/*
 * anim.h — Take No Prisoners (Vampire engine) SPRITE ANIMATION CLOCK, Phase 3
 * C11. Given a `.SEQ` animation state and an elapsed time, answer "which frame
 * is showing right now" so actors/props animate over ticks.
 *
 * This lane is a pure, allocation-free function over the loaded `.SEQ` registry
 * (src/engine/seq). It owns no state of its own, so there is no Anim_Init /
 * Anim_Shutdown: the clock reads whatever Seq has loaded and adds nothing to the
 * process. It is the read side of the driver documented in
 * research/notes/analysis/animation.md §6.
 *
 * EVIDENCE (cited as §n for research/notes/):
 *   - Frame record {sfdNameIndex, sfdFrameIndex, soundIndex, next, duration,
 *     flags, sprType}, stride 0x18: animation.md §4, types/sprite-seq.md
 *     "SeqFrame". `next` at +0x0c, `duration` (float seconds) at +0x10.
 *   - Chain semantics: animations are singly-linked frame chains, not ranges
 *     (animation.md §0.3, §6.3). `next < 1` terminates the chain (both -1 and 0;
 *     animation.md §6.3 "next < 1"); a frame whose `next` returns to the
 *     animation's own start frame is a LOOP / ring (animation.md §0.3; the
 *     asset-tool census: 207 of 999 retail animations are rings, 792 end in -1).
 *   - Timing: the retail driver is an absolute-deadline accumulator that adds
 *     `speed * duration(frame)` per frame and catches up across short frames
 *     (animation.md §6.3). For a single actor at speed 1 with no start jitter,
 *     "frame k is shown for [sum_{i<k} d_i, sum_{i<=k} d_i)" is exactly equivalent
 *     to that deadline walk, so this clock accumulates durations directly.
 *
 * DURATION SOURCE — PINNED, not calibrated. The per-frame duration is the SEQ
 * frame's own `duration` field at +0x10, a float in seconds (animation.md §4:
 * "duration in seconds, 0 = do not advance"; types/sprite-seq.md SeqFrame +0x10
 * "confirmed"). There is NO separate display-rate constant: the note pins the
 * duration on the frame. `duration == 0` means "do not advance" — such a frame is
 * consumed in the same tick as its predecessor (animation.md §6.3, 19 retail
 * frames), which this clock reproduces by adding 0 to the accumulator.
 *
 * PORT DECISIONS (recorded, not hidden):
 *   1. Entity speed scale (entity+0x174, animation.md §6.1) is NOT applied —
 *      this clock models speed 1.0. A caller that has an actor's speed can scale
 *      `elapsedSeconds` before calling (elapsed / speed is equivalent).
 *   2. The state-start jitter (rand()/32767 * 0.127 s, animation.md §6.2) is NOT
 *      applied — it only desynchronises a crowd of identical actors and does not
 *      change any single actor's frame-vs-time mapping.
 *   3. The retail driver keeps a per-entity absolute deadline and fires frame
 *      events (sound / sprtype / "finished") on expiry (animation.md §6.3, §7).
 *      This clock is a stateless query (state, elapsed) -> frame; it fires no
 *      events and keeps no deadline. Event dispatch belongs to the entity/script
 *      lane, not here.
 *   4. The seq lane does not expose `animHdr[state].startFrame` (the start frame
 *      INDEX), only the start frame RECORD (Seq_FrameForState). The ring test
 *      needs the index, so Anim_StartFrameForState resolves it by scanning the
 *      frame table for the record Seq_FrameForState returns, preferring a match
 *      that yields a coherent chain. This is a port decision forced by the seq
 *      API; the clean fix is a one-line `Seq_StartFrameForState` in the seq lane.
 *
 * BOUND / SAFETY. Every walk is bounded by `maxFrames` (the frame-table size): a
 * malformed chain (overlong tail, foreign cycle, out-of-range `next`) terminates
 * with a valid frame instead of looping forever or reading out of bounds. No
 * allocation at query time. Little-endian decoding is the seq lane's job; this
 * file does no I/O.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The
 * decompiled tnp.exe bodies cited by address are specification only — nothing
 * here is copied from the binary.
 */
#ifndef TNP_ANIM_H
#define TNP_ANIM_H

#include <stdint.h>

#include "seq/seq.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * How a chain walk from a start frame ended.
 *   ANIM_CHAIN_TERMINAL — reached `next < 1`; the animation holds its last frame.
 *   ANIM_CHAIN_RING     — a frame's `next` returned to the start frame; the
 *                         animation loops (this includes the ring-of-length-1
 *                         self-links, e.g. the `-NIL-` placeholder at frame 0).
 *   ANIM_CHAIN_MALFORMED— overlong walk, out-of-range `next`, or a cycle that
 *                         does not return to the start (foreign ring). Bounded,
 *                         never infinite.
 */
typedef enum anim_chain_kind {
    ANIM_CHAIN_MALFORMED = -1,
    ANIM_CHAIN_TERMINAL  =  0,
    ANIM_CHAIN_RING      =  1
} anim_chain_kind;

/*
 * Anim_FrameProvider — supplies the frame record at an absolute frame-table
 * index, filling *out and returning 1 on success, 0 for an out-of-range index.
 * This is exactly Seq_FrameAt's contract, so the loaded registry is one provider
 * (see Anim_FrameAt) and a synthetic test table is another. `user` is opaque.
 */
typedef int (*Anim_FrameProvider)(int frameIndex, SeqFrame *out, void *user);

/*
 * Anim_ClassifyChain — walk the chain from `startFrame` once (bounded by
 * `maxFrames`) and report how it ends. On success *totalSecondsOut receives the
 * summed frame durations over the walk (for a ring, the full loop period) and
 * *lastFrameOut the last valid frame index reached. Either out-param may be
 * NULL. Returns ANIM_CHAIN_MALFORMED if the start frame itself is unreadable.
 */
anim_chain_kind Anim_ClassifyChain(int startFrame, Anim_FrameProvider provider,
                                   void *user, int maxFrames,
                                   float *totalSecondsOut, int *lastFrameOut);

/*
 * Anim_FrameAtFrom — the core clock over an arbitrary provider. Starting at
 * `startFrame`, accumulate frame durations until `elapsedSeconds` is consumed and
 * return the frame showing at that instant:
 *   - frame k is shown for [sum_{i<k} d_i, sum_{i<=k} d_i) (advance at the
 *     boundary, matching the retail deadline `<= now` test);
 *   - `duration == 0` adds nothing, so a zero-duration frame is skipped;
 *   - a TERMINAL chain holds its last frame once elapsed passes the chain end;
 *   - a RING chain wraps: elapsed is reduced modulo the loop period, so any
 *     elapsed time maps onto the loop;
 *   - a malformed chain is bounded and answers with a valid frame, never OOB.
 * `maxFrames` bounds the walk (pass the frame-table size). `frameIndexOut`
 * (optional) receives the absolute frame-table index; `sfdFrameIndexOut`
 * (optional) receives that frame's `.SFD` frame index. Returns 1 on success, 0
 * if the provider is NULL or the start frame is unreadable.
 */
int Anim_FrameAtFrom(int startFrame, float elapsedSeconds,
                     Anim_FrameProvider provider, void *user, int maxFrames,
                     int *frameIndexOut, int *sfdFrameIndexOut);

/*
 * Anim_StartFrameForState — resolve the start frame INDEX of animation `state`
 * from the loaded registry (see PORT DECISION 4). Returns 1 and writes
 * *startFrameOut, or 0 if the registry is unloaded or the state is bad.
 */
int Anim_StartFrameForState(int state, int *startFrameOut);

/*
 * Anim_FrameAtFrame — Anim_FrameAtFrom over the loaded Seq registry for
 * animation `state`, resolving its start frame via Anim_StartFrameForState.
 * Returns 1 on success, 0 if the registry is unloaded or the state is bad.
 */
int Anim_FrameAtFrame(int state, float elapsedSeconds,
                      int *frameIndexOut, int *sfdFrameIndexOut);

/*
 * Anim_FrameAt — the headline query: given animation `state` and elapsed seconds,
 * write the current frame's `.SFD` frame index to *sfdFrameIndexOut. Returns 1 on
 * success, 0 if the registry is unloaded or the state is bad.
 */
int Anim_FrameAt(int state, float elapsedSeconds, int *sfdFrameIndexOut);

#ifdef __cplusplus
}
#endif

#endif /* TNP_ANIM_H */
