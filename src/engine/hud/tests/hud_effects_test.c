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
    check(Hud_NetEffectsProvider.sound_start == NULL &&
          Hud_NetEffectsProvider.sound_stop == NULL &&
          Hud_NetEffectsProvider.particle == NULL &&
          Hud_NetEffectsProvider.score == NULL &&
          Hud_NetEffectsProvider.welcome == NULL &&
          Hud_NetEffectsProvider.playerinfo == NULL &&
          Hud_NetEffectsProvider.activepulse == NULL,
          "provider leaves sound / particle / score / welcome / playerinfo / activepulse NULL");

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
          out.particle == NULL,
          "combine preserves the audio slots and installs the HUD slots");
    Hud_Effects_CombineProvider(NULL, &out);
    check(out.sound_start == NULL && out.text == Hud_NetEffectsProvider.text,
          "combine with no base installs the HUD slots only");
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
    printf("\nhud_effects tests: %d checks, %d failures — %s\n",
           checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
