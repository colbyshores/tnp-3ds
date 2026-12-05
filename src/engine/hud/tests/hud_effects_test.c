/*
 * hud_effects_test.c — the host §7 non-sound effects provider (hud_effects.c).
 *
 * Drives the pinned TEXT channel router and the transition / newlevel store
 * directly (the same entry points NetEffects_Drain reaches through the provider),
 * and checks the provider slot layout. No net link: the seam routing itself is
 * covered by net/tests/net_effects_test.c; this harness owns the HUD-side rings.
 *
 * Pinned behaviour under test (decomp 23838-23851 / FUN_00421150 / FUN_0041f340):
 *   channel 0 -> centerprint only; 1 -> centerprint + chat; 2 -> centerprint +
 *   alt seam; 4 -> chat only. centerprint 5 slots / 23-char cap, chat 50 slots /
 *   30-char cap, both drop-oldest. Transition / newlevel store the map (no load).
 */
#include "hud_effects.h"

#include <stdio.h>
#include <string.h>

static int checks, failures;

static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

static int text_eq(const char *a, const char *b) { return strcmp(a, b) == 0; }

/* ---- channel routing ---------------------------------------------------- */

static void test_channel_routing(void)
{
    Hud_Effects_Reset();
    Hud_Effects_RouteText(NET_TEXT_CHANNEL_CENTER, "center", 2.0f, 0x11);
    check(Hud_Effects_CenterprintCount() == 1 && Hud_Effects_ChatCount() == 0 &&
          Hud_Effects_AltCount() == 0,
          "channel 0 (else) -> centerprint only");
    {
        const Hud_CenterprintLine *c = Hud_Effects_CenterprintLine(0);
        check(c != NULL && text_eq(c->text, "center") && c->time == 2.0f &&
              c->flags == 0x11, "channel 0 centerprint carries text/time/flags");
    }

    Hud_Effects_Reset();
    Hud_Effects_RouteText(NET_TEXT_CHANNEL_CENTER_CHAT, "both", 1.0f, 0x22);
    check(Hud_Effects_CenterprintCount() == 1 && Hud_Effects_ChatCount() == 1 &&
          Hud_Effects_AltCount() == 0,
          "channel 1 -> centerprint + chat");
    {
        const Hud_ChatLine *ch = Hud_Effects_ChatLine(0);
        check(ch != NULL && text_eq(ch->text, "both") && ch->flags == 0x22,
              "channel 1 chat carries text/flags");
    }

    Hud_Effects_Reset();
    Hud_Effects_RouteText(NET_TEXT_CHANNEL_CENTER_ALT, "alt", 3.0f, 0x33);
    check(Hud_Effects_CenterprintCount() == 1 && Hud_Effects_ChatCount() == 0 &&
          Hud_Effects_AltCount() == 1,
          "channel 2 -> centerprint + alt seam (no chat)");
    check(text_eq(Hud_Effects_LastAltText(), "alt") &&
          Hud_Effects_LastAltFlags() == 0x33,
          "channel 2 alt seam records text/flags");

    Hud_Effects_Reset();
    Hud_Effects_RouteText(NET_TEXT_CHANNEL_CHAT, "chat", 0.0f, 0x44);
    check(Hud_Effects_CenterprintCount() == 0 && Hud_Effects_ChatCount() == 1 &&
          Hud_Effects_AltCount() == 0,
          "channel 4 -> chat only");

    /* an out-of-set channel value takes the else arm (centerprint only). */
    Hud_Effects_Reset();
    Hud_Effects_RouteText(7, "odd", 0.0f, 0);
    check(Hud_Effects_CenterprintCount() == 1 && Hud_Effects_ChatCount() == 0 &&
          Hud_Effects_AltCount() == 0,
          "unknown channel value takes the else arm");
}

/* ---- caps --------------------------------------------------------------- */

