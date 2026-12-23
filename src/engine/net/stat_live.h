/*
 * stat_live.h — build a NetStatState from the live player entity.
 *
 * The retail server stat update FUN_0047b850 (0x47b850, decomp 107780-107951)
 * computes the STATINFO delta from the player actor and its inventory chains and
 * writes it on the wire. This reproduces the same field mapping directly from the
 * entity pool so the client-side statbar can be driven without a server. The
 * mapping is the one already pinned in hud/hud_player.h and re-confirmed against
 * FUN_0047b850:
 *   health          player +0/ec            -> health        (clamp 0..999)
 *   four stats      player +0xf4/f8/fc/100  -> stats[0..3]   (clamp 0..2000)
 *   stat6           player +0xb8            -> stat6
 *   stat7 (armor)   player +0xb4            -> stat7
 *   item chain      head player +0x138, entry next link +0x138
 *       entry +0x58 single-bit key -> itemMask bit; +0x2c int16 -> itemCount[bit]
 *       current item slot player +0x13c -> currentItemBit
 *   weapon chain    head player +0x140, entry next link +0x140
 *       entry +0x58 single-bit key -> weaponMask bit; +0x2c int16 -> weaponAmmo[bit]
 *       current weapon slot player +0x144 -> currentWeaponBit
 * The key->index map is FUN_0043e500 (0x43e500, decomp 52550): the index of the
 * highest set bit, which for a single-bit inventory key is the key's bit
 * position. The ordered lists and current indices are rebuilt with
 * NetStat_Rebuild, shared with the wire reader.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_STAT_LIVE_H
#define TNP_STAT_LIVE_H

#include "net/stat.h"
#include "entity/entity.h"

/* Fill st from pool slot playerSlot. A bad/dead slot yields a zeroed state with
 * the current indices -1; st is never left partially from a previous call. */
void NetStat_SnapshotFromPlayer(NetStatState *st, const EntityPool *pool,
                                int playerSlot);

#endif /* TNP_STAT_LIVE_H */
