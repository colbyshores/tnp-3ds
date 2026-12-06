/*
 * hud_effects.c — host consumer for the pinned non-sound §7 effects.
 *
 * Reproduces the retail TEXT centreprint/chat rings and channel routing (pinned)
 * and stores transition / newlevel map names (no runtime map-load path in the
 * port). The chat read cursor / display window (FUN_0041f340 27311-27317 +
 * FUN_00420b50 28629-28650) and the ALT chunked ring (FUN_0041f400
 * 27331-27391) are reproduced here; see hud_effects.h for the full evidence
 * record and what is pinned vs deferred.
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
/*
 * The slot indices here match the retail notebuffer slots: push k (0-based)
 * writes slot k % 50 in both models, so the read cursor below indexes the same
 * slots the retail read cursor DAT_005258bc would.
 */
static Hud_ChatLine g_chat[HUD_CHAT_SLOTS];
static int          g_chat_head;
static int          g_chat_count;
static int          g_chat_read;   /* retail DAT_005258bc (mod 50) */

void Hud_Effects_PushChat(const char *text, int flags)
{
    int idx, write;

    if (g_chat_count < HUD_CHAT_SLOTS) {
        idx = (g_chat_head + g_chat_count) % HUD_CHAT_SLOTS;
        g_chat_count++;
    } else {
        idx = g_chat_head;                     /* full: overwrite oldest */
        g_chat_head = (g_chat_head + 1) % HUD_CHAT_SLOTS;
    }
    fx_copy(g_chat[idx].text, HUD_CHAT_CAP, text);
    g_chat[idx].flags = flags;

    /*
     * Retail read-cursor maintenance (FUN_0041f340 27311-27317): the write
     * cursor advances mod 50, then if (read + 0x12) % 50 < write the read
     * cursor is pushed to (write + 0x20) % 50 — keeping the newest 18 entries
     * in the window. Reproduced verbatim, including the retail consequence that
     * once the write cursor wraps past the read cursor the mod-based test stops
     * firing and the cursor stays at 31 (the retail scroll keys, decomp
     * 26819-26850, are the only other writer and are console-input state that
     * is not ported here).
     */
    write = (g_chat_head + g_chat_count) % HUD_CHAT_SLOTS;
    if ((g_chat_read + HUD_CHAT_WINDOW) % HUD_CHAT_SLOTS < write)
        g_chat_read = (write + (HUD_CHAT_SLOTS - HUD_CHAT_WINDOW)) % HUD_CHAT_SLOTS;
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

int Hud_Effects_ChatReadCursor(void)
{
    return g_chat_read;
}

int Hud_Effects_ChatWindowCount(void)
{
    int avail = HUD_CHAT_SLOTS - g_chat_read;   /* linear run, no wrap (28634) */
    return (avail < HUD_CHAT_DISPLAY_SLOTS) ? avail : HUD_CHAT_DISPLAY_SLOTS;
}

const Hud_ChatLine *Hud_Effects_ChatWindowLine(int index)
{
    int slot, pos;

    if (index < 0 || index >= Hud_Effects_ChatWindowCount())
        return NULL;
    slot = g_chat_read + index;
    pos  = (slot - g_chat_head + HUD_CHAT_SLOTS) % HUD_CHAT_SLOTS;
    if (pos >= g_chat_count)
        return NULL;          /* never written: retail slot holds empty init bytes */
    return &g_chat[slot];
}

/* ---- alt chunked ring (channel 2's FUN_0041f400, decomp 27331-27391) ----- */
/*
 * Reproduces the retail talkbuffer: 50 slots x 31 bytes, a message split into
 * chunks of at most 31 bytes, each chunk landing in slot (write % 50) after the
 * slot's old bytes are shifted one slot forward (27363-27369). The write cursor
 * is FREE-RUNNING like retail DAT_00525864 (stored un-modded, modded only on
 * use); the read cursor is mod 50 like DAT_00525428 and is pushed to
 * (write + 0x20) % 50 whenever read + 0x12 < write (27385-27388). Chunk bytes
 * are copied verbatim without clearing the rest of the slot — retail leaves the
 * shifted stale bytes there and the display stops at the first NUL.
 */
static char     g_alt_ring[HUD_ALT_SLOTS][HUD_ALT_CHUNK];
static unsigned g_alt_write;   /* retail DAT_00525864 (free-running) */
static int      g_alt_read;    /* retail DAT_00525428 (mod 50) */

/* Raw-request record kept beside the ring for the §7 seam consumers. */
static int  g_alt_count;
static char g_alt_text[HUD_EFFECTS_SEAM_CAP];
static int  g_alt_flags;

static void fx_record_alt(const char *text, int flags)
{
    fx_copy(g_alt_text, HUD_EFFECTS_SEAM_CAP - 1, text);
    g_alt_flags = flags;
    g_alt_count++;
}

void Hud_Effects_PushAlt(const char *text)
{
    int len = 0;
    const char *src = text;

    if (src == NULL)
        src = "";                    /* router contract: NULL text = empty */
    while (*src != '\0') { len++; src++; }
    src = text;
    while (len > 0) {
        int chunk = (len > HUD_ALT_CHUNK - 1) ? HUD_ALT_CHUNK : len; /* 0x1e < len -> 0x1f */
        int s = (int)(g_alt_write % (unsigned)HUD_ALT_SLOTS);
        int t = (s + 1) % HUD_ALT_SLOTS;
        int i;

        for (i = 0; i < HUD_ALT_CHUNK; i++)    /* retail shift: slot s -> slot s+1 */
            g_alt_ring[t][i] = g_alt_ring[s][i];
        for (i = 0; i < chunk; i++)            /* chunk bytes, no slot clear */
            g_alt_ring[s][i] = src[i];

        g_alt_write++;
        src  += chunk;
        len  -= chunk;
    }
    if ((unsigned)(g_alt_read + HUD_ALT_WINDOW) < g_alt_write)
        g_alt_read = (int)((g_alt_write + (unsigned)(HUD_ALT_SLOTS - HUD_ALT_WINDOW))
                           % (unsigned)HUD_ALT_SLOTS);
}

int Hud_Effects_AltWindowCount(void)
{
    return HUD_ALT_DISPLAY_SLOTS;   /* retail draws 19 slots unconditionally */
}

int Hud_Effects_AltWindowLine(int index, char *out, int outSize)
{
    int slot, i;

    if (index < 0 || index >= HUD_ALT_DISPLAY_SLOTS || out == NULL
        || outSize < HUD_ALT_CHUNK + 1)
        return 0;
    slot = (g_alt_read + index) % HUD_ALT_SLOTS;   /* display wraps (28715) */
    for (i = 0; i < HUD_ALT_CHUNK; i++)
        out[i] = g_alt_ring[slot][i];
    out[HUD_ALT_CHUNK] = '\0';                     /* retail local_20[31] = 0 */
    return 1;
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
    case NET_TEXT_CHANNEL_CENTER_ALT:         /* 2: centerprint + alt ring */
        Hud_Effects_PushCenterprint(text, time, flags);
        Hud_Effects_PushAlt(text);             /* chunked ring (FUN_0041f400) */
        fx_record_alt(text, flags);            /* raw-request record */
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
    g_chat_read  = 0;
    for (i = 0; i < HUD_CHAT_SLOTS; i++) {
        g_chat[i].text[0] = '\0';
        g_chat[i].flags   = 0xff;
    }
    g_alt_count = 0;
    g_alt_text[0] = '\0';
    g_alt_flags = 0;
    g_alt_write = 0;
    g_alt_read  = 0;
    for (i = 0; i < HUD_ALT_SLOTS; i++) {
        int j;
        for (j = 0; j < HUD_ALT_CHUNK; j++)
            g_alt_ring[i][j] = '\0';           /* retail talkbuffer init: zeroed */
    }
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