static void test_caps(void)
{
    char big[64];
    int  i;
    for (i = 0; i < 63; i++) big[i] = (char)('a' + (i % 26));
    big[63] = '\0';                          /* 63 chars, longer than both caps */

    Hud_Effects_Reset();
    Hud_Effects_RouteText(NET_TEXT_CHANNEL_CENTER, big, 0.0f, 0);
    {
        const Hud_CenterprintLine *c = Hud_Effects_CenterprintLine(0);
        check(c != NULL && (int)strlen(c->text) == HUD_CENTERPRINT_CAP,
              "centerprint truncates to 23 chars");
        check(c != NULL && c->text[HUD_CENTERPRINT_CAP] == '\0',
              "centerprint NUL-terminates at the cap");
    }

    Hud_Effects_Reset();
    Hud_Effects_RouteText(NET_TEXT_CHANNEL_CHAT, big, 0.0f, 0);
    {
        const Hud_ChatLine *ch = Hud_Effects_ChatLine(0);
        check(ch != NULL && (int)strlen(ch->text) == HUD_CHAT_CAP,
              "chat truncates to 30 chars");
        check(ch != NULL && ch->text[HUD_CHAT_CAP] == '\0',
              "chat NUL-terminates at the cap");
    }
}

/* ---- order / drop-oldest ------------------------------------------------ */

static void test_order(void)
{
    int i;
    char tag[8];

    /* centerprint: 7 pushes into a 5-slot ring -> oldest two dropped, the 3rd
     * pushed survives as the oldest line, newest last. */
    Hud_Effects_Reset();
    for (i = 0; i < 7; i++) {
        tag[0] = (char)('A' + i); tag[1] = '\0';
        Hud_Effects_RouteText(NET_TEXT_CHANNEL_CENTER, tag, 0.0f, i);
    }
    check(Hud_Effects_CenterprintCount() == HUD_CENTERPRINT_SLOTS,
          "centerprint ring capped at 5 after overflow");
    {
        const Hud_CenterprintLine *first = Hud_Effects_CenterprintLine(0);
        const Hud_CenterprintLine *last  = Hud_Effects_CenterprintLine(4);
        check(first != NULL && first->text[0] == 'C',
              "centerprint drop-oldest: oldest surviving is the 3rd pushed");
        check(last != NULL && last->text[0] == 'G',
              "centerprint newest line is the last pushed");
    }

    /* chat: 52 pushes into a 50-slot ring -> oldest two dropped, 3rd survives. */
    Hud_Effects_Reset();
    for (i = 0; i < 52; i++) {
        tag[0] = (char)('a' + (i % 26)); tag[1] = (char)('0' + (i / 26)); tag[2] = '\0';
        Hud_Effects_RouteText(NET_TEXT_CHANNEL_CHAT, tag, 0.0f, i);
    }
    check(Hud_Effects_ChatCount() == HUD_CHAT_SLOTS,
          "chat ring capped at 50 after overflow");
    {
        const Hud_ChatLine *first = Hud_Effects_ChatLine(0);
        const Hud_ChatLine *last  = Hud_Effects_ChatLine(HUD_CHAT_SLOTS - 1);
        check(first != NULL && first->flags == 2,
              "chat drop-oldest: oldest surviving is the 3rd pushed");
        check(last != NULL && last->flags == 51,
              "chat newest line is the last pushed");
    }
}

/* ---- transition / newlevel store ---------------------------------------- */

static void test_transition_newlevel(void)
{
    NetNewLevelEvent nl;
    int32_t args[3];

    Hud_Effects_Reset();
    check(Hud_Effects_HasTransition() == 0 && Hud_Effects_HasNewLevel() == 0,
          "no transition / newlevel before any event");

    Hud_NetEffectsProvider.transition(NULL, "COMPANY");
    check(Hud_Effects_HasTransition() == 1 && text_eq(Hud_Effects_TransitionMap(), "COMPANY"),
          "transition callback stores the map name (no load)");

    nl.args[0] = 1; nl.args[1] = 2; nl.args[2] = 3; nl.map = "DEATH";
    Hud_NetEffectsProvider.newlevel(NULL, &nl);
    Hud_Effects_NewLevelArgs(args);
    check(Hud_Effects_HasNewLevel() == 1 && text_eq(Hud_Effects_NewLevelMap(), "DEATH") &&
          args[0] == 1 && args[1] == 2 && args[2] == 3,
          "newlevel callback stores args + map (no load)");
}

/* ---- provider slot layout + NULL safety --------------------------------- */

