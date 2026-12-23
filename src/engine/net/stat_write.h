/*
 * stat_write.h — server-side STATINFO delta writer (netcode.md §7.1 type 0x27).
 *
 * The pinned writer is FUN_0047b850 @ 0x47b850 (decomp 107756-107952): it keeps
 * a previous stat record per player, compares it against the player entity and
 * its inventory chains, and — only when the mask is non-zero — emits
 *   MSG_WB(0x27), MSG_WL(mask), then the changed fields in this exact order:
 *     0x00000001  short health          (entity +0xec)
 *     0x00000002  short x4 stats        (entity +0xf4/f8/fc/100)
 *     0x00000004  long  flags           (player record, not the entity)
 *     0x00000080  long  stat8[0]        (FUN_0047d9a0 demo-time, not the entity)
 *     0x00008000  short stat16          (player record, gated on a cvar)
 *     0x08000000  long  item mask       (item chain head entity +0x138)
 *     0x20000000  byte  current item bit (entity +0x13c)
 *     0x10000000  byte  item index + short item count (chain entry +0x2c)
 *     0x01000000  long  weapon mask     (weapon chain head entity +0x140)
 *     0x04000000  byte  current weapon bit (entity +0x144)
 *     0x02000000  byte  weapon index + short weapon ammo (chain entry +0x2c)
 *     0x00000020  long  stat6           (entity +0xb8)
 *     0x00000040  long  stat7 / armor   (entity +0xb4)
 * The retail reader (CL_StatInfo @ 0x41b220, net/stat.c) consumes exactly this
 * order and clamps health to 0..999 and the four stats to 0..2000; the retail
 * writer itself does not clamp (it writes the raw short and lets the reader
 * clamp). This port compares and writes in the clamped snapshot domain produced
 * by NetStat_SnapshotFromPlayer (net/stat_live.c) so the server-side `prev`
 * record and the client's clamped view can never diverge — for every in-range
 * entity value the wire bytes are byte-identical to retail.
 *
 * RETAIL QUIRKS REPRODUCED:
 *  - No message at all when the mask is 0 (retail `if (uVar8 != 0)` gate):
 *    NetStat_WriteDelta writes nothing and returns 0.
 *  - One item count and one weapon ammo per message. Retail's chain walk sets
 *    0x10000000 / 0x20000000 only for the FIRST changed count/ammo it meets and
 *    records only that one in the previous record, so several changed entries
 *    stream out one per message over successive frames. This port keeps that
 *    one-per-message rule and the per-message prev update, but picks the lowest
 *    changed bit index instead of the first chain-order entry (chain order is
 *    not recoverable from a NetStatState snapshot). Both converge to the same
 *    client state; the choice of which pending count goes first can differ.
 *  - The current-item/current-weapon bits are only emitted when the entity's
 *    current slot resolves to a bit (retail only tests inside the chain walk);
 *    a current that leaves the chain leaves the previous byte stale, as retail
 *    does.
 *
 * NOT PINNED / NOT MODELLED HERE (residuals):
 *  - flags (0x4), stat8[0] (0x80) and stat16 (0x8000) do not come from the
 *    entity in retail: flags is a player-record field, stat8[0] is the demo/VCR
 *    time from FUN_0047d9a0, and stat16 is a player-record field gated on
 *    cvar DAT_006c1758 == 3. NetStat_SnapshotFromPlayer therefore leaves them
 *    0, and the live writer only emits them when `prev` differs from 0 (e.g.
 *    a seeded baseline). The reader supports all of them.
 *  - Reader-only mask bits 0x100..0x4000 (stat8[1..7]) are never emitted by the
 *    pinned writer and are never emitted here.
 *  - The retail per-player gate (active / in-game / entity-pointer checks over
 *    the 33-entry player table) is not modelled: a dead or absent entity slot
 *    yields the zeroed snapshot, so the delta zeroes the client state once and
 *    then goes quiet. Retail simply stops updating that player.
 *  - The retail send goes through NET_SendMsg with reliable=1 (§5); the caller
 *    decides reliability here (NetLive_Send).
 *
 * No allocation: the body is appended to the caller's SizeBuf and `prev` is
 * updated in place. If the full body does not fit, nothing is written and the
 * buffer is untouched.
 *
 * Provenance: spec-derived (GPL v2 posture), from netcode.md.
 */
#ifndef TNP_STAT_WRITE_H
#define TNP_STAT_WRITE_H

#include "entity/entity.h"
#include "net/sizebuf.h"
#include "net/stat.h"

/*
 * Append a STATINFO message body (type byte 0x27 first, no class byte — the
 * class byte belongs to NetLive/the transport, §5) describing the difference
 * between the entity snapshot at pool slot playerSlot and `prev`, then update
 * `prev` to match what was sent (retail updates its previous record field by
 * field as it builds the message).
 *
 * Returns the number of body bytes appended, 0 when nothing changed (retail
 * sends no message), or -1 on invalid args (null sb/prev/pool, out-of-range
 * slot) or when the body would not fit in sb.
 */
int NetStat_WriteDelta(SizeBuf *sb, NetStatState *prev,
                       const EntityPool *pool, int playerSlot);

#endif /* TNP_STAT_WRITE_H */
