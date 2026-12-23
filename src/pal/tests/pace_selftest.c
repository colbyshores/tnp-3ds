/*
 * pace_selftest.c - n3ds/pace.h: a make-believe screen of 60 refreshes a second, a system that takes a
 * sent buffer at the next refresh, and a game whose pictures take as long as the test says.
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../n3ds/pace.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

/* Time in quarters of a millisecond; a refresh every 67 of them (60 a second, nearly). */
#define REFRESH 67
#define MANY 600

static struct {
    Pace pace;
    int  time;
    int  held[3];                         /* which picture is in a buffer; 0 = none */
    int  front, sent;                     /* what the screen reads; what it will from the next refresh */
    int  deaf;                            /* the system has the screens: no refreshes */
    int  shown[4 * MANY], at[4 * MANY], n;    /* pictures, and the refresh they came at */
    int  torn;                            /* somebody wrote where the screen reads */
} S;

static void begin(unsigned period)
{
    memset(&S, 0, sizeof S);
    pace_init(&S.pace, period, 1);
    S.front = 1;                          /* as pal_n3ds.c leaves it */
    S.sent = -1;
}

static void tick(void)
{
    int i;

    if (++S.time % REFRESH != 0 || S.deaf)
        return;
    if (S.sent >= 0) {                    /* first the system takes what it was sent... */
        S.front = S.sent;
        S.sent = -1;
        S.shown[S.n] = S.held[S.front];
        S.at[S.n++] = S.time / REFRESH;
    }
    i = pace_refresh(&S.pace, 0);         /* ...then the program hears of the refresh */
    if (i >= 0)
        S.sent = i;
}

/* The two threads: the game computes `work`, then hands the picture over, for which it waits as
 * top_wait does; finishing it takes `rest` more, beside the next one's work. */
static void play(int n, const int *work, const int *rest, int wait)
{
    int i, left = 0, buffer = -1, k, limit;

    for (i = 0; i <= n; i++) {
        for (k = i < n ? work[i] : 0; k > 0 || left > 0;) {
            tick();
            k -= k > 0;
            if (left > 0 && --left == 0) {
                pace_ready(&S.pace, buffer);
                buffer = -1;
            }
        }
        for (limit = 400; wait && pace_full(&S.pace) && limit > 0; limit--)
            tick();
        if (i == n)
            break;
        left = rest[i] > 0 ? rest[i] : 1;
        buffer = pace_take(&S.pace);
        S.torn += buffer == S.front || buffer == S.sent;
        S.held[buffer] = i + 1;
    }
    for (k = 0; k < 6 * REFRESH; k++)
        tick();
}

/* Every picture, in order, `least` refreshes apart or more. Returns how many of them later. */
static int even(int n, int least)
{
    int i, late = 0, ok = S.n == n;

    for (i = 0; i < S.n && ok; i++) {
        const int stay = i > 0 ? S.at[i] - S.at[i - 1] : least;

        ok = S.shown[i] == i + 1 && stay >= least;
        late += stay > least;
    }
    CHECK(ok);
    CHECK(S.torn == 0);
    return late;
}

int main(void)
{
    static int work[MANY], rest[MANY];
    int        i, k, late;

    /* Quick pictures: every one stays for exactly two refreshes. */
    for (k = 1; k < 100; k += 7) {
        begin(2u);
        for (i = 0; i < MANY; i++) { work[i] = k; rest[i] = k / 2; }
        play(MANY, work, rest, 1);
        CHECK(even(MANY, 2) == 0);
        CHECK(S.pace.lost == 0u);
        CHECK(S.pace.stayed[1] == MANY - 1 && S.pace.stayed[0] + S.pace.stayed[2] + S.pace.stayed[3] == 0u);
    }
    /* Uneven ones, 20 to 45 ms with a mean under 33: nearly all of it is absorbed. */
    begin(2u);
    srand(3);
    for (i = 0; i < MANY; i++) { work[i] = 80 + rand() % 90; rest[i] = 10 + rand() % 60; }
    play(MANY, work, rest, 1);
    late = even(MANY, 2);
    CHECK(late < MANY / 5);
    CHECK(S.pace.stayed[3] == 0u);
    printf("20 to 42 ms: %d of %d pictures stay for three refreshes\n", late, MANY);
    /* One long stop among quick ones: one picture stays longer, and then it is even again. */
    begin(2u);
    for (i = 0; i < MANY; i++) { work[i] = 90; rest[i] = 20; }
    work[300] = 4000;
    play(MANY, work, rest, 1);
    CHECK(even(MANY, 2) == 1 && S.pace.stayed[3] == 1u);
    /* Always 40 ms: two or three, never less, never four. */
    begin(2u);
    for (i = 0; i < MANY; i++) { work[i] = 160; rest[i] = 40; }
    play(MANY, work, rest, 1);
    late = even(MANY, 2);
    CHECK(late > MANY / 4 && late < MANY && S.pace.stayed[0] == 0u && S.pace.stayed[3] == 0u);
    /* Nobody waits (a measurement): the newest is shown, in order, and nothing tears. */
    begin(0u);
    for (i = 0; i < MANY; i++) { work[i] = 5 + rand() % 60; rest[i] = 1 + rand() % 30; }
    play(MANY, work, rest, 0);
    for (i = 1, k = 1; i < S.n; i++)
        k = k && S.shown[i] > S.shown[i - 1];
    CHECK(k && S.torn == 0 && S.n + (int)S.pace.lost == MANY && S.shown[S.n - 1] == MANY);
    CHECK(S.n < MANY);
    /* The system takes the screens away for a while: the game goes on after its time limit, and
     * afterwards the pictures are even again. */
    begin(2u);
    for (i = 0; i < MANY; i++) { work[i] = 60; rest[i] = 20; }
    play(100, work, rest, 1);
    S.deaf = 1;
    play(20, work, rest, 1);
    CHECK(S.torn == 0);
    S.deaf = 0;
    S.n = 0;
    S.pace.stayed[0] = 0u;
    play(100, work, rest, 1);
    CHECK(S.n >= 100 && S.torn == 0 && S.pace.stayed[0] == 0u);
    /* A sent picture that the system has not taken: nothing else is sent, no buffer reused. */
    begin(0u);
    i = pace_take(&S.pace);
    pace_ready(&S.pace, i);
    CHECK(pace_refresh(&S.pace, 0) == i);
    k = pace_take(&S.pace);
    pace_ready(&S.pace, k);
    CHECK(k != i && pace_refresh(&S.pace, 1) == -1 && pace_full(&S.pace));
    CHECK(pace_take(&S.pace) == k);       /* taken back */
    pace_ready(&S.pace, k);
    CHECK(pace_refresh(&S.pace, 0) == k);
    k = pace_take(&S.pace);
    CHECK(k != i && k != S.pace.sent && k != S.pace.seen);
    /* It never takes it: after half a second the pictures go on. */
    pace_ready(&S.pace, k);
    for (i = 1; i < 1000 && pace_refresh(&S.pace, 1) < 0; i++) { }
    CHECK(i == PACE_STUCK);
    /* The HOME menu was up: the last picture sent is sent again, and its buffer is not written. */
    CHECK(pace_back(&S.pace) == k && S.pace.sent == -1);
    i = pace_take(&S.pace);
    CHECK(i != k);
    pace_ready(&S.pace, i);
    CHECK(pace_refresh(&S.pace, 0) == i);

    printf("pace_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