static void test_provider_layout(void)
{
    check(Hud_NetEffectsProvider.text != NULL &&
          Hud_NetEffectsProvider.transition != NULL &&
          Hud_NetEffectsProvider.newlevel != NULL,
          "provider installs text / transition / newlevel");
    check(Hud_NetEffectsProvider.particle != NULL &&
          Hud_NetEffectsProvider.score != NULL &&
          Hud_NetEffectsProvider.welcome != NULL &&
          Hud_NetEffectsProvider.playerinfo != NULL &&
          Hud_NetEffectsProvider.activepulse != NULL,
          "provider installs particle / score / welcome / playerinfo / activepulse");
    check(Hud_NetEffectsProvider.sound_start == NULL &&
          Hud_NetEffectsProvider.sound_stop == NULL,
          "provider leaves the sound slots NULL (audio lane owns them)");

    /* the text callback routes through the same rings as the direct router. */
    Hud_Effects_Reset();
    {
        NetTextEvent ev;
        ev.time = 5.0f; ev.flags = 0x9; ev.channel = NET_TEXT_CHANNEL_CENTER_CHAT;
        ev.text = "via-provider";
        Hud_NetEffectsProvider.text(NULL, &ev);
        check(Hud_Effects_CenterprintCount() == 1 && Hud_Effects_ChatCount() == 1 &&
              text_eq(Hud_Effects_CenterprintLine(0)->text, "via-provider"),
              "provider text callback routes channel 1 into both rings");
    }

    /* NULL text / NULL event are safe (no crash, empty stored). */
    Hud_Effects_Reset();
    Hud_Effects_RouteText(NET_TEXT_CHANNEL_CENTER, NULL, 0.0f, 0);
    check(Hud_Effects_CenterprintCount() == 1 &&
          Hud_Effects_CenterprintLine(0)->text[0] == '\0',
          "NULL text routes as empty centerprint");
    Hud_NetEffectsProvider.text(NULL, NULL);
    check(1, "provider text callback tolerates a NULL event");
}

/* ---- reset -------------------------------------------------------------- */

static void test_reset(void)
{
    NetNewLevelEvent nl;
    Hud_Effects_Reset();
    nl.args[0] = nl.args[1] = nl.args[2] = 0; nl.map = "X";
    Hud_Effects_RouteText(NET_TEXT_CHANNEL_CENTER_CHAT, "x", 1.0f, 0);
    Hud_Effects_RouteText(NET_TEXT_CHANNEL_CENTER_ALT, "y", 1.0f, 0);
    Hud_NetEffectsProvider.transition(NULL, "Z");
    Hud_NetEffectsProvider.newlevel(NULL, &nl);
    Hud_Effects_Reset();
    check(Hud_Effects_CenterprintCount() == 0 && Hud_Effects_ChatCount() == 0 &&
          Hud_Effects_AltCount() == 0 && Hud_Effects_HasTransition() == 0 &&
          Hud_Effects_HasNewLevel() == 0,
          "reset clears every ring and store");
}

static void dummy_sound_start(void *ctx, const NetSoundStartEvent *ev)
{ (void)ctx; (void)ev; }
static void dummy_sound_stop(void *ctx, const NetSoundStopEvent *ev)
{ (void)ctx; (void)ev; }

static void test_combine(void)
{
    NetEffectsProvider base = { 0 };
    NetEffectsProvider out;
    base.sound_start = dummy_sound_start;
    base.sound_stop  = dummy_sound_stop;
    Hud_Effects_CombineProvider(&base, &out);
    check(out.sound_start == dummy_sound_start && out.sound_stop == dummy_sound_stop &&
          out.text == Hud_NetEffectsProvider.text &&
          out.transition == Hud_NetEffectsProvider.transition &&
          out.newlevel == Hud_NetEffectsProvider.newlevel &&
          out.particle == Hud_NetEffectsProvider.particle &&
          out.score == Hud_NetEffectsProvider.score &&
          out.welcome == Hud_NetEffectsProvider.welcome &&
          out.playerinfo == Hud_NetEffectsProvider.playerinfo &&
          out.activepulse == Hud_NetEffectsProvider.activepulse,
          "combine preserves the audio slots and installs every HUD slot");
    Hud_Effects_CombineProvider(NULL, &out);
    check(out.sound_start == NULL && out.text == Hud_NetEffectsProvider.text &&
          out.particle == Hud_NetEffectsProvider.particle,
          "combine with no base installs the HUD slots only");
}

/* ---- PARTICLE ring (0x26) ----------------------------------------------- */

static void fill_particle(NetParticleEvent *ev, int t0, int t1, float x,
                          int kind, float e0)
{
    int j;
    ev->type0 = t0; ev->type1 = t1;
    ev->pos[0] = x; ev->pos[1] = 0.0f; ev->pos[2] = 0.0f;
    ev->f = 0.0f;
    ev->extraKind = kind;
    for (j = 0; j < 3; j++) ev->extra[j] = 0.0f;
    ev->extra[0] = e0;
}

