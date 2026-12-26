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
 *
 * Provenance: spec-derived (GPL v2 posture), see hud_effects.h.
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

/* ---- centreprint ring (FUN_00421150 pusher + FUN_004211f0 display tick) --- */
/*
 * Retail keeps five fixed 9-dword slots (DAT_005254d0, stride 0x24): a flags byte
 * at +0x00, time at +0x04, total at +0x08, and a 23-char string at +0x0c. There is
 * no head/count ring — the ring is kept compacted from the front by the display
 * consumer, and the pusher picks the first slot whose time is EXACTLY 0.0. Both
 * are reproduced here field for field, including the exact-equality free test and
 * the single-pass compaction.
 */
static Hud_CenterprintLine g_cp[HUD_CENTERPRINT_SLOTS];

/* FUN_00421150 29045-29051: first slot with time == 0.0, else HUD_CENTERPRINT_SLOTS. */
int Hud_Effects_CenterprintFreeSlot(void)
{
    int i;

    for (i = 0; i < HUD_CENTERPRINT_SLOTS; i++) {
        if (g_cp[i].time == 0.0f)
            return i;
    }
    return HUD_CENTERPRINT_SLOTS;
}

/* FUN_00421150 29052-29065: shift slots 1..4 down one (drop the oldest). */
static void fx_cp_shift_down(void)
{
    int i;

    for (i = 0; i + 1 < HUD_CENTERPRINT_SLOTS; i++)
        g_cp[i] = g_cp[i + 1];
}

void Hud_Effects_PushCenterprint(const char *text, float time, int flags)
{
    int idx = Hud_Effects_CenterprintFreeSlot();

    if (idx >= HUD_CENTERPRINT_SLOTS) {   /* 29052: no free slot -> drop oldest */
        fx_cp_shift_down();
        idx = HUD_CENTERPRINT_SLOTS - 1;
    }
    g_cp[idx].time  = time;               /* 29066-29067: time written to both fields */
    g_cp[idx].total = time;
    g_cp[idx].flags = flags;
    fx_copy(g_cp[idx].text, HUD_CENTERPRINT_CAP, text);
}

/* FUN_004211f0 29126-29146: countdown every slot, then compact once. */
void Hud_Effects_TickCenterprint(float dt)
{
    int i;

    for (i = 0; i < HUD_CENTERPRINT_SLOTS; i++)   /* 29129: time -= DAT_006bc684 */
        g_cp[i].time -= dt;

    for (i = 1; i < HUD_CENTERPRINT_SLOTS; i++) { /* 29132-29146, single pass */
        if (g_cp[i - 1].time <= 0.0f) {
            g_cp[i - 1] = g_cp[i];
            g_cp[i].time  = 0.0f;         /* 29142-29143: vacated slot */
            g_cp[i].total = 0.0f;
        }
    }
}

/* The display walks the slots and draws those with time > 0 (29149). */
int Hud_Effects_CenterprintCount(void)
{
    int i, n = 0;

    for (i = 0; i < HUD_CENTERPRINT_SLOTS; i++) {
        if (g_cp[i].time > 0.0f)
            n++;
    }
    return n;
}

