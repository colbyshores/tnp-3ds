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

/* ---- PARTICLE store (0x26): parsed requests, drop-oldest ring ------------- */
static Hud_ParticleLine g_part[HUD_EFFECTS_PARTICLE_RING];
static int              g_part_head;
static int              g_part_count;

void Hud_Effects_PushParticle(const NetParticleEvent *ev)
{
    Hud_ParticleLine *slot;
    int idx, j;

    if (ev == NULL)
        return;
    if (g_part_count < HUD_EFFECTS_PARTICLE_RING) {
        idx = (g_part_head + g_part_count) % HUD_EFFECTS_PARTICLE_RING;
        g_part_count++;
    } else {
        idx = g_part_head;                       /* full: overwrite oldest */
        g_part_head = (g_part_head + 1) % HUD_EFFECTS_PARTICLE_RING;
    }
    slot = &g_part[idx];
    slot->type0     = ev->type0;
    slot->type1     = ev->type1;
    slot->pos[0]    = ev->pos[0];
    slot->pos[1]    = ev->pos[1];
    slot->pos[2]    = ev->pos[2];
    slot->f         = ev->f;
    slot->extraKind = ev->extraKind;
    for (j = 0; j < 3; j++)
        slot->extra[j] = ev->extra[j];
}

int Hud_Effects_ParticleCount(void)
{
    return g_part_count;
}

const Hud_ParticleLine *Hud_Effects_ParticleLine(int index)
{
    if (index < 0 || index >= g_part_count)
        return NULL;
    return &g_part[(g_part_head + index) % HUD_EFFECTS_PARTICLE_RING];
}

/* ---- SCORE store (0x2c): bounded table keyed by wire playerId ------------- */
static Hud_ScoreEntry g_score[HUD_SCORE_MAX];

int Hud_Effects_SetScore(int32_t playerId, int32_t score)
{
    int i, free_slot = -1;

    for (i = 0; i < HUD_SCORE_MAX; i++) {
        if (g_score[i].inUse && g_score[i].playerId == playerId) {
            g_score[i].score = score;            /* update existing id */
            return 1;
        }
        if (!g_score[i].inUse && free_slot < 0)
            free_slot = i;
    }
    if (free_slot < 0)
        return 0;                                /* table full: disclosed reject */
    g_score[free_slot].inUse    = 1;
    g_score[free_slot].playerId = playerId;
    g_score[free_slot].score    = score;
    return 1;
}

int Hud_Effects_HasScore(int32_t playerId)
{
    int i;
    for (i = 0; i < HUD_SCORE_MAX; i++)
        if (g_score[i].inUse && g_score[i].playerId == playerId)
            return 1;
    return 0;
}

int32_t Hud_Effects_ScoreFor(int32_t playerId)
{
    int i;
    for (i = 0; i < HUD_SCORE_MAX; i++)
        if (g_score[i].inUse && g_score[i].playerId == playerId)
            return g_score[i].score;
    return 0;
}

int Hud_Effects_ScoreCount(void)
{
    int i, n = 0;
    for (i = 0; i < HUD_SCORE_MAX; i++)
        if (g_score[i].inUse)
            n++;
    return n;
}

const Hud_ScoreEntry *Hud_Effects_ScoreEntry(int index)
{
    int i, n = 0;
    if (index < 0)
        return NULL;
    for (i = 0; i < HUD_SCORE_MAX; i++) {
        if (!g_score[i].inUse)
            continue;
        if (n == index)
            return &g_score[i];
        n++;
    }
    return NULL;
}

/* ---- WELCOME (0x22) / PLAYERINFO (0x31) notifications --------------------- */
static int     g_welcome_seen;
static int32_t g_welcome_header;
static int     g_welcome_count;
static int     g_playerinfo_seen;
static int     g_playerinfo_count;
static int     g_playerinfo_n2;

int     Hud_Effects_HasWelcome(void)      { return g_welcome_seen; }
int32_t Hud_Effects_WelcomeHeader(void)   { return g_welcome_header; }
int     Hud_Effects_WelcomeCount(void)    { return g_welcome_count; }
int     Hud_Effects_HasPlayerInfo(void)   { return g_playerinfo_seen; }
int     Hud_Effects_PlayerInfoCount(void) { return g_playerinfo_count; }
int     Hud_Effects_PlayerInfoN2(void)    { return g_playerinfo_n2; }

