/*
 * anim.c — the sprite animation clock (Phase 3 C11). See anim.h for the
 * contract, the evidence citations, and the pinned-vs-port-decision record.
 *
 * Freestanding: no libc beyond <stdint.h> plus fmodf (engine boundary whitelist).
 * All frame reads go through the Anim_FrameProvider seam, so the loaded Seq
 * registry and a synthetic test table drive the same code path.
 */
#include "anim.h"

#include <math.h>

#include "seq/seq.h"

/* Treat a non-positive or NaN duration as 0 ("do not advance", animation.md §4).
 * The `!(d > 0)` form also folds NaN to 0, which a `d <= 0` test would not. */
static float anim_duration(const SeqFrame *f)
{
    float d = f->duration;
    if (!(d > 0.0f))
        return 0.0f;
    return d;
}

anim_chain_kind Anim_ClassifyChain(int startFrame, Anim_FrameProvider provider,
                                   void *user, int maxFrames,
                                   float *totalSecondsOut, int *lastFrameOut)
{
    SeqFrame f;
    int cur, next, steps, last;
    float acc = 0.0f;

    if (provider == NULL)
        return ANIM_CHAIN_MALFORMED;
    if (maxFrames < 1)
        maxFrames = 1;

    cur = startFrame;
    last = startFrame;
    steps = 0;
    for (;;) {
        /* A well-formed chain visits at most maxFrames distinct frames before it
         * terminates or returns to the start; exceeding that is a foreign cycle
         * or a corrupt tail. Bound it rather than trust it. */
        if (steps >= maxFrames)
            return ANIM_CHAIN_MALFORMED;
        if (!provider(cur, &f, user))
            return ANIM_CHAIN_MALFORMED;

        acc += anim_duration(&f);
        last = cur;
        next = f.next;

        /* Ring test precedes the terminate test: a frame whose `next` returns to
         * the animation's own start is a loop, including the `-NIL-` self-link at
         * frame 0 (next == 0 == start). The retail driver folds next < 1 into a
         * stop (animation.md §6.3), but frame 0 holds either way, and ring-first
         * reproduces the asset-tool census (207 rings / 792 end in -1). */
        if (next == startFrame) {             /* ring back to the animation start */
            if (totalSecondsOut) *totalSecondsOut = acc;
            if (lastFrameOut)    *lastFrameOut    = last;
            return ANIM_CHAIN_RING;
        }
        if (next < 1) {                       /* -1 (or a stray 0): chain ends */
            if (totalSecondsOut) *totalSecondsOut = acc;
            if (lastFrameOut)    *lastFrameOut    = last;
            return ANIM_CHAIN_TERMINAL;
        }
        cur = next;
        steps++;
    }
}

int Anim_FrameAtFrom(int startFrame, float elapsedSeconds,
                     Anim_FrameProvider provider, void *user, int maxFrames,
                     int *frameIndexOut, int *sfdFrameIndexOut)
{
    SeqFrame f, nf;
    anim_chain_kind kind;
    float total = 0.0f, eff, acc;
    int last = startFrame, cur, next, steps;

    if (provider == NULL)
        return 0;
    if (maxFrames < 1)
        maxFrames = 1;

    kind = Anim_ClassifyChain(startFrame, provider, user, maxFrames, &total, &last);
    if (kind == ANIM_CHAIN_MALFORMED && !provider(startFrame, &f, user))
        return 0;                             /* start frame itself unreadable */

    eff = elapsedSeconds;
    if (!(eff > 0.0f) || !(eff < 1.0e12f))    /* negative / NaN / +inf / huge -> t0 */
        eff = 0.0f;
    if (kind == ANIM_CHAIN_RING && total > 0.0f)
        eff = fmodf(eff, total);              /* wrap whole loops at once */

    /* Walk to the frame showing at `eff`. `f` always holds the record for `cur`. */
    if (!provider(startFrame, &f, user))
        return 0;
    cur = startFrame;
    acc = 0.0f;
    steps = 0;
    for (;;) {
        acc += anim_duration(&f);
        if (eff < acc)                        /* still inside frame `cur` */
            break;
        next = f.next;
        if (next == startFrame)               /* ring boundary (eff < total here) */
            break;
        if (next < 1)                         /* end of chain: hold `cur` */
            break;
        if (steps >= maxFrames)               /* malformed: stop, keep last good */
            break;
        if (!provider(next, &nf, user))       /* next unreadable: hold `cur` */
            break;
        cur = next;
        f = nf;
        steps++;
    }

    if (frameIndexOut)    *frameIndexOut    = cur;
    if (sfdFrameIndexOut) {
        /* sfdFrameIndex is the frame within its sheet; its upper bound is the
         * per-sheet frame count, which the record does not carry (Seq_SfdCount is
         * the number of SHEETS, not frames) -- so only reject negatives here. */
        *sfdFrameIndexOut = (f.sfdFrameIndex >= 0) ? f.sfdFrameIndex : -1;
    }
    return 1;
}

