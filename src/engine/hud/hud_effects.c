/*
 * hud_effects.c — host consumer for the pinned non-sound §7 effects.
 *
 * Reproduces the retail TEXT centreprint/chat rings and channel routing (pinned)
 * and stores transition / newlevel map names (no runtime map-load path in the
 * port). The alt print (channel 2) is a disclosed seam, not a reproduced ring.
 * See hud_effects.h for the full evidence record and what is pinned vs deferred.
 *
 * Self-contained like the rest of the HUD lane: hand-rolled bounded copies, no
 * libc, no engine calls. The only cross-lane dependency is the net_effects.h
 * provider types (the seam this file plugs into).
 */
#include "hud_effects.h"

#include <stddef.h>

/* ---- bounded copy (no libc) --------------------------------------------- */
/* Copy at most `cap` source bytes into dst (size cap+1) and NUL-terminate. */
static void fx_copy(char *dst, int cap, const char *src)
{
    int i = 0;
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    while (i < cap && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

/* ---- centreprint ring (FUN_00421150: 5 slots, 23-char cap) -------------- */
static Hud_CenterprintLine g_cp[HUD_CENTERPRINT_SLOTS];
static int                 g_cp_head;   /* index of the oldest line */
static int                 g_cp_count;

void Hud_Effects_PushCenterprint(const char *text, float time, int flags)
{
    int idx;

    if (g_cp_count < HUD_CENTERPRINT_SLOTS) {
        idx = (g_cp_head + g_cp_count) % HUD_CENTERPRINT_SLOTS;
        g_cp_count++;
    } else {
        idx = g_cp_head;                       /* full: overwrite oldest */
        g_cp_head = (g_cp_head + 1) % HUD_CENTERPRINT_SLOTS;
    }
    fx_copy(g_cp[idx].text, HUD_CENTERPRINT_CAP, text);
    g_cp[idx].time  = time;
    g_cp[idx].flags = flags;
}

int Hud_Effects_CenterprintCount(void)
{
    return g_cp_count;
}

const Hud_CenterprintLine *Hud_Effects_CenterprintLine(int index)
{
    if (index < 0 || index >= g_cp_count)
        return NULL;
    return &g_cp[(g_cp_head + index) % HUD_CENTERPRINT_SLOTS];
}

/* ---- chat ring (FUN_0041f340: 50-slot circular, 30-char cap) ------------ */
static Hud_ChatLine g_chat[HUD_CHAT_SLOTS];
static int          g_chat_head;
static int          g_chat_count;

void Hud_Effects_PushChat(const char *text, int flags)
{
    int idx;

    if (g_chat_count < HUD_CHAT_SLOTS) {
        idx = (g_chat_head + g_chat_count) % HUD_CHAT_SLOTS;
        g_chat_count++;
    } else {
        idx = g_chat_head;                     /* full: overwrite oldest */
        g_chat_head = (g_chat_head + 1) % HUD_CHAT_SLOTS;
    }
    fx_copy(g_chat[idx].text, HUD_CHAT_CAP, text);
    g_chat[idx].flags = flags;
}

int Hud_Effects_ChatCount(void)
{
    return g_chat_count;
}

const Hud_ChatLine *Hud_Effects_ChatLine(int index)
{
    if (index < 0 || index >= g_chat_count)
        return NULL;
    return &g_chat[(g_chat_head + index) % HUD_CHAT_SLOTS];
}

/* ---- alt seam (channel 2's FUN_0041f400): recorded, not reproduced ------ */
static int  g_alt_count;
static char g_alt_text[HUD_EFFECTS_SEAM_CAP];
static int  g_alt_flags;

static void fx_record_alt(const char *text, int flags)
{
    fx_copy(g_alt_text, HUD_EFFECTS_SEAM_CAP - 1, text);
    g_alt_flags = flags;
    g_alt_count++;
}

int         Hud_Effects_AltCount(void)      { return g_alt_count; }
const char *Hud_Effects_LastAltText(void)   { return g_alt_text; }
int         Hud_Effects_LastAltFlags(void)  { return g_alt_flags; }

/* ---- transition / newlevel store (no runtime map load) ------------------ */
static int    g_has_transition;
static char   g_transition_map[HUD_EFFECTS_SEAM_CAP];
static int    g_has_newlevel;
static char   g_newlevel_map[HUD_EFFECTS_SEAM_CAP];
static int32_t g_newlevel_args[3];

int         Hud_Effects_HasTransition(void) { return g_has_transition; }
const char *Hud_Effects_TransitionMap(void) { return g_transition_map; }
int         Hud_Effects_HasNewLevel(void)   { return g_has_newlevel; }
const char *Hud_Effects_NewLevelMap(void)   { return g_newlevel_map; }

void Hud_Effects_NewLevelArgs(int32_t out[3])
{
    if (out == NULL)
        return;
    out[0] = g_newlevel_args[0];
    out[1] = g_newlevel_args[1];
    out[2] = g_newlevel_args[2];
}

/* ---- channel router (decomp 23838-23851) -------------------------------- */
void Hud_Effects_RouteText(int32_t channel, const char *text, float time, int flags)
{
    switch (channel) {
    case NET_TEXT_CHANNEL_CENTER_CHAT:        /* 1: centerprint + chat */
        Hud_Effects_PushCenterprint(text, time, flags);
        Hud_Effects_PushChat(text, flags);
        break;
    case NET_TEXT_CHANNEL_CENTER_ALT:         /* 2: centerprint + alt (seam) */
        Hud_Effects_PushCenterprint(text, time, flags);
        fx_record_alt(text, flags);
        break;
    case NET_TEXT_CHANNEL_CHAT:               /* 4: chat only */
        Hud_Effects_PushChat(text, flags);
        break;
    default:                                  /* 0 / else: centerprint only */
        Hud_Effects_PushCenterprint(text, time, flags);
        break;
    }
}

/* ---- reset -------------------------------------------------------------- */
void Hud_Effects_CombineProvider(const struct NetEffectsProvider *base,
                                 struct NetEffectsProvider *out)
{
    NetEffectsProvider zero = { 0 };
    if (out == NULL)
        return;
    *out = (base != NULL) ? *base : zero;
    out->text       = Hud_NetEffectsProvider.text;
    out->transition = Hud_NetEffectsProvider.transition;
    out->newlevel   = Hud_NetEffectsProvider.newlevel;
}

void Hud_Effects_Reset(void)
{
    int i;

    g_cp_count = 0;
    g_cp_head  = 0;
    for (i = 0; i < HUD_CENTERPRINT_SLOTS; i++) {
        g_cp[i].text[0] = '\0';
        g_cp[i].time    = 0.0f;
        g_cp[i].flags   = 0;
    }
    g_chat_count = 0;
    g_chat_head  = 0;
    for (i = 0; i < HUD_CHAT_SLOTS; i++) {
        g_chat[i].text[0] = '\0';
        g_chat[i].flags   = 0;
    }
    g_alt_count = 0;
    g_alt_text[0] = '\0';
    g_alt_flags = 0;
    g_has_transition = 0;
    g_transition_map[0] = '\0';
    g_has_newlevel = 0;
    g_newlevel_map[0] = '\0';
    g_newlevel_args[0] = g_newlevel_args[1] = g_newlevel_args[2] = 0;
}

/* ---- provider callbacks ------------------------------------------------- */
static void fx_text(void *ctx, const NetTextEvent *ev)
{
    (void)ctx;
    if (ev == NULL)
        return;
    Hud_Effects_RouteText(ev->channel, ev->text, ev->time, ev->flags);
}

static void fx_transition(void *ctx, const char *map)
{
    (void)ctx;
    /* No pinned runtime changelevel entry: store the map name, disclose no load. */
    fx_copy(g_transition_map, HUD_EFFECTS_SEAM_CAP - 1, map);
    g_has_transition = 1;
}

static void fx_newlevel(void *ctx, const NetNewLevelEvent *ev)
{
    (void)ctx;
    if (ev == NULL)
        return;
    g_newlevel_args[0] = ev->args[0];
    g_newlevel_args[1] = ev->args[1];
    g_newlevel_args[2] = ev->args[2];
    fx_copy(g_newlevel_map, HUD_EFFECTS_SEAM_CAP - 1, ev->map);
    g_has_newlevel = 1;
}

const NetEffectsProvider Hud_NetEffectsProvider = {
    .text       = fx_text,
    .transition = fx_transition,
    .newlevel   = fx_newlevel
    /* sound_start / sound_stop: the audio lane (audio/net_effects_audio.c).
     * particle / score / welcome / playerinfo / activepulse: NULL — not pinned,
     * not cheap; the drain consumes them without invoking anything. */
};
