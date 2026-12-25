/*
 * pal_n3ds_net.h — what the network asks of the rest of the 3DS's backend.
 *
 * Provenance: original.
 */
#ifndef TNP_PAL_N3DS_NET_H
#define TNP_PAL_N3DS_NET_H

/* A network game (1) needs more of the second core for the system, which has the socket service there; 0 = over. */
void N3ds_NetShare(int on);

#endif /* TNP_PAL_N3DS_NET_H */