/* Full-record equality; duration compared by bit pattern so -0.0/NaN are stable. */
static int anim_frame_equal(const SeqFrame *a, const SeqFrame *b)
{
    union { float f; uint32_t u; } da, db;
    if (a->sfdNameIndex  != b->sfdNameIndex)  return 0;
    if (a->sfdFrameIndex != b->sfdFrameIndex) return 0;
    if (a->soundIndex    != b->soundIndex)    return 0;
    if (a->next          != b->next)          return 0;
    if (a->flags         != b->flags)         return 0;
    if (a->sprType       != b->sprType)       return 0;
    da.f = a->duration; db.f = b->duration;
    return da.u == db.u;
}

/* Registry provider: the loaded Seq frame table (seq.h Seq_FrameAt). */
static int anim_seq_provider(int frameIndex, SeqFrame *out, void *user)
{
    (void)user;
    return Seq_FrameAt(frameIndex, out);
}

int Anim_StartFrameForState(int state, int *startFrameOut)
{
    SeqFrame start, cand;
    int i, n, first = -1, chosen = -1;

    if (startFrameOut)
        *startFrameOut = -1;
    if (!Seq_IsLoaded())
        return 0;
    if (!Seq_FrameForState(state, &start))
        return 0;

    n = Seq_FrameCount();
    for (i = 0; i < n; i++) {
        if (!Seq_FrameAt(i, &cand))
            continue;
        if (!anim_frame_equal(&start, &cand))
            continue;
        if (first < 0)
            first = i;
        /* Prefer a match that yields a coherent chain (ring or clean end); this
         * rejects a content-duplicate that is not the real start. */
        if (Anim_ClassifyChain(i, anim_seq_provider, NULL, n, NULL, NULL)
                != ANIM_CHAIN_MALFORMED) {
            chosen = i;
            break;
        }
    }
    if (chosen < 0)
        chosen = first;                       /* all matches malformed: take first */
    if (chosen < 0)
        return 0;

    if (startFrameOut)
        *startFrameOut = chosen;
    return 1;
}

int Anim_FrameAtFrame(int state, float elapsedSeconds,
                      int *frameIndexOut, int *sfdFrameIndexOut)
{
    int start;
    if (!Anim_StartFrameForState(state, &start))
        return 0;
    return Anim_FrameAtFrom(start, elapsedSeconds, anim_seq_provider, NULL,
                            Seq_FrameCount(), frameIndexOut, sfdFrameIndexOut);
}

int Anim_FrameAt(int state, float elapsedSeconds, int *sfdFrameIndexOut)
{
    if (sfdFrameIndexOut) *sfdFrameIndexOut = -1;
    if (state < 0) return 0;
    return Anim_FrameAtFrame(state, elapsedSeconds, NULL, sfdFrameIndexOut);
}
