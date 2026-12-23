/*
 * pal_avi.c — desktop cutscene backend (stub).
 *
 * The original played .AVI cutscenes through AVIFIL32/MSVFW32 (PROJECT-SPEC
 * §3.2.1, §4.1 cutscenes row). There is no MSVFW on Linux, so this backend
 * reports PAL_NOTAVAILABLE and the engine skips the movie — matching the
 * original's "movies were not found" continue path (resource-layer.md §4.1).
 * On 3DS the substitution is a pre-converted frame sequence (PROJECT-SPEC §4.1).
 * The interface is real so a libavcodec-backed implementation can drop in.
 *
 * Provenance: original (a stub).
 */
#include "pal.h"

pal_result PAL_AVI_Init(void)  { return PAL_NOTAVAILABLE; }
void       PAL_AVI_Shutdown(void) {}

pal_result PAL_AVI_Open(const char *path) { (void)path; return PAL_NOTAVAILABLE; }

int PAL_AVI_DecodeFrame(const uint8_t **rgb, int *w, int *h)
{
    (void)rgb; (void)w; (void)h;
    return PAL_NOTAVAILABLE;
}

void PAL_AVI_Close(void) {}
