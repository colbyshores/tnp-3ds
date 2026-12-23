/* formats.h — structural validators for the shipped Vampire asset formats.
 *
 * Every validator is a pure function over an in-memory buffer, so the caller
 * decides whether the bytes came from a .VPK (decompressed in memory) or from
 * a loose file. Each returns 0 when the buffer conforms, -1 otherwise, and
 * always fills `r` with either a one-line summary or the first defect found.
 *
 * Spec sources (all under research/notes/formats/): tex.md, sfd.md, vbm.md,
 * seq.md, rcc-pcode.md, plus analysis/loader-validation.md for the VBM face
 * record and the RCC info-table grammar.
 *
 * Provenance: spec-derived (the format notes named above).
 */
#ifndef TNP_FORMATS_H
#define TNP_FORMATS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int  ok;
    char msg[512];
} fmt_result_t;

/* Each returns 0 on pass, -1 on fail. */
int tex_validate(const uint8_t *d, size_t n, fmt_result_t *r);
int sfd_validate(const uint8_t *d, size_t n, fmt_result_t *r);
int vbm_validate(const uint8_t *d, size_t n, fmt_result_t *r);
int seq_validate(const uint8_t *d, size_t n, fmt_result_t *r);
int rpc_validate(const uint8_t *d, size_t n, fmt_result_t *r);

/* Dispatch on a bare extension ("TEX", "tex", ".TEX" all work).
 * Returns 0 pass, -1 fail, -2 when the extension has no validator. */
int format_validate_ext(const char *ext, const uint8_t *d, size_t n,
                        fmt_result_t *r);

/* True when a validator exists for this extension. */
int format_has_validator(const char *ext);

#ifdef __cplusplus
}
#endif

#endif /* TNP_FORMATS_H */
