/*
 * hud_player.h — populate Hud_State from the live player entity.
 *
 * The pinned source is the server stat update FUN_0047b850 (0x47b850), which
 * computes the STATINFO deltas from the actor:
 *   health          entity +0xec            -> stat[0]        (bit 0x1)
 *   four stat shorts entity +0xf4/0xf8/0xfc/0x100 -> stat[1..4] (bit 0x2)
 *   armor mask      entity +0xb4            -> stat[7]        (bit 0x40)
 *   stat[6]         entity +0xb8            -> stat[6]        (bit 0x20)
 *   item mask/count entity +0x138 chain: each entry +0x58 key, +0x2c count
 *   current item    entity +0x13c
 *   weapon mask/ammo entity +0x140 chain: each entry +0x58 key, +0x2c ammo
 *   current weapon  entity +0x144
 * The client statbar (CL_StatInfo 0x41b220) draws health from stat[0], the
 * current weapon ammo from the weapon list, and armor as an icon-driven mask
 * from stat[7]; there is no numeric armor field in retail.
 *
 * PORT DECISION: Hud_State.armor is a numeric placeholder in the port's status
 * compositor, so it carries the number of set armor bits; armorMask is exposed
 * for the real icon path when it is wired. weaponIndex is the current weapon
 * entity's +0x58 key (the raw identifier), not a translated sprite index.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_HUD_PLAYER_H
#define TNP_HUD_PLAYER_H

#include "hud/hud.h"
#include "entity/entity.h"

/* Fill st from pool slot `playerSlot`. A bad/dead slot yields an all-zero state
 * with weaponIndex -1; st is never left partially from a previous frame. */
void Hud_FromPlayer(const EntityPool *pool, int playerSlot, Hud_State *st);

#endif /* TNP_HUD_PLAYER_H */