static void test_particle_ring(void)
{
    NetParticleEvent ev;
    int i;

    Hud_Effects_Reset();
    check(Hud_Effects_ParticleCount() == 0, "particle ring empty after reset");

    fill_particle(&ev, 0x00, 0x55, 11.0f, 1, 7.0f);
    Hud_NetEffectsProvider.particle(NULL, &ev);
    check(Hud_Effects_ParticleCount() == 1, "particle callback stores one request");
    {
        const Hud_ParticleLine *p = Hud_Effects_ParticleLine(0);
        check(p != NULL && p->type0 == 0x00 && p->type1 == 0x55 &&
              p->pos[0] == 11.0f && p->extraKind == 1 && p->extra[0] == 7.0f,
              "particle line carries the decoded fields");
    }

    /* overflow: RING+2 pushes into a RING-slot ring -> oldest two dropped, the
     * 3rd pushed survives as the oldest, newest is the last pushed. */
    Hud_Effects_Reset();
    for (i = 0; i < HUD_EFFECTS_PARTICLE_RING + 2; i++) {
        fill_particle(&ev, 0, 0, (float)i, 0, 0.0f);
        Hud_Effects_PushParticle(&ev);
    }
    check(Hud_Effects_ParticleCount() == HUD_EFFECTS_PARTICLE_RING,
          "particle ring capped at capacity after overflow");
    {
        const Hud_ParticleLine *first = Hud_Effects_ParticleLine(0);
        const Hud_ParticleLine *last =
            Hud_Effects_ParticleLine(HUD_EFFECTS_PARTICLE_RING - 1);
        check(first != NULL && first->pos[0] == 2.0f,
              "particle drop-oldest: oldest surviving is the 3rd pushed");
        check(last != NULL &&
              last->pos[0] == (float)(HUD_EFFECTS_PARTICLE_RING + 1),
              "particle newest line is the last pushed");
    }
    check(Hud_Effects_ParticleLine(-1) == NULL &&
          Hud_Effects_ParticleLine(HUD_EFFECTS_PARTICLE_RING) == NULL,
          "particle line out-of-range returns NULL");
    Hud_NetEffectsProvider.particle(NULL, NULL);
    check(1, "particle callback tolerates a NULL event");
}

/* ---- SCORE table (0x2c) ------------------------------------------------- */

static void test_score_table(void)
{
    int i;

    Hud_Effects_Reset();
    check(Hud_Effects_ScoreCount() == 0 && Hud_Effects_HasScore(5) == 0,
          "score table empty after reset");

    Hud_NetEffectsProvider.score(NULL, &(NetScoreEvent){5, 1234});
    check(Hud_Effects_HasScore(5) == 1 && Hud_Effects_ScoreFor(5) == 1234 &&
          Hud_Effects_ScoreCount() == 1,
          "score callback stores playerId -> score");

    /* update in place: same id, new value, count unchanged. */
    Hud_Effects_SetScore(5, 999);
    check(Hud_Effects_ScoreFor(5) == 999 && Hud_Effects_ScoreCount() == 1,
          "SetScore updates an existing playerId in place");

    /* fill to capacity with distinct ids, then one more is rejected. */
    Hud_Effects_Reset();
    for (i = 0; i < HUD_SCORE_MAX; i++)
        check(Hud_Effects_SetScore(i, i * 10) == 1, "score slot claimed");
    check(Hud_Effects_ScoreCount() == HUD_SCORE_MAX, "score table full at 33");
    check(Hud_Effects_SetScore(9999, 1) == 0 && Hud_Effects_ScoreCount() == HUD_SCORE_MAX,
          "score table rejects a new id when full (disclosed)");
    check(Hud_Effects_SetScore(7, 777) == 1 && Hud_Effects_ScoreFor(7) == 777,
          "existing id still updatable when table is full");
    {
        const Hud_ScoreEntry *e = Hud_Effects_ScoreEntry(0);
        check(e != NULL && e->inUse && e->playerId == 0 && e->score == 0,
              "ScoreEntry(0) is the first tracked entry");
        check(Hud_Effects_ScoreEntry(HUD_SCORE_MAX) == NULL,
              "ScoreEntry out-of-range returns NULL");
    }
    Hud_NetEffectsProvider.score(NULL, NULL);
    check(1, "score callback tolerates a NULL event");
}

