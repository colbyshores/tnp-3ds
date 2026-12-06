/*
 * hud_effects.h — the host consumer for the pinned NON-SOUND §7 effects.
 *
 * The net lane decodes the §7 server->client messages onto the NetDispatch event
 * ring and routes each to a NetEffectsProvider (net/net_effects.h). The audio
 * lane installs only the sound slots (audio/net_effects_audio.c); the text /
 * transition / newlevel slots are left NULL for the host. This file is that host
 * half: a provider whose text callback reproduces the pinned retail print
 * routing, plus a disclosed store for transition / newlevel.
 *
 * TEXT (0x2e) — PINNED. The retail TEXT arm (decomp tnp_decompiled.c:23838-23851)
 * reads RF time, RC flags, RL channel, RSTR text and dispatches on the channel:
 *     channel 1 -> centerprint FUN_00421150(time,flags,text) + chat FUN_0041f340(flags,text)
 *     channel 2 -> centerprint FUN_00421150 + alt FUN_0041f400(flags,text)
 *     channel 4 -> chat FUN_0041f340(flags,text) only
 *     else (0)  -> centerprint FUN_00421150(time,flags,text) only
 * The two rings it writes are pinned:
 *   centerprint FUN_00421150 (decomp 28591): 5 slots, strncpy 0x17 -> 23-char cap.
 *   chat        FUN_0041f340 (decomp 26900): 50-slot circular ring (mod 0x32),
 *                                            0x1e -> 30-char cap.
 * This module reproduces those two rings (capacity + cap + drop-oldest) and the
 * channel routing above. It stores the time/flags verbatim but wires NO
 * centreprint expiry tick (the retail per-frame countdown that frees a slot when
 * its time reaches 0 is HUD-draw state and is not ported here), so the ring
 * behaves as pure drop-oldest — the observable retail behaviour when no slot has
 * yet expired. Disclosed, not invented.
 *
 * CHAT READ WINDOW — PINNED (FUN_0041f340 body, decomp 27287-27319; display
 * consumer FUN_00420b50, decomp 28611-28656). The retail ring is 50 slots x 32
 * bytes ([flags:1][text:30][NUL:1], base DAT_00525424 "notebuffer", init 25352:
 * flags 0xff, empty text) with a mod-50 write cursor (DAT_00525754) and a read
 * cursor (DAT_005258bc) maintained on every push: after the write cursor advances
 * to w, if (read + 0x12) % 50 < w then read = (w + 0x20) % 50 — i.e. the window
 * keeps the newest 18 entries (27313-27317). The display callback draws 19 slots
 * (0x13) from the read cursor LINEARLY — slots read..read+18, skipping any >= 50
 * (the uVar4 < 0x640 guard at 28634), it does NOT wrap the ring. Consequence,
 * reproduced verbatim: once the write cursor passes 50 the mod-based condition
 * leaves the read cursor stuck at 31, so the auto window shows slots 31..49 and
 * newer lines only appear via the scroll keys (decomp 26819-26850, not ported —
 * console input state). Hud_Effects_ChatReadCursor / ChatWindowCount /
 * ChatWindowLine expose this window; slots never written read as empty (retail
 * init bytes draw nothing).
 *
 * ALT (channel 2's FUN_0041f400, decomp 27331-27391) — CHUNKED RING, PINNED.
 * FUN_0041f400 splits a message across a 50-slot x 31-byte ring (base
 * DAT_00525674 "talkbuffer", 0x60e bytes zeroed at init 25366) in chunks of at
 * most 31 bytes (0x1f; a >30-byte remainder takes a full 31-byte chunk, 27356):
 * each chunk lands in slot (write % 50) after the slot's old bytes are shifted
 * one slot forward (27363-27369), and the write cursor DAT_00525864 is
 * FREE-RUNNING (not stored mod 50). The read cursor DAT_00525428 (mod 50) is
 * then pushed to (write + 0x20) % 50 whenever read + 0x12 < write (27385-27388).
 * The display consumer SB_DrawChat (0x420c30, decomp 28668-28746) draws 19 slots
 * (0x13) from the read cursor WITH wrap (slot = (read + i) % 50, 28715), each
 * slot copied as 31 bytes + NUL into a 32-byte line (28717-28724). This module
 * reproduces the ring, the chunking, the shift, and both cursors
 * (Hud_Effects_PushAlt / AltWindowCount / AltWindowLine). What remains unpinned
 * and is NOT ported: the console-edit overlay that types into the write slot
 * (DAT_0052580c edit column, Enter -> CL_SendConsoleCommand, decomp 26858-26928)
 * and the blink caret (FUN_004aeb1a phase > 0.5 draws '_' at the edit column,
 * 28730-28737). Hud_Effects_AltCount / LastAltText / LastAltFlags still record
 * the raw request (count + last text/flags) for the §7 seam consumers.
 *
 * TRANSITION (0x2f) / NEWLEVEL (0x30) — STORED, NOT LOADED. Retail TRANSITION
 * copies the map name into a 256-byte buffer and calls CL_EndTransition(1)
 * (decomp 23853-23884); NEWLEVEL reads three longs + map and calls the map-load
 * path (decomp 23885+). The port has no pinned runtime changelevel entry: the
 * only Map_Load caller is MAP_Init at boot (engine_subsystems.c) and the dump
 * tools, and dispatch.c records "CL_EndTransition(1)/map load not ported". So
 * these callbacks STORE the map name (and the newlevel args) and disclose that
 * no load is performed. A later lane that wires a real changelevel entry can read
 * the stored name and invoke it.
 *
 * PARTICLE (0x26) — STORED, NOT SPAWNED. The retail handler calls the particle
 * spawner FX_DispatchEffect @ 0x4878f0: a 15973-byte, 49-case switch on the
 * effect id that drives the qrand RNG and emits into a free-list particle pool
 * (FX_EmitParticle @ 0x48bb00; the pool is 2048 records of stride 0x2c, allocated
 * by FX_InitParticleThinkers @ 0x487450 under the "particle" tag). The port's
 * scene lane (scene.h) is a stateless world-pass renderer with NO persistent
 * particle/effect container and no spawn entry point, and the dispatcher's
 * per-effect RNG emission is not pinned. So this module does NOT spawn: it stores
 * the parsed PARTICLE *request* (type0/type1/pos/f/extraKind/extra, exactly the
 * NetParticleEvent the seam decodes) in a bounded drop-oldest ring
 * HUD_EFFECTS_PARTICLE_RING — a disclosed PORT retention bound, NOT the retail
 * 2048-record live pool (which holds simulated particles, not wire requests).
 * The classifier that selects the trailing block (FUN_00487860 @ 0x487860:
 * {0,0xf,0x11,0x31}->3 shorts, {1,2,4,6,8,9,0x2e}->none, else->3 floats) is
 * applied by the dispatcher (dispatch.c particle_classify); the ring stores the
 * already-classified payload.
 *
 * SCORE (0x2c) — PINNED STATE, BOUNDED TABLE. CL_Score @ 0x41b0f0 reads RL
 * playerId, RL score and writes the score into the player record at +0x3c
 * (stride 0x4c dwords = 0x130 bytes) via SV_PlayerSlotIndex(playerId). The
 * retail team-score delta branch is not modelled (no team table); only the
 * per-player score is stored. The retail player table is the
 * 33-entry table (NET_DISPATCH_MAX_PLAYERS). The port has no player-record table
 * or slot allocator, so this module keeps a bounded score table keyed by the wire
 * playerId (HUD_SCORE_MAX == NET_DISPATCH_MAX_PLAYERS == 33): SetScore updates an
 * existing id or claims a free slot, and rejects (disclosed) when the table is
 * full rather than overrunning. Accessors expose the score per id and a compact
 * iteration for a future scoreboard; no UI is invented.
 *
 * WELCOME (0x22) / PLAYERINFO (0x31) — NOTIFICATION ONLY THROUGH THE SEAM. The
 * NetEffects provider hands these callbacks only the header + count and the two
 * counts respectively (net_effects.h): the full per-player lists stay on the
 * NetDispatch welcome* / playerInfo* fields, which are the authoritative payload
 * copy (dispatch.h). This module records the notification (welcome header +
 * count; playerinfo count + n2; plus a seen flag) so a consumer knows a list
 * arrived and how many entries to read from NetDispatch. It does NOT reproduce
 * the per-player records — the seam does not deliver them and inventing a parallel
 * store would duplicate the parse-and-store state.
 *
 * ACTIVEPULSE (0x36) — STORED, NOT APPLIED. CL_ActivePulse @ 0x41b6b0 reads a
 * fixed 0x48-byte block (MSG_RB(0x48)) and walks the 512 client render records
 * (DAT_005253cc, stride 0x2c), resetting to a baseline every record whose
 * LSB-first bit (NET_BitTest @ 0x42c2f0, mask table {01,02,04,08,10,20,40,80}) is NOT set. The
 * port has no render-record array, so this module stores the raw block and
 * exposes the pinned LSB-first bit test (Hud_Effects_ActivePulseBit: byte
 * index>>3, mask 1<<(index&7)) so a future render lane can reproduce the
 * reset. No render record is touched here.
 *
 * The provider is stateless from the caller's view (ctx unused); the ring/store
 * state is process-wide module statics, reset with Hud_Effects_Reset(). The chat
 * read cursor / display window and the ALT chunked ring are modelled (see the
 * PINNED sections above); the stored drop-oldest ChatLine() order is the ring
 * order, NOT the retail read-window order — use the ChatWindow* accessors for
 * the retail display order. Install
 * combined with the audio provider (engine_subsystems.c AUD_Init) and drain from
 * the frame loop via NetEffects_Drain.
 */
