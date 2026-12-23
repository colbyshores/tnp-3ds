/*
 * seq.c — `.SEQ` animation registry reader (Phase 3 C11). See seq.h for the
 * contract and the evidence citations. This file is freestanding: no libc beyond
 * <stdint.h>/<stddef.h>; every byte of I/O is Resource_LoadFile and every buffer
 * is PAL_Mem_Alloc, so `make boundary` sees only Resource_/PAL_ here.
 *
 * Provenance: spec-derived (GPL v2 posture), see seq.h.
 */
#include "seq.h"

#include "pal.h"
#include "resource/resource.h"

/* On-disk header field offsets (formats/seq.md §1). */
#define SEQ_OFF_MAGIC   0x00
#define SEQ_OFF_VERSION 0x04
#define SEQ_OFF_SNDOFF  0x08
#define SEQ_OFF_SNDCNT  0x0C
#define SEQ_OFF_SFDOFF  0x14
#define SEQ_OFF_SFDCNT  0x18
#define SEQ_OFF_ANIMOFF 0x20
#define SEQ_OFF_ANIMCNT 0x24
#define SEQ_OFF_FRMOFF  0x2C
#define SEQ_OFF_FRMCNT  0x30
#define SEQ_HEADER_SIZE 0x34
#define SEQ_VERSION     4
#define SEQ_FRAME_STRIDE 24

/* Process-wide registry (the engine has exactly one anims.seq). */
static uint8_t      *g_blob;        /* the ANIMS.SEQ bytes (Resource-owned)     */
static size_t        g_size;
static const char  **g_soundNames;  /* sndCount pointers into g_blob            */
static uint8_t      *g_soundParams; /* sndCount * 3 param bytes                 */
static const char  **g_sfdNames;    /* sfdCount pointers into g_blob            */
static const char  **g_animNames;   /* animCount pointers into g_blob           */
static int32_t      *g_animStart;   /* animCount start-frame indices            */
static const uint8_t*g_frameTable;  /* g_blob + frameOff, stride 24             */
static int           g_soundCount;
static int           g_sfdCount;
static int           g_animCount;
static int           g_frameCount;
static int           g_loaded;
static char          g_err[96];

static void seq_seterr(const char *m)
{
    int i = 0;
    if (m == NULL) { g_err[0] = '\0'; return; }
    while (m[i] != '\0' && i < (int)sizeof(g_err) - 1) { g_err[i] = m[i]; i++; }
    g_err[i] = '\0';
}

