/*
 * anim_probe.c — validate the animation clock against the REAL retail `.SEQ`
 * (ANIMS.SEQ inside a user-supplied pack). Asset path is an argument, never
 * compiled in (PROJECT-SPEC §0.3).
 *
 *   anim_probe <pack.vpk> [--quiet]
 *
 * Checks:
 *   - the chain census matches the published retail figures: 207 rings, 792
 *     chains ending in -1, 0 malformed (analysis/animation.md §0.3 + the asset
 *     tool's validated census). This also validates Anim_StartFrameForState: a
 *     wrong start index would misclassify a ring as malformed.
 *   - a known looping animation (pdd_bodyarmor, the documented 16-frame ring)
 *     classifies as a ring and wraps: the frame at t=0 equals the frame one full
 *     loop period later, and the frame advances within a period.
 *   - a terminal animation holds its last frame once elapsed passes the chain end.
 *   - Anim_FrameAt returns a valid frame for every animation at several times.
 *
 * Provenance: original.
 */
#include "anim.h"
#include "seq/seq.h"
#include "resource.h"

#include <stdio.h>
#include <string.h>

static int failures;
static int checks;
static int quiet;

static void check(int ok, const char *what)
{
    checks++;
    if (ok) { if (!quiet) printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

static int probe_provider(int frameIndex, SeqFrame *out, void *user)
{
    (void)user;
    return Seq_FrameAt(frameIndex, out);
}

int main(int argc, char **argv)
{
    const char *vpk = NULL;
    int i, anims, frames, rings = 0, terms = 0, mal = 0;
    seq_result sr;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--quiet") == 0) quiet = 1;
        else if (!vpk) vpk = argv[i];
    }
    if (!vpk) {
        printf("usage: anim_probe <pack.vpk> [--quiet]\n");
        return 2;
    }

    if (Resource_Init(vpk) != RESOURCE_OK) {
        printf("FAIL: could not mount %s\n", vpk);
        return 2;
    }
    sr = Seq_Init();
    if (sr != SEQ_OK) {
        printf("FAIL: Seq_Init: %s\n", Seq_StatusText(sr));
        Resource_Shutdown();
        return 2;
    }
    anims  = Seq_AnimCount();
    frames = Seq_FrameCount();
    printf("anim_probe: %s — anims=%d frames=%d\n", vpk, anims, frames);

    /* --- census over every animation -------------------------------- */
    for (i = 0; i < anims; i++) {
        int start = -1, last = -1;
        float total = 0.0f;
        anim_chain_kind k;
        int f0 = -1, fmid = -1, fend = -1;

        if (!Anim_StartFrameForState(i, &start)) { mal++; continue; }
        k = Anim_ClassifyChain(start, probe_provider, NULL, frames, &total, &last);
        if (k == ANIM_CHAIN_RING) rings++;
        else if (k == ANIM_CHAIN_TERMINAL) terms++;
        else mal++;

        /* the clock must answer with a valid frame at several times */
        if (!Anim_FrameAt(i, 0.0f, &f0) ||
            !Anim_FrameAt(i, total * 0.5f, &fmid) ||
            !Anim_FrameAt(i, total + 100.0f, &fend)) {
            mal++;
            continue;
        }
        if (f0 < 0 || fmid < 0 || fend < 0) mal++;
    }
    printf("  census: rings=%d terminal=%d malformed=%d\n", rings, terms, mal);
    check(mal == 0, "0 malformed chains (validates start-index resolution)");
    check(rings == 207, "207 rings (retail census)");
    check(terms == 792, "792 chains end in -1 (retail census)");

    /* --- sound table (the audio provider's index space) -------------- */
    {
        int n = Seq_SoundCount();
        int bad = 0;
        check(n == 397, "397 sound records (retail census)");
        if (n > 0) {
            uint8_t pr[3];
            char    path[64];
            check(strcmp(Seq_SoundName(0), "swim2") == 0, "sound[0] is swim2");
            check(Seq_SoundParams(0, pr) && pr[0] == 5 && pr[1] == 5 && pr[2] == 2,
                  "sound[0] params 5/5/2 (priority/instances/flags)");
            check(Seq_SoundIndexFromName("SWIM2") == 0, "sound lookup is case-insensitive");
            check(Seq_SoundIndexFromName("no-such-sound") == -1, "sound lookup miss -> -1");
            check(Seq_SoundPath(0, path, sizeof(path)) == SEQ_OK &&
                  strcmp(path, "sounds\\swim2.wav") == 0, "sound path is sounds\\<name>.wav");
            check(Seq_SoundName(-1)[0] == '\0' && Seq_SoundName(n)[0] == '\0',
                  "sound index range guarded");
            for (i = 0; i < n; i++) {
                uint8_t q[3];
                if (!Seq_SoundParams(i, q) || q[0] < 1 || q[0] > 10 ||
                    q[1] < 1 || q[1] > 5 || Seq_SoundName(i)[0] == '\0')
                    bad++;
            }
            check(bad == 0, "all sound records named, priority 1-10, instances 1-5");
        }
    }

    /* --- a known looping animation ---------------------------------- */
    {
        int st = Seq_StateFromName("pdd_bodyarmor");
        check(st >= 0, "pdd_bodyarmor resolves by name");
        if (st >= 0) {
            int start = -1, last = -1;
            float period = 0.0f;
            anim_chain_kind k;
            int a = -1, b = -1, c = -1;
            Anim_StartFrameForState(st, &start);
            k = Anim_ClassifyChain(start, probe_provider, NULL, frames, &period, &last);
            check(k == ANIM_CHAIN_RING, "pdd_bodyarmor classifies as a ring");
            check(period > 0.0f, "ring has a positive loop period");
            Anim_FrameAt(st, 0.0f, &a);
            Anim_FrameAt(st, period, &b);
            Anim_FrameAt(st, period * 0.5f, &c);
            check(a == b, "wraps: frame(0) == frame(one period)");
            check(a != c, "advances within a period");
            printf("  pdd_bodyarmor: period=%.3fs frame(0)=%d frame(half)=%d\n",
                   (double)period, a, c);
        }
    }

    /* --- a terminal animation holds its last frame ------------------ */
    {
        int s;
        int found = 0;
        for (s = 0; s < anims && !found; s++) {
            int start = -1, last = -1;
            float total = 0.0f;
            if (!Anim_StartFrameForState(s, &start)) continue;
            if (Anim_ClassifyChain(start, probe_provider, NULL, frames, &total, &last)
                    != ANIM_CHAIN_TERMINAL) continue;
            if (total <= 0.0f) continue;
            {
                int hold = -1, lastFrame = -1, sf = -1;
                Anim_FrameAt(s, total + 50.0f, &hold);
                Anim_FrameAtFrom(start, total + 50.0f, probe_provider, NULL,
                                 frames, &lastFrame, &sf);
                check(lastFrame == last, "terminal animation holds its last frame");
                found = 1;
            }
        }
        check(found, "found a terminal animation to test");
    }

    Seq_Shutdown();
    Resource_Shutdown();
    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