#ifndef TNP_HUD_EFFECTS_H
#define TNP_HUD_EFFECTS_H

#include "net/net_effects.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pinned retail ring capacities (decomp FUN_00421150 / FUN_0041f340). */
#define HUD_CENTERPRINT_SLOTS 5
#define HUD_CENTERPRINT_CAP   23   /* strncpy 0x17 */
#define HUD_CHAT_SLOTS        50   /* circular, mod 0x32 */
#define HUD_CHAT_CAP          30   /* 0x1e */

/*
 * Pinned chat read window (FUN_0041f340 27313-27317, FUN_00420b50 28629-28650).
 * The cursor maintenance keeps the newest HUD_CHAT_WINDOW entries; the display
 * callback draws HUD_CHAT_DISPLAY_SLOTS slots from the read cursor linearly
 * (no ring wrap; slots >= 50 skipped).
 */
#define HUD_CHAT_WINDOW        18  /* 0x12: read-cursor keep distance */
#define HUD_CHAT_DISPLAY_SLOTS 19  /* 0x13: slots drawn per frame */

/*
 * Pinned ALT chunked ring (FUN_0041f400 27331-27391, SB_DrawChat 28668-28746):
 * 50 slots x 31 bytes, chunks of at most 31 bytes, free-running write cursor,
 * read cursor pushed to (write + 32) % 50 once read + 18 < write; the display
 * draws HUD_ALT_DISPLAY_SLOTS slots from the read cursor WITH wrap.
 */