const Hud_CenterprintLine *Hud_Effects_CenterprintLine(int index)
{
    int i, n = 0;

    if (index < 0)
        return NULL;
    for (i = 0; i < HUD_CENTERPRINT_SLOTS; i++) {
        if (g_cp[i].time > 0.0f) {
            if (n == index)
                return &g_cp[i];
            n++;
        }
    }
    return NULL;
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

/*
 * Chat read-cursor scroll keys (OVL_KeyResponder case 6, decomp 26819-26850).
 * Reproduces the retail transitions on DAT_005258bc verbatim, bounded to
 * [0, HUD_CHAT_SLOTS-1]. The enum values are the retail responder key codes (see
 * the header for the PE-pinned key-name table); the physical-key binding and the
 * input-owner / panel-mode gate are the disclosed seam (header).
 * The retail key-click sound (SND_Play DAT_006e8b18) on the PGUP/PGDN tails
 * is not ported. A later PushChat re-applies the auto keep-newest-18 maintenance,
 * exactly as retail does after a scroll.
 */
int Hud_Effects_ChatScroll(int vk)
{
    switch (vk) {
    case HUD_CHAT_SCROLL_UP:                       /* 0xad: read-- (min 0) */
        if (g_chat_read != 0)
            g_chat_read--;
        return 0;
    case HUD_CHAT_SCROLL_DOWN:                     /* 0xaf: read++ (max 49) */
        if (g_chat_read < HUD_CHAT_SLOTS - 1)      /* 0x31 */
            g_chat_read++;
        return 0;
    case HUD_CHAT_SCROLL_HOME:                     /* 0xc7: read = 0 */
        g_chat_read = 0;
        return 0;
    case HUD_CHAT_SCROLL_PGUP:                     /* 0xc9: retail PGUP */
        if (g_chat_read != 0) {
            if (g_chat_read < 0x14)                /* 20 */
                g_chat_read = 0;
            else
                g_chat_read -= 0x13;              /* 19 */
        }
        return 0;
    case HUD_CHAT_SCROLL_END:                      /* 0xcf: retail END, read = 31 (auto park) */
        g_chat_read = 0x1f;
        return 0;
    case HUD_CHAT_SCROLL_PGDN:                     /* 0xd1: retail PGDN, read = min(read+19, 49) */
        if (g_chat_read < HUD_CHAT_SLOTS - 1) {    /* 0x31 */
            g_chat_read += 0x13;                   /* 19 */
            if (g_chat_read > HUD_CHAT_SLOTS - 2)  /* 0x30 = 48 */
                g_chat_read = HUD_CHAT_SLOTS - 1;  /* 0x31 = 49 */
        }
        return 0;
    default:
        return 0;
    }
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

int Hud_Effects_AltWindowNext(void)
{
    return ((int)(g_alt_write % (unsigned)HUD_ALT_SLOTS) - g_alt_read + HUD_ALT_SLOTS) % HUD_ALT_SLOTS;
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

/*
 * Team state (CL_Score team branch, decomp 24596-24603). The retail table is four
 * 60-byte records at DAT_006d4ac0: colour byte at +0x00 (init 0xff, 70913),
 * name[48] at +0x04, score at +0x38 — the init loop covers exactly four records
 * (stride 0xf dwords, exit at 0x6d4be8) and the names are the four literals at
 * 70918-70921.
 */
static int               g_teamplay;
static int32_t           g_team_score[HUD_TEAM_COUNT];
static const char *const g_team_name[HUD_TEAM_COUNT] = {
    "Punks", "Muties", "Brotherhood", "Hard Cases"
};
static const int         g_team_color[HUD_TEAM_COUNT] = { 0xff, 0xff, 0xff, 0xff };

/* Retail: P_AddTeamScore(team, (newScore - oldScore) + P_TeamScoreForSlot(team)). */
static void fx_team_add(int team, int32_t delta)
{
    if (team >= 0 && team < HUD_TEAM_COUNT)
        g_team_score[team] += delta;
}

int Hud_Effects_SetScore(int32_t playerId, int32_t score)
{
    int i, free_slot = -1;

    for (i = 0; i < HUD_SCORE_MAX; i++) {
        if (g_score[i].inUse && g_score[i].playerId == playerId) {
            if (g_teamplay)                       /* CL_Score 24596-24603 */
                fx_team_add(g_score[i].team, score - g_score[i].score);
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
    g_score[free_slot].score    = 0;             /* new record: retail score starts 0 */
    g_score[free_slot].team     = -1;            /* no seam delivers a team yet, so the
                                                  * first score moves no team total */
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

/* ---- TEAM store accessors -------------------------------------------------- */
void Hud_Effects_SetTeamplay(int on)
{
    g_teamplay = on ? 1 : 0;
}

int Hud_Effects_Teamplay(void)
{
    return g_teamplay;
}

int Hud_Effects_SetPlayerTeam(int32_t playerId, int team)
{
    int i, free_slot = -1;

    if (team < 0 || team >= HUD_TEAM_COUNT)
        return 0;                                 /* disclosed reject */

    for (i = 0; i < HUD_SCORE_MAX; i++) {
        if (g_score[i].inUse && g_score[i].playerId == playerId) {
            g_score[i].team = team;
            return 1;
        }
        if (!g_score[i].inUse && free_slot < 0)
            free_slot = i;
    }
    if (free_slot < 0)
        return 0;                                 /* table full: disclosed reject */
    g_score[free_slot].inUse    = 1;
    g_score[free_slot].playerId = playerId;
    g_score[free_slot].score    = 0;
    g_score[free_slot].team     = team;
    return 1;
}

int Hud_Effects_PlayerTeam(int32_t playerId)
{
    int i;
    for (i = 0; i < HUD_SCORE_MAX; i++)
        if (g_score[i].inUse && g_score[i].playerId == playerId)
            return g_score[i].team;
    return -1;
}

int32_t Hud_Effects_TeamScore(int team)
{
    if (team < 0 || team >= HUD_TEAM_COUNT)
        return 0;
    return g_team_score[team];
}

const char *Hud_Effects_TeamName(int team)
{
    if (team < 0 || team >= HUD_TEAM_COUNT)
        return NULL;
    return g_team_name[team];
}

int Hud_Effects_TeamColor(int team)
{
    if (team < 0 || team >= HUD_TEAM_COUNT)
        return -1;
    return g_team_color[team];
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

    for (i = 0; i < HUD_CENTERPRINT_SLOTS; i++) {
        g_cp[i].text[0] = '\0';
        g_cp[i].time    = 0.0f;
        g_cp[i].total   = 0.0f;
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
        g_score[i].team     = -1;
    }

    g_teamplay = 0;                              /* retail DAT_006c1760 */
    for (i = 0; i < HUD_TEAM_COUNT; i++)
        g_team_score[i] = 0;                     /* retail team record +0x38 */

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
    /* Retail NEWLEVEL reads the third RL straight into the teamplay flag
     * DAT_006c1760 (decomp 24167), which CL_Score (24596) and the scoreboard's
     * "Team Scores" section (22326) then gate on. The seam decodes the three RLs
     * in wire order (net/dispatch.c handle_newlevel), so args[2] is that value. */
    Hud_Effects_SetTeamplay(ev->args[2] != 0);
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