/* ---- ACTIVEPULSE (0x36): raw 0x48-byte block + pinned LSB-first bit test -- */
static int    g_activepulse_seen;
static uint8_t g_activepulse[NET_DISPATCH_ACTIVEPULSE_BYTES];

int Hud_Effects_HasActivePulse(void) { return g_activepulse_seen; }

int Hud_Effects_ActivePulseByte(int index)
{
    if (index < 0 || index >= NET_DISPATCH_ACTIVEPULSE_BYTES)
        return -1;
    return (int)g_activepulse[index];
}

/*
 * The retail NET_BitTest @ 0x42c2f0 uses the pinned LSB-first mask table
 * DAT_004efd78 = {01,02,04,08,10,20,40,80} (netcode-audit.md §1): byte
 * index>>3, mask 1<<(index&7). Returns the bit, or -1 outside the block.
 */
int Hud_Effects_ActivePulseBit(int index)
{
    if (index < 0 || index >= NET_DISPATCH_ACTIVEPULSE_BYTES * 8)
        return -1;
    return (g_activepulse[index >> 3] >> (index & 7)) & 1;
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
    out->text        = Hud_NetEffectsProvider.text;
    out->transition  = Hud_NetEffectsProvider.transition;
    out->newlevel    = Hud_NetEffectsProvider.newlevel;
    out->particle    = Hud_NetEffectsProvider.particle;
    out->score       = Hud_NetEffectsProvider.score;
    out->welcome     = Hud_NetEffectsProvider.welcome;
    out->playerinfo  = Hud_NetEffectsProvider.playerinfo;
    out->activepulse = Hud_NetEffectsProvider.activepulse;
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

    g_part_count = 0;
    g_part_head  = 0;

    for (i = 0; i < HUD_SCORE_MAX; i++) {
        g_score[i].inUse    = 0;
        g_score[i].playerId = 0;
        g_score[i].score    = 0;
    }

    g_welcome_seen   = 0;
    g_welcome_header = 0;
    g_welcome_count  = 0;
    g_playerinfo_seen  = 0;
    g_playerinfo_count = 0;
    g_playerinfo_n2    = 0;

    g_activepulse_seen = 0;
    for (i = 0; i < NET_DISPATCH_ACTIVEPULSE_BYTES; i++)
        g_activepulse[i] = 0;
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

static void fx_particle(void *ctx, const NetParticleEvent *ev)
{
    (void)ctx;
    /* Store the parsed request; the retail spawner (FX_DispatchEffect) is not
     * ported and the scene has no particle container — see the file header. */
    Hud_Effects_PushParticle(ev);
}

static void fx_score(void *ctx, const NetScoreEvent *ev)
{
    (void)ctx;
    if (ev == NULL)
        return;
    Hud_Effects_SetScore(ev->playerId, ev->score);
}

static void fx_welcome(void *ctx, int32_t header, int playerCount)
{
    (void)ctx;
    /* Notification only: the per-player list stays on NetDispatch.welcome*. */
    g_welcome_header = header;
    g_welcome_count  = playerCount;
    g_welcome_seen   = 1;
}

static void fx_playerinfo(void *ctx, int count, int n2)
{
    (void)ctx;
    /* Notification only: the per-player lists stay on NetDispatch.playerInfo*. */
    g_playerinfo_count = count;
    g_playerinfo_n2    = n2;
    g_playerinfo_seen  = 1;
}

static void fx_activepulse(void *ctx, const uint8_t *raw, int len)
{
    int i, n;
    (void)ctx;
    /* Store the raw block; the retail render-record reset is not ported. */
    n = (len < NET_DISPATCH_ACTIVEPULSE_BYTES) ? len : NET_DISPATCH_ACTIVEPULSE_BYTES;
    if (n < 0)
        n = 0;
    for (i = 0; i < n; i++)
        g_activepulse[i] = raw[i];
    for (; i < NET_DISPATCH_ACTIVEPULSE_BYTES; i++)
        g_activepulse[i] = 0;
    g_activepulse_seen = 1;
}

const NetEffectsProvider Hud_NetEffectsProvider = {
    .text        = fx_text,
    .transition  = fx_transition,
    .newlevel    = fx_newlevel,
    .particle    = fx_particle,
    .score       = fx_score,
    .welcome     = fx_welcome,
    .playerinfo  = fx_playerinfo,
    .activepulse = fx_activepulse
    /* sound_start / sound_stop: the audio lane (audio/net_effects_audio.c). */
};