#define HUD_ALT_SLOTS          50  /* 0x32 (talkbuffer 0x60e = 50*31) */
#define HUD_ALT_CHUNK          31  /* 0x1f bytes per slot / max chunk */
#define HUD_ALT_WINDOW         18  /* 0x12: read-cursor keep distance */
#define HUD_ALT_DISPLAY_SLOTS  19  /* 0x13: slots drawn per frame */

/* Disclosed PORT SEAM capacity for the unpinned alt print and the stored
 * transition / newlevel map names. NOT a retail-pinned value; chosen to match
 * NET_DISPATCH_TEXT_MAX so a full wire string fits without a second bound. */
#define HUD_EFFECTS_SEAM_CAP  256

typedef struct Hud_CenterprintLine {
    char  text[HUD_CENTERPRINT_CAP + 1];  /* truncated to 23 chars */
    float time;                            /* RF time, stored verbatim (no expiry tick) */
    int   flags;                           /* RC flags, stored verbatim */
} Hud_CenterprintLine;

typedef struct Hud_ChatLine {
    char text[HUD_CHAT_CAP + 1];           /* truncated to 30 chars */
    int  flags;                            /* RC flags, stored verbatim */
} Hud_ChatLine;

/* Clear every ring, the alt seam, and the transition / newlevel store. */
void Hud_Effects_Reset(void);

