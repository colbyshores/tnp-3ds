/* mid2strm.h — Standard MIDI File <-> .MDS (RIFF 'MIDS' event stream). */
#ifndef TNP_TOOL_MID2STRM_H
#define TNP_TOOL_MID2STRM_H

#include "common.h"

typedef struct {
    uint32_t events;        /* events written                              */
    uint32_t blocks;
    uint32_t ticks;         /* time of the last event                      */
    uint32_t dropped_sysex; /* the format could hold them; the game's own
                             * music has none, and the original drops them  */
} mds_stats_t;

/* Merge every track of a format 0 or 1 file by time; at one time the lower
 * track goes first. */
int mds_from_midi(const uint8_t *d, size_t n, outbuf_t *out, mds_stats_t *st,
                  tool_err err);

/* The reverse, as a format 0 file. */
int mds_to_midi(const uint8_t *d, size_t n, outbuf_t *out, tool_err err);

#endif /* TNP_TOOL_MID2STRM_H */
