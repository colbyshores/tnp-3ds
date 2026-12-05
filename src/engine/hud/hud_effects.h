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
 * ALT (channel 2's FUN_0041f400, decomp 26940) — SEAM, NOT PINNED. FUN_0041f400
 * is a *chunked* print: it splits a long message across a 50-slot ring in 31-byte
 * chunks with its own write/read cursors (DAT_00525864 / DAT_00525428). Those
 * read semantics are not pinned, so this module does NOT reproduce the chunked
 * ring. For channel 2 it fires the pinned centerprint and records the alt request
 * as a seam (a count plus the last requested text/flags, truncated to a disclosed
 * port capacity HUD_EFFECTS_SEAM_CAP — NOT a retail value). The alt text is the
 * raw request, not a retail ring slot.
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
 * Everything else on the ring — particle, score, welcome, playerinfo,
 * activepulse — is left NULL here: not pinned, or not cheap, and the task forbids
 * inventing them. The drain still consumes those events (net_effects.h contract).
 *
 * The provider is stateless from the caller's view (ctx unused); the ring/store
 * state is process-wide module statics, reset with Hud_Effects_Reset(). The chat
 * read cursor / 18-entry display window is a read-side seam not modelled; the
 * stored 50-slot order is not necessarily the retail read order (same class as
 * the ALT seam). Install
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

/* Alt seam (channel 2's FUN_0041f400): recorded, not reproduced. */
int         Hud_Effects_AltCount(void);
const char *Hud_Effects_LastAltText(void);
int         Hud_Effects_LastAltFlags(void);

/* Transition / newlevel store (no runtime map load — see file header). */
int         Hud_Effects_HasTransition(void);
const char *Hud_Effects_TransitionMap(void);
int         Hud_Effects_HasNewLevel(void);
const char *Hud_Effects_NewLevelMap(void);
void        Hud_Effects_NewLevelArgs(int32_t out[3]);

/*
 * The host §7 effects provider: text + transition + newlevel installed; every
 * other slot NULL (sound owned by the audio lane; particle / score / welcome /
 * playerinfo / activepulse not pinned). Never NULL itself.
 */
extern const NetEffectsProvider Hud_NetEffectsProvider;

#ifdef __cplusplus
}
#endif

#endif /* TNP_HUD_EFFECTS_H */
