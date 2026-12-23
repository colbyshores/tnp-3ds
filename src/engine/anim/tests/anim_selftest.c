/*
 * anim_selftest.c — synthetic validation of the sprite animation clock
 * (src/engine/anim). Asset-less: every chain is a small in-memory table fed
 * through the Anim_FrameProvider seam, so the exact frame at each elapsed time is
 * asserted against hand-computed expectations. Run `make check`.
 *
 * This is a test harness, not engine code: it uses stdio for reporting. The code
 * under test (anim.c) does not.
 *
 * Provenance: original.
 */
#include "anim.h"
#include "seq/seq.h"

#include <stdio.h>

static int failures;
static int checks;

static void check(int ok, const char *what)
{
    checks++;
    if (ok) {
        printf("  ok    %s\n", what);
        return;
    }
    failures++;
    printf("  FAIL  %s\n", what);
}

static void check_eqi(int got, int want, const char *what)
{
    checks++;
    if (got == want) {
        printf("  ok    %s (= %d)\n", what, got);
        return;
    }
    failures++;
    printf("  FAIL  %s: got %d want %d\n", what, got, want);
}

static void check_eqf(float got, float want, const char *what)
{
    checks++;
    if (got == want) {
        printf("  ok    %s (= %g)\n", what, (double)got);
        return;
    }
    failures++;
    printf("  FAIL  %s: got %g want %g\n", what, (double)got, (double)want);
}

/* ---- synthetic frame table ------------------------------------------- */

typedef struct {
    const SeqFrame *frames;
    int count;
} Table;

static int table_provider(int frameIndex, SeqFrame *out, void *user)
{
    const Table *t = (const Table *)user;
    if (t == NULL || frameIndex < 0 || frameIndex >= t->count)
        return 0;
    *out = t->frames[frameIndex];
    return 1;
}

static SeqFrame mk(int sfdFrameIndex, int next, float duration)
{
    SeqFrame f;
    f.sfdNameIndex  = 0;
    f.sfdFrameIndex = sfdFrameIndex;   /* observable we assert on */
    f.soundIndex    = -1;
    f.next          = next;
    f.duration      = duration;
    f.flags         = 0;
    f.sprType       = 0;
    return f;
}

/* Assert the frame showing at `elapsed` has the expected sfd index + frame idx. */
static void expect_at(const Table *t, int start, float elapsed,
                      int wantFrame, int wantSfd, const char *label)
{
    int frame = -999, sfd = -999;
    int ok = Anim_FrameAtFrom(start, elapsed, table_provider, (void *)t,
                              t->count, &frame, &sfd);
    char buf[160];

    snprintf(buf, sizeof(buf), "t=%-6g %s", (double)elapsed, label);
    if (!ok) { check(0, buf); return; }
    checks += 2;
    if (frame == wantFrame && sfd == wantSfd) {
        printf("  ok    %s -> frame %d sfd %d\n", buf, frame, sfd);
    } else {
        failures++;
        printf("  FAIL  %s -> frame %d sfd %d (want frame %d sfd %d)\n",
               buf, frame, sfd, wantFrame, wantSfd);
    }
}

/* ---- cases ------------------------------------------------------------ */

static void case_terminal(void)
{
    SeqFrame fr[3] = { mk(10, 1, 1.0f), mk(11, 2, 2.0f), mk(12, -1, 1.0f) };
    Table t = { fr, 3 };
    float total = -1.0f; int last = -1;
    anim_chain_kind k;

    printf("case: 3-frame terminal chain (durs 1,2,1)\n");
    k = Anim_ClassifyChain(0, table_provider, &t, 3, &total, &last);
    check(k == ANIM_CHAIN_TERMINAL, "classify TERMINAL");
    check_eqf(total, 4.0f, "total duration");
    check_eqi(last, 2, "last frame");

    expect_at(&t, 0, 0.0f,  0, 10, "start");
    expect_at(&t, 0, 0.5f,  0, 10, "mid frame0");
    expect_at(&t, 0, 1.0f,  1, 11, "boundary -> frame1");
    expect_at(&t, 0, 2.0f,  1, 11, "mid frame1");
    expect_at(&t, 0, 3.0f,  2, 12, "boundary -> frame2");
    expect_at(&t, 0, 3.5f,  2, 12, "mid frame2");
    expect_at(&t, 0, 100.0f, 2, 12, "past end holds last");
    expect_at(&t, 0, -5.0f, 0, 10, "negative clamps to t0");
}

