/* mid2strm.h — Standard MIDI File <-> .MDS (RIFF 'MIDS' event stream).
 * Provenance: spec-derived (authoring-tools.md section 4 and the public MIDI file format). */
#ifndef TNP_TOOL_MID2STRM_H
#define TNP_TOOL_MID2STRM_H

#include "common.h"

typedef struct {
    uint32_t events;        /* events written                              */
    uint32_t blocks;
    uint32_t ticks;         /* time of the last event                      */
    uint32_t dropped_sysex; /* the format could hold them; the game's own
                             * music has none, and the original drops them  */
    uint32_t dropped_meta;  /* names, key and time signatures, markers: a
                             * stream has no place for them                 */
} mds_stats_t;

/* Merge every track of a format 0 or 1 file by time; at one time the lower
 * track goes first. */
int mds_from_midi(const uint8_t *d, size_t n, outbuf_t *out, mds_stats_t *st,
                  tool_err err);

/* The reverse, as a format 0 file. Lost on the way: stream ids, where one block
 * ends and the next begins, and the unused third byte of short messages. All
 * are what mds_from_midi would write again in the shipped music. */
int mds_to_midi(const uint8_t *d, size_t n, outbuf_t *out, tool_err err);

#endif /* TNP_TOOL_MID2STRM_H */
