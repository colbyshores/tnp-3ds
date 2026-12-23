/* seqman.h — .SEQ registry <-> text (research/notes/formats/seq.md).
 *
 * The original SeqMan was an editor over its own database, which does not
 * survive; the text form here is this project's own. README.md describes it.
 * Provenance: spec-derived for .SEQ (seq.md); the text form is original. */
#ifndef TNP_TOOL_SEQMAN_H
#define TNP_TOOL_SEQMAN_H

#include "common.h"

int seq_to_text(const uint8_t *d, size_t n, outbuf_t *out, tool_err err);
int seq_from_text(const char *text, size_t len, outbuf_t *out, tool_err err);

#endif /* TNP_TOOL_SEQMAN_H */