static void case_ring(void)
{
    SeqFrame fr[4] = { mk(20, 1, 0.5f), mk(21, 2, 0.5f),
                       mk(22, 3, 0.5f), mk(23, 0, 0.5f) };
    Table t = { fr, 4 };
    float total = -1.0f; int last = -1;
    anim_chain_kind k;

    printf("case: 4-frame ring (durs .5, wraps to start)\n");
    k = Anim_ClassifyChain(0, table_provider, &t, 4, &total, &last);
    check(k == ANIM_CHAIN_RING, "classify RING");
    check_eqf(total, 2.0f, "loop period");
    check_eqi(last, 3, "last frame");

    expect_at(&t, 0, 0.0f,  0, 20, "t0");
    expect_at(&t, 0, 0.5f,  1, 21, "frame1");
    expect_at(&t, 0, 1.0f,  2, 22, "frame2");
    expect_at(&t, 0, 1.5f,  3, 23, "frame3");
    expect_at(&t, 0, 2.0f,  0, 20, "wraps after one loop");
    expect_at(&t, 0, 2.5f,  1, 21, "second loop frame1");
    expect_at(&t, 0, 5.0f,  2, 22, "mod period (5 -> 1)");
    expect_at(&t, 0, 6.0f,  0, 20, "mod period (6 -> 0)");
}

static void case_single_terminal(void)
{
    SeqFrame fr[1] = { mk(30, -1, 1.0f) };
    Table t = { fr, 1 };
    anim_chain_kind k = Anim_ClassifyChain(0, table_provider, &t, 1, NULL, NULL);
    printf("case: single-frame terminal\n");
    check(k == ANIM_CHAIN_TERMINAL, "classify TERMINAL");
    expect_at(&t, 0, 0.0f,   0, 30, "t0");
    expect_at(&t, 0, 100.0f, 0, 30, "holds forever");
}

static void case_self_loop(void)
{
    /* the `-NIL-` placeholder shape: next points at itself, duration 0. */
    SeqFrame fr[1] = { mk(40, 0, 0.0f) };
    Table t = { fr, 1 };
    float total = -1.0f;
    anim_chain_kind k = Anim_ClassifyChain(0, table_provider, &t, 1, &total, NULL);
    printf("case: self-loop (ring of length 1, dur 0)\n");
    check(k == ANIM_CHAIN_RING, "classify RING (length 1)");
    check_eqf(total, 0.0f, "loop period 0");
    expect_at(&t, 0, 0.0f,  0, 40, "t0");
    expect_at(&t, 0, 5.0f,  0, 40, "holds (no zero-mod loop)");
}

static void case_zero_duration_mid(void)
{
    SeqFrame fr[3] = { mk(50, 1, 1.0f), mk(51, 2, 0.0f), mk(52, -1, 1.0f) };
    Table t = { fr, 3 };
    float total = -1.0f;
    anim_chain_kind k = Anim_ClassifyChain(0, table_provider, &t, 3, &total, NULL);
    printf("case: zero-duration frame is skipped\n");
    check(k == ANIM_CHAIN_TERMINAL, "classify TERMINAL");
    check_eqf(total, 2.0f, "total (zero adds nothing)");
    expect_at(&t, 0, 0.5f,  0, 50, "before zero frame");
    expect_at(&t, 0, 1.0f,  2, 52, "zero frame skipped at boundary");
    expect_at(&t, 0, 1.5f,  2, 52, "after");
}

static void case_malformed_foreign_cycle(void)
{
    /* 0 -> 1 -> 2 -> 3 -> 1 (cycle that does not include the start). */
    SeqFrame fr[4] = { mk(60, 1, 1.0f), mk(61, 2, 1.0f),
                       mk(62, 3, 1.0f), mk(63, 1, 1.0f) };
    Table t = { fr, 4 };
    int frame = -999, sfd = -999;
    int ok;
    anim_chain_kind k = Anim_ClassifyChain(0, table_provider, &t, 4, NULL, NULL);
    printf("case: malformed foreign cycle is bounded\n");
    check(k == ANIM_CHAIN_MALFORMED, "classify MALFORMED");
    ok = Anim_FrameAtFrom(0, 100.0f, table_provider, &t, 4, &frame, &sfd);
    check(ok == 1, "still answers (no hang)");
    check(frame >= 0 && frame < 4, "frame index in range (no OOB)");
    ok = Anim_FrameAtFrom(0, 0.0f, table_provider, &t, 4, &frame, &sfd);
    check(ok == 1 && frame == 0, "t0 -> start frame");
}

static void case_bad_inputs(void)
{
    SeqFrame fr[1] = { mk(70, -1, 1.0f) };
    Table t = { fr, 1 };
    int frame = -1, sfd = -1;
    printf("case: bad inputs\n");
    check(Anim_FrameAtFrom(0, 0.0f, NULL, NULL, 1, &frame, &sfd) == 0,
          "NULL provider -> 0");
    check(Anim_ClassifyChain(0, NULL, NULL, 1, NULL, NULL) == ANIM_CHAIN_MALFORMED,
          "NULL provider classify -> MALFORMED");
    /* start index out of range for the table */
    check(Anim_FrameAtFrom(99, 0.0f, table_provider, &t, 1, &frame, &sfd) == 0,
          "out-of-range start -> 0");
}

int main(void)
{
    printf("anim_selftest — sprite animation clock (synthetic)\n");
    case_terminal();
    case_ring();
    case_single_terminal();
    case_self_loop();
    case_zero_duration_mid();
    case_malformed_foreign_cycle();
    case_bad_inputs();
    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