/* Copy `base` (the audio provider, may be NULL) and install this lane's text /
 * transition / newlevel slots into `out`. One NetEffects provider is used by
 * the drain, so the host combines the lanes here (testable, no slot clobber). */
void Hud_Effects_CombineProvider(const struct NetEffectsProvider *base,
                                 struct NetEffectsProvider *out);

/*
 * The pinned channel router (decomp 23838-23851). `channel` is the wire RL value
 * (NET_TEXT_CHANNEL_*); any value outside {1,2,4} takes the else arm (centerprint
 * only). A NULL text is treated as the empty string.
 */
void Hud_Effects_RouteText(int32_t channel, const char *text, float time, int flags);

/* Direct ring pushes (the router uses these; exposed for tests). */
void Hud_Effects_PushCenterprint(const char *text, float time, int flags);
void Hud_Effects_PushChat(const char *text, int flags);

/* Centerprint ring. index 0 = oldest surviving line; NULL for out-of-range. */
int                       Hud_Effects_CenterprintCount(void);
const Hud_CenterprintLine *Hud_Effects_CenterprintLine(int index);

/* Chat ring. index 0 = oldest surviving line; NULL for out-of-range. */
int                  Hud_Effects_ChatCount(void);
const Hud_ChatLine  *Hud_Effects_ChatLine(int index);

/*
 * Chat READ WINDOW (pinned, FUN_0041f340 27313-27317 + FUN_00420b50 28629-28650).
 * ChatReadCursor: the retail read cursor DAT_005258bc (slot index of the window
 * start, maintained on every push). ChatWindowCount: the number of display slots
 * this frame = min(19, 50 - read) — the retail display runs read..read+18 and
 * skips slots >= 50 (no wrap). ChatWindowLine: the line at window position
 * index, or NULL when the slot was never written (retail draws its empty init
 * bytes as nothing). The window order is the retail display order; ChatLine()
 * order is the ring order and is NOT the same once the cursor moves.
 */
int                       Hud_Effects_ChatReadCursor(void);
int                       Hud_Effects_ChatWindowCount(void);
const Hud_ChatLine       *Hud_Effects_ChatWindowLine(int index);

/*
 * ALT chunked ring (pinned, FUN_0041f400 27331-27391). PushAlt reproduces the
 * retail chunking: the text is split into chunks of at most 31 bytes, each
 * landing in slot (write % 50) after the slot's old bytes shift one slot
 * forward; the write cursor is free-running and the read cursor is pushed to
 * (write + 32) % 50 whenever read + 18 < write. The router calls this for
 * channel 2; exposed for tests. AltWindowCount is always 19 (the retail display
 * draws 19 slots from the read cursor with wrap); AltWindowLine copies slot
 * (read + index) % 50 as 31 bytes + NUL into out (outSize must be >= 32) and
 * returns 1, or 0 for a bad index/buffer.
 */
void Hud_Effects_PushAlt(const char *text);
int  Hud_Effects_AltWindowCount(void);
int  Hud_Effects_AltWindowLine(int index, char *out, int outSize);

/* Alt request record (channel 2's FUN_0041f400): raw request count + last
 * text/flags, kept for the §7 seam consumers alongside the reproduced ring. */
int         Hud_Effects_AltCount(void);
const char *Hud_Effects_LastAltText(void);
int         Hud_Effects_LastAltFlags(void);

/* Transition / newlevel store (no runtime map load — see file header). */
int         Hud_Effects_HasTransition(void);
const char *Hud_Effects_TransitionMap(void);
int         Hud_Effects_HasNewLevel(void);
const char *Hud_Effects_NewLevelMap(void);
void        Hud_Effects_NewLevelArgs(int32_t out[3]);