/* ---- WELCOME / PLAYERINFO notifications --------------------------------- */

static void test_welcome_playerinfo(void)
{
    Hud_Effects_Reset();
    check(Hud_Effects_HasWelcome() == 0 && Hud_Effects_HasPlayerInfo() == 0,
          "no welcome / playerinfo before any event");

    Hud_NetEffectsProvider.welcome(NULL, 0x77, 4);
    check(Hud_Effects_HasWelcome() == 1 && Hud_Effects_WelcomeHeader() == 0x77 &&
          Hud_Effects_WelcomeCount() == 4,
          "welcome callback records header + count (list stays on NetDispatch)");

    Hud_NetEffectsProvider.playerinfo(NULL, 2, 1);
    check(Hud_Effects_HasPlayerInfo() == 1 && Hud_Effects_PlayerInfoCount() == 2 &&
          Hud_Effects_PlayerInfoN2() == 1,
          "playerinfo callback records count + n2 (lists stay on NetDispatch)");
}

/* ---- ACTIVEPULSE (0x36) ------------------------------------------------- */

static void test_activepulse(void)
{
    uint8_t block[NET_DISPATCH_ACTIVEPULSE_BYTES];
    int i;

    Hud_Effects_Reset();
    check(Hud_Effects_HasActivePulse() == 0, "no activepulse before any event");

    for (i = 0; i < NET_DISPATCH_ACTIVEPULSE_BYTES; i++) block[i] = 0;
    block[0] = 0x01;                 /* bit 0 set (LSB-first) */
    block[0] |= 0x80;                /* bit 7 set */
    block[1] = 0x01;                 /* bit 8 set */
    Hud_NetEffectsProvider.activepulse(NULL, block, NET_DISPATCH_ACTIVEPULSE_BYTES);
    check(Hud_Effects_HasActivePulse() == 1, "activepulse callback stores the block");
    check(Hud_Effects_ActivePulseBit(0) == 1 && Hud_Effects_ActivePulseBit(1) == 0 &&
          Hud_Effects_ActivePulseBit(7) == 1 && Hud_Effects_ActivePulseBit(8) == 1,
          "ActivePulseBit reproduces the LSB-first NET_BitTest convention");
    check(Hud_Effects_ActivePulseByte(0) == 0x81 && Hud_Effects_ActivePulseByte(1) == 0x01,
          "ActivePulseByte returns the stored raw byte");
    check(Hud_Effects_ActivePulseByte(NET_DISPATCH_ACTIVEPULSE_BYTES) == -1 &&
          Hud_Effects_ActivePulseBit(NET_DISPATCH_ACTIVEPULSE_BYTES * 8) == -1,
          "activepulse accessors reject out-of-range indices");
}

/* ---- reset clears the new state ----------------------------------------- */

static void test_new_state_reset(void)
{
    uint8_t block[NET_DISPATCH_ACTIVEPULSE_BYTES];
    int i;
    NetParticleEvent pe;

    Hud_Effects_Reset();
    fill_particle(&pe, 1, 2, 3.0f, 0, 0.0f);
    Hud_Effects_PushParticle(&pe);
    Hud_Effects_SetScore(1, 50);
    Hud_NetEffectsProvider.welcome(NULL, 1, 1);
    Hud_NetEffectsProvider.playerinfo(NULL, 1, 1);
    for (i = 0; i < NET_DISPATCH_ACTIVEPULSE_BYTES; i++) block[i] = 0xff;
    Hud_NetEffectsProvider.activepulse(NULL, block, NET_DISPATCH_ACTIVEPULSE_BYTES);

    Hud_Effects_Reset();
    check(Hud_Effects_ParticleCount() == 0 && Hud_Effects_ScoreCount() == 0 &&
          Hud_Effects_HasWelcome() == 0 && Hud_Effects_HasPlayerInfo() == 0 &&
          Hud_Effects_HasActivePulse() == 0 && Hud_Effects_ActivePulseByte(0) == 0,
          "reset clears particle / score / welcome / playerinfo / activepulse");
}

int main(void)
{
    printf("hud_effects_test:\n");
    test_channel_routing();
    test_caps();
    test_order();
    test_transition_newlevel();
    test_provider_layout();
    test_reset();
    test_combine();
    test_particle_ring();
    test_score_table();
    test_welcome_playerinfo();
    test_activepulse();
    test_new_state_reset();
    printf("\nhud_effects tests: %d checks, %d failures — %s\n",
           checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