static int32_t seq_le32(const uint8_t *p)
{
    return (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                     ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
}

static float seq_le_float(const uint8_t *p)
{
    union { uint32_t u; float f; } v;
    v.u = (uint32_t)seq_le32(p);
    return v.f;
}

static int seq_has_magic(const uint8_t *p)
{
    return p[0] == '.' && p[1] == 's' && p[2] == 'e' && p[3] == 'q';
}

/* ASCII case-insensitive equality (the retail lookup is __strcmpi). */
static int seq_stricmp(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0') {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + 32);
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == *b;
}

/* Bytes consumed by a NUL-terminated string in [p, end), or 0 if unterminated. */
static size_t seq_cstr_span(const uint8_t *p, const uint8_t *end)
{
    const uint8_t *q = p;
    while (q < end) {
        if (*q == 0) return (size_t)(q - p) + 1;
        q++;
    }
    return 0;
}

static void seq_free_tables(void)
{
    if (g_soundNames != NULL) { PAL_Mem_Free((void *)g_soundNames); g_soundNames = NULL; }
    if (g_soundParams!= NULL) { PAL_Mem_Free(g_soundParams);        g_soundParams= NULL; }
    if (g_sfdNames  != NULL) { PAL_Mem_Free((void *)g_sfdNames);  g_sfdNames  = NULL; }
    if (g_animNames != NULL) { PAL_Mem_Free((void *)g_animNames); g_animNames = NULL; }
    if (g_animStart != NULL) { PAL_Mem_Free(g_animStart);         g_animStart = NULL; }
    if (g_blob      != NULL) { Resource_Free(g_blob);             g_blob      = NULL; }
    g_frameTable = NULL;
    g_size = 0; g_soundCount = 0; g_sfdCount = 0; g_animCount = 0;
    g_frameCount = 0; g_loaded = 0;
}

seq_result Seq_Init(void)
{
    void  *blob = NULL;
    size_t size = 0;
    resource_result rr;
    const uint8_t *base;
    int sndCount, sfdCount, animCount, frameCount;
    int sndOff, sfdOff, animOff, frameOff;
    const uint8_t *p, *end;
    int i;

    if (g_loaded)
        return SEQ_OK;
    seq_seterr("");

    rr = Resource_LoadFile(SEQ_RESOURCE_NAME, &blob, &size);
    if (rr != RESOURCE_OK || blob == NULL) {
        seq_seterr("ANIMS.SEQ not found in mounted packs");
        return SEQ_ERR_RESOURCE;
    }
    base = (const uint8_t *)blob;
    if (size < (size_t)SEQ_HEADER_SIZE || !seq_has_magic(base)) {
        Resource_Free(blob);
        seq_seterr("bad SEQ magic or truncated header");
        return SEQ_ERR_FORMAT;
    }
    if (seq_le32(base + SEQ_OFF_VERSION) != SEQ_VERSION) {
        Resource_Free(blob);
        seq_seterr("unsupported SEQ version (expected 4)");
        return SEQ_ERR_FORMAT;
    }

    sndCount   = seq_le32(base + SEQ_OFF_SNDCNT);
    sfdCount   = seq_le32(base + SEQ_OFF_SFDCNT);
    animCount  = seq_le32(base + SEQ_OFF_ANIMCNT);
    frameCount = seq_le32(base + SEQ_OFF_FRMCNT);
    sndOff     = seq_le32(base + SEQ_OFF_SNDOFF);
    sfdOff     = seq_le32(base + SEQ_OFF_SFDOFF);
    animOff    = seq_le32(base + SEQ_OFF_ANIMOFF);
    frameOff   = seq_le32(base + SEQ_OFF_FRMOFF);

    if (sndCount < 0 || sfdCount < 0 || animCount < 0 || frameCount < 0 ||
        sndOff < SEQ_HEADER_SIZE || sfdOff < SEQ_HEADER_SIZE ||
        animOff < SEQ_HEADER_SIZE || frameOff < SEQ_HEADER_SIZE ||
        /* every table inside the file, in the order the walks below rely on */
        (size_t)animOff > size || (size_t)frameOff > size ||
        sndOff > sfdOff || sfdOff > frameOff ||
        (size_t)sndCount > size || (size_t)sfdCount > size || (size_t)animCount > size ||
        (size_t)frameCount > (size - (size_t)frameOff) / SEQ_FRAME_STRIDE) {
        Resource_Free(blob);
        seq_seterr("SEQ header counts/offsets out of range");
        return SEQ_ERR_FORMAT;
    }

    /* Sound table: name\0 + 3 param bytes (formats/seq.md §1.2). The 3 bytes are
     * the SND_Register arguments priority / instanceCount / flags (bit0 = loop),
     * pinned by the loader call site (tnp_decompiled.c:106894) and SND_Register
     * itself (tnp_decompiled.c:108095). Keep the authored bytes; the audio
     * provider interprets them. */
    g_soundNames  = (const char **)PAL_Mem_Alloc((size_t)(sndCount > 0 ? sndCount : 1) *
                                                 sizeof(const char *));
    g_soundParams = (uint8_t *)PAL_Mem_Alloc((size_t)(sndCount > 0 ? sndCount : 1) * 3u);
    if (g_soundNames == NULL || g_soundParams == NULL) {
        seq_free_tables(); Resource_Free(blob);
        seq_seterr("out of memory");
        return SEQ_ERR_MEMORY;
    }
    p = base + sndOff; end = base + sfdOff;
    for (i = 0; i < sndCount; i++) {
        size_t span = seq_cstr_span(p, end);
        if (span == 0 || (size_t)(end - p) < span + 3) {
            seq_free_tables(); Resource_Free(blob);
            seq_seterr("SEQ sound table does not close");
            return SEQ_ERR_FORMAT;
        }
        g_soundNames[i]        = (const char *)p;
        g_soundParams[i * 3]   = p[span];
        g_soundParams[i * 3+1] = p[span + 1];
        g_soundParams[i * 3+2] = p[span + 2];
        p += span + 3;
    }

    /* SFD name table: name\0 (formats/seq.md §1.3). */
    g_sfdNames = (const char **)PAL_Mem_Alloc((size_t)(sfdCount > 0 ? sfdCount : 1) *
                                              sizeof(const char *));
    if (g_sfdNames == NULL) { Resource_Free(blob); seq_seterr("out of memory"); return SEQ_ERR_MEMORY; }
    p = base + sfdOff; end = base + frameOff;
    for (i = 0; i < sfdCount; i++) {
        size_t span;
        if (p >= end) { seq_free_tables(); Resource_Free(blob); g_sfdNames = NULL;
                        seq_seterr("SEQ sfd table overruns frame table"); return SEQ_ERR_FORMAT; }
        g_sfdNames[i] = (const char *)p;
        span = seq_cstr_span(p, end);
        if (span == 0) { seq_free_tables(); Resource_Free(blob); g_sfdNames = NULL;
                         seq_seterr("SEQ sfd name unterminated"); return SEQ_ERR_FORMAT; }
        p += span;
    }

    /* Frame table base (stride 24). Bounds already checked above. */
    g_frameTable = base + frameOff;

    /* Anim name table: name\0 + int32 startFrame (formats/seq.md §1.5). */
    g_animNames = (const char **)PAL_Mem_Alloc((size_t)(animCount > 0 ? animCount : 1) *
                                               sizeof(const char *));
    g_animStart = (int32_t *)PAL_Mem_Alloc((size_t)(animCount > 0 ? animCount : 1) *
                                           sizeof(int32_t));
    if (g_animNames == NULL || g_animStart == NULL) {
        PAL_Mem_Free(g_animNames); PAL_Mem_Free(g_animStart);
        g_animNames = NULL; g_animStart = NULL;
        Resource_Free(blob); PAL_Mem_Free(g_sfdNames); g_sfdNames = NULL;
        seq_seterr("out of memory");
        return SEQ_ERR_MEMORY;
    }
    p = base + animOff; end = base + size;
    for (i = 0; i < animCount; i++) {
        size_t span;
        if (p >= end) { seq_free_tables(); Resource_Free(blob); g_sfdNames = NULL;
                        g_animNames = NULL; g_animStart = NULL;
                        seq_seterr("SEQ anim table overruns EOF"); return SEQ_ERR_FORMAT; }
        g_animNames[i] = (const char *)p;
        span = seq_cstr_span(p, end);
        if (span == 0 || (size_t)(end - p) < span + 4) {
            seq_free_tables(); Resource_Free(blob); g_sfdNames = NULL;
            g_animNames = NULL; g_animStart = NULL;
            seq_seterr("SEQ anim record unterminated"); return SEQ_ERR_FORMAT;
        }
        g_animStart[i] = seq_le32(p + span);
        if (g_animStart[i] < 0 || g_animStart[i] >= frameCount) {
            seq_free_tables(); Resource_Free(blob); g_sfdNames = NULL;
            g_animNames = NULL; g_animStart = NULL;
            seq_seterr("SEQ anim start frame out of range"); return SEQ_ERR_FORMAT;
        }
        p += span + 4;
    }

    g_blob       = (uint8_t *)blob;
    g_size       = size;
    g_soundCount = sndCount;
    g_sfdCount   = sfdCount;
    g_animCount  = animCount;
    g_frameCount = frameCount;
    g_loaded     = 1;
    return SEQ_OK;
}

void Seq_Shutdown(void)
{
    if (!g_loaded && g_blob == NULL)
        return;
    seq_free_tables();
    seq_seterr("");
}

int Seq_IsLoaded(void) { return g_loaded; }

int Seq_StateFromName(const char *type)
{
    int i;
    if (!g_loaded || type == NULL)
        return -1;
    for (i = 0; i < g_animCount; i++)
        if (seq_stricmp(g_animNames[i], type))
            return i;
    return -1;
}

static void seq_read_frame(int frameIndex, SeqFrame *out)
{
    const uint8_t *r;

    if (g_frameTable == NULL || frameIndex < 0 || frameIndex >= g_frameCount) {
        out->sfdNameIndex = -1; out->sfdFrameIndex = -1; out->soundIndex = -1;
        out->next = -1; out->duration = 0.0f; out->flags = 0;
        return;
    }
    r = g_frameTable + (size_t)frameIndex * SEQ_FRAME_STRIDE;
    out->sfdNameIndex  = seq_le32(r + 0);
    out->sfdFrameIndex = seq_le32(r + 4);
    out->soundIndex    = seq_le32(r + 8);
    out->next          = seq_le32(r + 12);
    out->duration      = seq_le_float(r + 16);
    out->flags         = (uint16_t)seq_le32(r + 20);
    out->sprType       = (int16_t)(seq_le32(r + 20) >> 16);
}

int Seq_FrameForState(int state, SeqFrame *out)
{
    if (!g_loaded || out == NULL || state < 0 || state >= g_animCount)
        return 0;
    seq_read_frame(g_animStart[state], out);
    return 1;
}

int Seq_StartFrameForState(int state, int *startFrameOut)
{
    if (startFrameOut != NULL)
        *startFrameOut = -1;
    if (!g_loaded || state < 0 || state >= g_animCount)
        return 0;
    if (startFrameOut != NULL)
        *startFrameOut = (int)g_animStart[state];
    return 1;
}

int Seq_FrameAt(int frameIndex, SeqFrame *out)
{
    if (!g_loaded || out == NULL || frameIndex < 0 || frameIndex >= g_frameCount)
        return 0;
    seq_read_frame(frameIndex, out);
    return 1;
}

const char *Seq_SfdName(const SeqFrame *frame)
{
    if (frame == NULL)
        return "";
    if (frame->sfdNameIndex < 0)
        return SEQ_DEFAULT_SFD;
    if (!g_loaded || frame->sfdNameIndex >= g_sfdCount)
        return "";
    return g_sfdNames[frame->sfdNameIndex];
}

seq_result Seq_SfdPath(const SeqFrame *frame, char *out, size_t cap)
{
    const char *name;
    const char *prefix = "sprites\\";
    const char *suffix = ".sfd";
    size_t p = 0, i;

    if (frame == NULL || out == NULL || cap == 0)
        return SEQ_ERR_ARG;
    name = Seq_SfdName(frame);
    if (name[0] == '\0')
        return SEQ_ERR_ARG;

    for (i = 0; prefix[i] != '\0'; i++) { if (p + 1 >= cap) return SEQ_ERR_ARG; out[p++] = prefix[i]; }
    for (i = 0; name[i] != '\0'; i++)   { if (p + 1 >= cap) return SEQ_ERR_ARG; out[p++] = name[i]; }
    for (i = 0; suffix[i] != '\0'; i++) { if (p + 1 >= cap) return SEQ_ERR_ARG; out[p++] = suffix[i]; }
    out[p] = '\0';
    return SEQ_OK;
}

int Seq_SoundCount(void) { return g_loaded ? g_soundCount : 0; }

const char *Seq_SoundName(int index)
{
    if (!g_loaded || index < 0 || index >= g_soundCount)
        return "";
    return g_soundNames[index];
}

int Seq_SoundParams(int index, uint8_t out[3])
{
    if (!g_loaded || out == NULL || index < 0 || index >= g_soundCount)
        return 0;
    out[0] = g_soundParams[index * 3];
    out[1] = g_soundParams[index * 3 + 1];
    out[2] = g_soundParams[index * 3 + 2];
    return 1;
}

int Seq_SoundIndexFromName(const char *name)
{
    int i;
    if (!g_loaded || name == NULL)
        return -1;
    for (i = 0; i < g_soundCount; i++)
        if (seq_stricmp(g_soundNames[i], name))
            return i;
    return -1;
}

seq_result Seq_SoundPath(int index, char *out, size_t cap)
{
    const char *name;
    const char *prefix = "sounds\\";
    const char *suffix = ".wav";
    size_t p = 0, i;

    if (out == NULL || cap == 0)
        return SEQ_ERR_ARG;
    name = Seq_SoundName(index);
    if (name[0] == '\0')
        return SEQ_ERR_ARG;

    for (i = 0; prefix[i] != '\0'; i++) { if (p + 1 >= cap) return SEQ_ERR_ARG; out[p++] = prefix[i]; }
    for (i = 0; name[i] != '\0'; i++)   { if (p + 1 >= cap) return SEQ_ERR_ARG; out[p++] = name[i]; }
    for (i = 0; suffix[i] != '\0'; i++) { if (p + 1 >= cap) return SEQ_ERR_ARG; out[p++] = suffix[i]; }
    out[p] = '\0';
    return SEQ_OK;
}

int Seq_NextFrame(const SeqFrame *frame) { return (frame == NULL) ? -1 : frame->next; }

const char *Seq_AnimName(int state)
{ return (g_loaded && state >= 0 && state < g_animCount) ? g_animNames[state] : ""; }

int Seq_AnimCount(void)  { return g_loaded ? g_animCount  : 0; }
int Seq_SfdCount(void)   { return g_loaded ? g_sfdCount   : 0; }
int Seq_FrameCount(void) { return g_loaded ? g_frameCount : 0; }

const char *Seq_StatusText(seq_result r)
{
    switch (r) {
        case SEQ_OK:           return "ok";
        case SEQ_ERR_RESOURCE: return "resource: ANIMS.SEQ unavailable";
        case SEQ_ERR_FORMAT:   return "format: malformed SEQ";
        case SEQ_ERR_MEMORY:   return "memory: allocation refused";
        case SEQ_ERR_ARG:      return "argument: bad";
        default:               return "unknown";
    }
}

const char *Seq_LastError(void) { return g_err; }