/* ---- PARTICLE store (0x26): parsed spawn requests, not the live pool ------ */
/*
 * Disclosed PORT retention bound for parsed PARTICLE requests. NOT a retail
 * constant: the retail live-particle pool is 2048 records of stride 0x2c
 * (FX_InitParticleThinkers), but that holds simulated particles emitted by the
 * unpinned FX_DispatchEffect RNG dispatcher, not wire requests. This ring keeps
 * the most recent decoded requests, drop-oldest.
 */
#define HUD_EFFECTS_PARTICLE_RING 64

typedef struct Hud_ParticleLine {
    int   type0;
    int   type1;
    float pos[3];
    float f;
    int   extraKind;       /* 0 none, 1 = three shorts, 2 = three floats */
    float extra[3];        /* extraKind 1: widened shorts; 2: the floats */
} Hud_ParticleLine;

/* Push one parsed request (the provider uses this; exposed for tests). */
void Hud_Effects_PushParticle(const NetParticleEvent *ev);
/* index 0 = oldest surviving request; NULL for out-of-range. */
int                       Hud_Effects_ParticleCount(void);
const Hud_ParticleLine   *Hud_Effects_ParticleLine(int index);

/* ---- SCORE store (0x2c): bounded player/score table keyed by playerId ----- */
/*
 * Retail keys the score by SV_PlayerSlotIndex(playerId) into the 33-entry player
 * table at record +0x3c. The port has no slot allocator, so this keys by the wire
 * playerId directly and bounds to the same 33-slot size.
 */
#define HUD_SCORE_MAX NET_DISPATCH_MAX_PLAYERS   /* 33 */

typedef struct Hud_ScoreEntry {
    int     inUse;
    int32_t playerId;
    int32_t score;
} Hud_ScoreEntry;

/* Update playerId's score, or claim a free slot. Returns 1 on success, 0 if the
 * table is full and the id was not already present (disclosed reject). */
int         Hud_Effects_SetScore(int32_t playerId, int32_t score);
int         Hud_Effects_HasScore(int32_t playerId);
int32_t     Hud_Effects_ScoreFor(int32_t playerId);   /* 0 if absent */
int         Hud_Effects_ScoreCount(void);             /* tracked players */
/* index over the tracked entries in slot order; NULL for out-of-range. */
const Hud_ScoreEntry *Hud_Effects_ScoreEntry(int index);

/* ---- WELCOME (0x22) / PLAYERINFO (0x31) notifications --------------------- */
/* The seam delivers only header+count / count+n2; the per-player lists stay on
 * NetDispatch.welcome* / playerInfo* (the authoritative payload). */
int      Hud_Effects_HasWelcome(void);
int32_t  Hud_Effects_WelcomeHeader(void);
int      Hud_Effects_WelcomeCount(void);
int      Hud_Effects_HasPlayerInfo(void);
int      Hud_Effects_PlayerInfoCount(void);
int      Hud_Effects_PlayerInfoN2(void);

/* ---- ACTIVEPULSE (0x36): raw 0x48-byte block + pinned LSB-first bit test ---- */
/* HasActivePulse: a block has been stored. ActivePulseByte(i): byte i in
 * [0, NET_DISPATCH_ACTIVEPULSE_BYTES), -1 out of range. ActivePulseBit(index):
 * the retail NET_BitTest (byte index>>3, mask 1<<(index&7)) over the stored
 * block, -1 if index is outside the 0x48*8 bits. Retail resets the render record
 * whose bit is NOT set; no render record is touched here. */
int Hud_Effects_HasActivePulse(void);
int Hud_Effects_ActivePulseByte(int index);
int Hud_Effects_ActivePulseBit(int index);

/*
 * The host §7 effects provider: text + transition + newlevel + particle + score +
 * welcome + playerinfo + activepulse installed; sound slots left NULL (owned by
 * the audio lane). The non-sound slots store state only (see the file header) —
 * no engine call, no allocation. Never NULL itself.
 */
extern const NetEffectsProvider Hud_NetEffectsProvider;

#ifdef __cplusplus
}
#endif

#endif /* TNP_HUD_EFFECTS_H */
