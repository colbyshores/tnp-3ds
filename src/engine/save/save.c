/*
 * save.c — see save.h.
 *
 * PAYLOAD, in order: from; rules; player/camera/target/song; powers, flags, random state,
 * enter time, score; pdd; globals; current level; u8 count and that many other levels;
 * respawn (u8 present, then from, player, globals, pdd, level); u32 end mark.
 *   level   name, clock, u16 cursor, actors, messages, processes, faces
 *   actor   u8 0 = identical to Entity_Init, 1 = 14-byte mask of the dwords that differ
 *           from it, then those dwords
 *   value   u8 tag, then 4 bytes; a string is its id, or -1 and the text itself
 * Nothing in the file is an address of this process.
 *
 * Provenance: spec-derived (GPL v2 posture), see save.h.
 */
#include "save.h"

#include <string.h>

#include "config/userdef.h"
#include "pal.h"

#define DWORDS     (ENTITY_SIZE_BYTES / 4u)
#define MASK_BYTES ((DWORDS + 7u) / 8u)
#define END_MARK   0x454e4f44u              /* "DONE" */

const char *Save_ResultText(SaveResult r)
{
    switch (r) {
    case SAVE_OK:            return "ok";
    case SAVE_NOT_FOUND:     return "not found";
    case SAVE_IO:            return "the file cannot be read or written";
    case SAVE_CORRUPT:       return "the file is damaged";
    case SAVE_WRONG_VERSION: return "made by another version of the game";
    default:                 return "out of memory";
    }
}

/* The rules a retail save stores, in its order (0x47db10, 0x47dbf0). */
const char *Save_RuleName(int i)
{
    static const char *const names[SAVE_RULES] = {
        "rule_skill", "rule_monsters", "rule_friendlyfire", "rule_respawn", "rule_teammode",
        "rule_gameflags", "rule_maxplayers", "rule_netgame", "rule_timelimit",
        "rule_scorelimit", "rule_handicap"
    };
    return i >= 0 && i < SAVE_RULES ? names[i] : NULL;
}

void Save_LevelFree(SaveLevel *s)
{
    if (s == NULL)
        return;
    PAL_Mem_Free(s->faceFlags);
    PAL_Mem_Free(s->faceTexture);
    PAL_Mem_Free(s);
}

void Save_GameFree(SaveGame *g)
{
    int i;

    if (g == NULL)
        return;
    Save_LevelFree(g->current);
    Save_LevelFree(g->respawn.level);
    for (i = 0; i < SAVE_LEVELS_MAX; i++)
        Save_LevelFree(g->levels[i]);
    PAL_Mem_Free(g);
}

uint32_t Save_Crc32(uint32_t crc, const void *data, size_t n)
{
    static uint32_t table[256];
    const uint8_t  *p = (const uint8_t *)data;

    if (table[1] == 0u) {
        uint32_t i, k, c;
        for (i = 0; i < 256u; i++) {
            for (c = i, k = 0; k < 8u; k++)
                c = (c & 1u) != 0u ? 0xedb88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    }
    crc = ~crc;
    while (n-- > 0u)
        crc = table[(crc ^ *p++) & 0xffu] ^ (crc >> 8);
    return ~crc;
}

static uint32_t scripts_crc(const PcodeObject *o)
{
    return o != NULL ? Save_Crc32(0u, o->blob, o->blobSize) : 0u;
}

#define FILE_NAME "TNPSAVE0.SAV"

void Save_Path(int slot, char out[32])
{
    static const char base[] = USERDEF_FOLDER "/" FILE_NAME;

    memcpy(out, base, sizeof base);
    out[sizeof base - sizeof FILE_NAME + 7u] = (char)('0' + (slot >= 0 && slot <= 9 ? slot : 0));
}

static int g_beside;                /* saved games of earlier versions could not be moved into the folder */

/* Where the slot's file is: in the folder, or still beside it. */
static void find(int slot, char out[32])
{
    Save_Path(slot, out);
    if (g_beside && !PAL_FS_Exists(out) && PAL_FS_Exists(out + sizeof USERDEF_FOLDER))
        memmove(out, out + sizeof USERDEF_FOLDER, 32u - sizeof USERDEF_FOLDER);
}

void Save_MoveOld(void)
{
    char path[32];
    int  slot;

    g_beside = 0;
    for (slot = SAVE_SLOT_FIRST; slot <= SAVE_SLOT_QUICK; slot++) {
        const char *old = path + sizeof USERDEF_FOLDER;     /* the same without the folder */

        Save_Path(slot, path);
        if (PAL_FS_Exists(old) && !PAL_FS_Exists(path) &&
            (!Userdef_MakeFolder() || PAL_FS_Rename(old, path) != PAL_OK))
            g_beside = 1;
    }
}

/* ---- writing --------------------------------------------------------------- */

/* Without a file it only measures: the header, which comes first, holds the size and
 * checksum of what follows. */
typedef struct Out {
    pal_file f;                     /* PAL_FILE_NONE = measure */
    uint32_t size, crc;
    int      failed;
    size_t   used;
    uint8_t  buf[4096];
} Out;

static void out_flush(Out *o)
{
    if (o->used == 0u)
        return;
    o->crc = Save_Crc32(o->crc, o->buf, o->used);
    if (o->f != PAL_FILE_NONE && PAL_FS_Write(o->f, o->buf, o->used) != o->used)
        o->failed = 1;
    o->size += (uint32_t)o->used;
    o->used = 0u;
}

static void out_bytes(Out *o, const void *p, size_t n)
{
    const uint8_t *b = (const uint8_t *)p;

    while (n > 0u) {
        size_t k = sizeof o->buf - o->used;

        if (k > n)
            k = n;
        memcpy(o->buf + o->used, b, k);
        o->used += k;
        b += k;
        n -= k;
        if (o->used == sizeof o->buf)
            out_flush(o);
    }
}

static void put32(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)v;          b[1] = (uint8_t)(v >> 8);
    b[2] = (uint8_t)(v >> 16);  b[3] = (uint8_t)(v >> 24);
}

static void out_u8(Out *o, uint32_t v)  { uint8_t b = (uint8_t)v; out_bytes(o, &b, 1u); }
static void out_u16(Out *o, uint32_t v) { uint8_t b[4]; put32(b, v); out_bytes(o, b, 2u); }
static void out_u32(Out *o, uint32_t v) { uint8_t b[4]; put32(b, v); out_bytes(o, b, 4u); }
static void out_i32(Out *o, int32_t v)  { out_u32(o, (uint32_t)v); }
static void out_f32(Out *o, float v)    { uint32_t u; memcpy(&u, &v, 4u); out_u32(o, u); }

/* Fixed-width text; bytes after the NUL are written as zero. */
static void out_text(Out *o, const char *s, size_t cap)
{
    size_t n = 0;

    while (n + 1u < cap && s[n] != '\0')
        n++;
    out_bytes(o, s, n);
    for (; n < cap; n++)
        out_u8(o, 0u);
}

/* Id of exactly this text, or -1. (Object_StringIndex ignores case and answers 0 for a
 * text it does not know.) */
static int32_t string_id(const PcodeObject *scripts, const char *text)
{
    uint32_t i, n = scripts != NULL ? Object_StringCount(scripts) +
                                      Object_ServiceCount(scripts) : 0u;

    for (i = 0; i < n; i++) {
        const char *s = Object_String(scripts, (int32_t)i);

        if (s != NULL && (s == text || strcmp(s, text) == 0))
            return (int32_t)i;
    }
    return -1;
}

static void out_value(Out *o, const PcodeValue *v, const PcodeObject *scripts)
{
    int32_t id;
    size_t  n;

    if (v->tag == (uint8_t)PCV_STRING && v->v.s == NULL) {
        out_u8(o, PCV_VOID);
        return;
    }
    out_u8(o, v->tag);
    if (v->tag == (uint8_t)PCV_VOID)
        return;
    if (v->tag != (uint8_t)PCV_STRING) {
        out_u32(o, v->v.code);      /* the bits, whatever they mean */
        return;
    }
    id = string_id(scripts, v->v.s);
    out_i32(o, id);
    if (id < 0) {
        n = strlen(v->v.s);
        if (n > 255u)
            n = 255u;
        out_u8(o, (uint32_t)n);
        out_bytes(o, v->v.s, n);
    }
}

static void out_values(Out *o, const PcodeValue *v, int n, const PcodeObject *scripts)
{
    int i;

    for (i = 0; i < n; i++)
        out_value(o, &v[i], scripts);
}

static void out_section(Out *o, const EnginePddSection *s)
{
    int i;

    out_u16(o, (uint32_t)s->count);
    out_u16(o, (uint32_t)s->current);
    for (i = 0; i < s->count; i++) {
        out_i32(o, s->page[i]);
        out_u8(o, s->seen[i]);
    }
}

static void out_pdd(Out *o, const EnginePdd *p)
{
    out_section(o, &p->maps);
    out_section(o, &p->notes);
}

static uint32_t entity_dword(const Entity *e, unsigned i)
{
    uint32_t v;

    memcpy(&v, e->bytes + 4u * i, sizeof v);
    return v;
}

static void out_actor(Out *o, const Entity *e, const Entity *fresh)
{
    uint8_t  mask[MASK_BYTES] = { 0 };
    unsigned i;

    if (memcmp(e, fresh, sizeof *e) == 0) {
        out_u8(o, 0u);
        return;
    }
    for (i = 0; i < DWORDS; i++)
        if (entity_dword(e, i) != entity_dword(fresh, i))
            mask[i / 8u] |= (uint8_t)(1u << (i % 8u));
    out_u8(o, 1u);
    out_bytes(o, mask, sizeof mask);
    for (i = 0; i < DWORDS; i++)
        if ((mask[i / 8u] >> (i % 8u) & 1u) != 0u)
            out_u32(o, entity_dword(e, i));
}

static void out_process(Out *o, const WorldCoroutine *c, const PcodeObject *scripts)
{
    int i;

    out_u16(o, (uint32_t)c->owner);
    if (c->owner == 0)
        return;
    out_u32(o, (uint32_t)c->pc);
    out_u16(o, (uint32_t)c->sp);
    out_u16(o, (uint32_t)c->localCount);
    out_u16(o, (uint32_t)c->localsBase);
    out_u16(o, (uint32_t)c->frameDepth);
    out_values(o, c->stack, c->sp, scripts);
    out_values(o, c->locals, PC_LOCALS_MAX, scripts);
    for (i = 0; i < PC_FRAME_MAX && i <= c->frameDepth; i++) {
        const PcodeFrame *f = &c->frames[i];

        out_u8(o, f->selfPoolBase != NULL);
        if (f->selfPoolBase == NULL)
            continue;
        out_u32(o, (uint32_t)f->returnPc);
        out_u16(o, (uint32_t)f->savedLocalCount);
        out_u16(o, (uint32_t)f->localsBase);
        out_u16(o, (uint32_t)f->selfIndex);
    }
}

static void out_level(Out *o, const SaveLevel *s, const PcodeObject *scripts)
{
    Entity   fresh;
    uint32_t i, n = 0;
    int      k;

    out_text(o, s->name, sizeof s->name);
    out_f32(o, s->time);
    out_u16(o, s->cursor);
    Entity_Init(&fresh);
    for (i = 0; i < ENTITY_MAX_SLOTS; i++)
        out_actor(o, &s->slots[i], &fresh);
    for (i = 0; i < WORLD_MSG_MAX; i++)     /* a non-zero `next` marks an entry used */
        n += s->msgs[i].next != 0;
    out_u16(o, n);
    for (i = 0; i < WORLD_MSG_MAX; i++) {
        if (s->msgs[i].next == 0)
            continue;
        out_u16(o, i);
        out_i32(o, s->msgs[i].type);
        for (k = 0; k < 4; k++)
            out_f32(o, s->msgs[i].p[k]);
        out_i32(o, s->msgs[i].next);
    }
    for (i = 0; i < WORLD_COROUTINE_MAX; i++)
        out_process(o, &s->procs[i], scripts);
    out_u32(o, s->faceCount);
    for (i = 0; i < s->faceCount; i++) {
        out_u32(o, s->faceFlags[i]);
        out_u16(o, s->faceTexture[i]);
    }
}

static void out_game(Out *o, const SaveGame *g, const PcodeObject *scripts)
{
    int i, n = 0;

    out_text(o, g->from, sizeof g->from);
    for (i = 0; i < SAVE_RULES; i++)
        out_f32(o, g->rule[i]);
    out_i32(o, g->player);
    out_i32(o, g->camera);
    out_i32(o, g->cameraTarget);
    out_i32(o, g->song);
    out_u32(o, g->powers);
    out_u32(o, g->playerFlags);
    out_u32(o, g->randSeed);
    out_f32(o, g->enterTime);
    out_i32(o, g->score);
    out_pdd(o, &g->pdd);
    out_values(o, g->globals, PC_GLOBALS_MAX, scripts);
    out_level(o, g->current, scripts);
    for (i = 0; i < SAVE_LEVELS_MAX; i++)
        n += g->levels[i] != NULL;
    out_u8(o, (uint32_t)n);
    for (i = 0; i < SAVE_LEVELS_MAX; i++)
        if (g->levels[i] != NULL)
            out_level(o, g->levels[i], scripts);
    out_u8(o, g->respawn.level != NULL);
    if (g->respawn.level != NULL) {
        out_text(o, g->respawn.from, sizeof g->respawn.from);
        out_i32(o, g->respawn.player);
        out_values(o, g->respawn.globals, PC_GLOBALS_MAX, scripts);
        out_pdd(o, &g->respawn.pdd);
        out_level(o, g->respawn.level, scripts);
    }
    out_u32(o, END_MARK);
    out_flush(o);
}

static void header_text(uint8_t *to, const char *s, size_t cap)
{
    size_t n = 0;

    memset(to, 0, cap);
    for (; n + 1u < cap && s[n] != '\0'; n++)
        to[n] = (uint8_t)s[n];
}

SaveResult Save_Write(int slot, const SaveGame *g, const PcodeObject *scripts)
{
    char     path[32], temp[32];
    uint8_t  h[SAVE_HEADER_BYTES] = "TNPS";
    uint32_t clock, size, crc;
    pal_file f = PAL_FILE_NONE;
    Out     *o;
    int      ok;

    if (g == NULL || g->current == NULL || scripts == NULL || slot < SAVE_SLOT_FIRST || slot > SAVE_SLOT_QUICK)
        return SAVE_IO;
    o = (Out *)PAL_Mem_Alloc(sizeof *o);
    if (o == NULL)
        return SAVE_NO_MEMORY;
    o->f = PAL_FILE_NONE;
    out_game(o, g, scripts);
    size = o->size;
    crc = o->crc;

    h[4] = SAVE_VERSION;
    put32(h + 8, size);
    put32(h + 12, crc);
    put32(h + 16, scripts_crc(scripts));
    header_text(h + 20, g->description, SAVE_DESC_MAX);
    header_text(h + 20 + SAVE_DESC_MAX, g->current->name, WORLD_LEVEL_NAME);
    memcpy(&clock, &g->current->time, sizeof clock);
    put32(h + SAVE_HEADER_BYTES - 8, clock);
    put32(h + SAVE_HEADER_BYTES - 4, Save_Crc32(0u, h, SAVE_HEADER_BYTES - 4u));

    Save_Path(slot, path);
    memcpy(temp, path, sizeof temp);
    memcpy(strchr(temp, '.'), ".TMP", 5u);
    ok = Userdef_MakeFolder() && PAL_FS_OpenMode(temp, &f, NULL, PAL_FS_WRITE) == PAL_OK;
    if (ok) {
        memset(o, 0, sizeof *o);
        o->f = f;
        ok = PAL_FS_Write(f, h, sizeof h) == sizeof h;
        if (ok)
            out_game(o, g, scripts);
        ok = ok && !o->failed && o->size == size && o->crc == crc;
        ok = PAL_FS_Flush(f) == PAL_OK && ok;   /* the last of it may not fit the card */
        PAL_FS_Close(f);
        ok = ok && PAL_FS_Rename(temp, path) == PAL_OK;
        if (!ok)
            (void)PAL_FS_Remove(temp);  /* the disk may be full */
    }
    PAL_Mem_Free(o);
    return ok ? SAVE_OK : SAVE_IO;
}

/* ---- reading --------------------------------------------------------------- */

typedef struct In {
    const uint8_t *p, *end;
    int            bad;             /* ran out, or a value no save can hold */
    int            oom;             /* bad because of memory */
} In;

static const uint8_t *in_take(In *in, size_t n)
{
    const uint8_t *p = in->p;

    if (in->bad || (size_t)(in->end - p) < n) {
        in->bad = 1;
        return NULL;
    }
    in->p += n;
    return p;
}

static uint32_t get32(const uint8_t *b)
{
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

static uint32_t in_u8(In *in)
{ const uint8_t *b = in_take(in, 1u); return b != NULL ? b[0] : 0u; }
static uint32_t in_u16(In *in)
{ const uint8_t *b = in_take(in, 2u); return b != NULL ? (uint32_t)b[0] | (uint32_t)b[1] << 8 : 0u; }
static uint32_t in_u32(In *in)
{ const uint8_t *b = in_take(in, 4u); return b != NULL ? get32(b) : 0u; }
static int32_t in_i32(In *in) { return (int32_t)in_u32(in); }

/* A clock or a rule is never infinite or NaN. */
static float in_f32(In *in)
{
    uint32_t u = in_u32(in);
    float    v;

    if ((u & 0x7f800000u) == 0x7f800000u) {
        in->bad = 1;
        u = 0u;
    }
    memcpy(&v, &u, sizeof v);
    return v;
}

/* A whole number in [lo, hi]. */
static int in_range(In *in, int32_t v, int32_t lo, int32_t hi)
{
    if (v < lo || v > hi) {
        in->bad = 1;
        return lo;
    }
    return v;
}

/* Level names end up in file paths. */
static void in_name(In *in, char out[WORLD_LEVEL_NAME], int mayBeEmpty)
{
    const uint8_t *b = in_take(in, WORLD_LEVEL_NAME);
    int            i;

    out[0] = '\0';
    if (b == NULL)
        return;
    for (i = 0; i < WORLD_LEVEL_NAME && b[i] != 0u; i++)
        if (b[i] <= ' ' || b[i] > '~' || strchr("/\\:.%", b[i]) != NULL)
            in->bad = 1;
    if (i == WORLD_LEVEL_NAME || (i == 0 && !mayBeEmpty))
        in->bad = 1;
    if (!in->bad)
        memcpy(out, b, (size_t)i + 1u);
}

/* Text the script object does not hold (a player's name) lives here for good: script
 * values of the running game point at it. Only as many distinct texts exist as the game
 * makes; those of a file that is refused are taken out again. NULL when full. */
static size_t g_textUsed;

static const char *keep_text(const uint8_t *b, size_t n)
{
    static char pool[4096];
    size_t      used = g_textUsed, at = 0;

    while (at < used) {
        size_t len = strlen(pool + at);

        if (len == n && memcmp(pool + at, b, n) == 0)
            return pool + at;
        at += len + 1u;
    }
    if (n + 1u > sizeof pool - used)
        return NULL;
    memcpy(pool + used, b, n);
    pool[used + n] = '\0';
    g_textUsed = used + n + 1u;
    return pool + at;
}

static void in_value(In *in, PcodeValue *v, const PcodeObject *scripts)
{
    uint32_t tag = in_u8(in);

    memset(v, 0, sizeof *v);
    if (tag > (uint32_t)PCV_STRING_INDEX)
        in->bad = 1;
    if (in->bad || tag == (uint32_t)PCV_VOID)
        return;
    v->tag = (uint8_t)tag;
    v->v.code = in_u32(in);
    if (tag == (uint32_t)PCV_STRING) {
        int32_t        id = v->v.i;
        const uint8_t *b;
        size_t         n;

        v->v.s = "";
        if (id >= 0) {
            const char *s = scripts != NULL ? Object_String(scripts, id) : NULL;

            if (s == NULL)
                in->bad = 1;
            else
                v->v.s = s;
        } else {
            n = in_u8(in);
            b = in_take(in, n);
            if (b != NULL && memchr(b, 0, n) != NULL)
                in->bad = 1;
            else if (b != NULL && (v->v.s = keep_text(b, n)) == NULL)
                in->oom = in->bad = 1;
        }
    }
}

static void in_values(In *in, PcodeValue *v, int n, const PcodeObject *scripts)
{
    int i;

    for (i = 0; i < n && !in->bad; i++)
        in_value(in, &v[i], scripts);
}

static void in_section(In *in, EnginePddSection *s)
{
    int i;

    s->count = in_range(in, (int32_t)in_u16(in), 0, ENGINE_PDD_PAGES_MAX);
    s->current = in_range(in, (int32_t)in_u16(in), 0, s->count > 0 ? s->count - 1 : 0);
    for (i = 0; i < s->count; i++) {
        s->page[i] = in_i32(in);
        s->seen[i] = in_u8(in) != 0u;
    }
}

static void in_pdd(In *in, EnginePdd *p)
{
    in_section(in, &p->maps);
    in_section(in, &p->notes);
    p->openSection = -1;
}

static void in_actor(In *in, Entity *e, const Entity *fresh)
{
    const uint8_t *mask;
    unsigned       i;

    *e = *fresh;
    switch (in_u8(in)) {
    case 0u: return;
    case 1u: break;
    default: in->bad = 1; return;
    }
    mask = in_take(in, MASK_BYTES);
    for (i = 0; mask != NULL && i < DWORDS && !in->bad; i++) {
        if ((mask[i / 8u] >> (i % 8u) & 1u) != 0u) {
            uint32_t v = in_u32(in);
            memcpy(e->bytes + 4u * i, &v, sizeof v);
        }
    }
}

static void in_process(In *in, WorldCoroutine *c, const PcodeObject *scripts,
                       EntityPool *pool)
{
    int32_t codeEnd = scripts != NULL ? (int32_t)scripts->codeSize - 1 : 0;
    int     i;

    c->owner = in_range(in, (int32_t)in_u16(in), 0, ENTITY_MAX_SLOTS);
    if (c->owner == 0)
        return;
    c->pc         = (size_t)in_range(in, in_i32(in), 0, codeEnd);
    c->sp         = in_range(in, (int32_t)in_u16(in), 0, PC_STACK_MAX);
    c->localCount = in_range(in, (int32_t)in_u16(in), 0, PC_LOCALS_MAX);
    c->localsBase = in_range(in, (int32_t)in_u16(in), 0, PC_LOCALS_MAX - c->localCount);
    c->frameDepth = in_range(in, (int32_t)in_u16(in), 1, PC_FRAME_MAX);
    in_values(in, c->stack, c->sp, scripts);
    in_values(in, c->locals, PC_LOCALS_MAX, scripts);
    for (i = 0; i < PC_FRAME_MAX && i <= c->frameDepth && !in->bad; i++) {
        PcodeFrame *f = &c->frames[i];

        if (in_u8(in) == 0u)
            continue;
        f->returnPc        = (size_t)in_range(in, in_i32(in), 0, codeEnd);
        f->savedLocalCount = in_range(in, (int32_t)in_u16(in), 0, PC_LOCALS_MAX);
        f->localsBase      = in_range(in, (int32_t)in_u16(in), 0,
                                      PC_LOCALS_MAX - f->savedLocalCount);
        f->selfIndex       = in_range(in, (int32_t)in_u16(in), 0, ENTITY_MAX_SLOTS - 1);
        f->selfPoolCount   = ENTITY_MAX_SLOTS;
        f->selfPoolBase    = Entity_VMSelf(pool, 0);
        f->selfEntity      = Entity_VMSelf(pool, f->selfIndex);
    }
}

static SaveLevel *in_level(In *in, const PcodeObject *scripts, EntityPool *pool)
{
    SaveLevel *s;
    Entity     fresh;
    uint32_t   i, n;
    int        k;

    if (in->bad)
        return NULL;
    s = (SaveLevel *)PAL_Mem_Alloc(sizeof *s);
    if (s == NULL) {
        in->oom = in->bad = 1;
        return NULL;
    }
    in_name(in, s->name, 0);
    s->time = in_f32(in);
    s->cursor = (uint32_t)in_range(in, (int32_t)in_u16(in), 0, ENTITY_MAX_SLOTS - 1);
    Entity_Init(&fresh);
    for (i = 0; i < ENTITY_MAX_SLOTS && !in->bad; i++) {
        in_actor(in, &s->slots[i], &fresh);
        s->liveCount += Entity_HasFlag(&s->slots[i], ENTITY_FLAG_IN_USE) ? 1u : 0u;
    }
    n = (uint32_t)in_range(in, (int32_t)in_u16(in), 0, WORLD_MSG_MAX - 1);
    for (i = 0; i < n && !in->bad; i++) {
        WorldMsg *m = &s->msgs[in_range(in, (int32_t)in_u16(in), 1, WORLD_MSG_MAX - 1)];

        m->type = in_i32(in);
        for (k = 0; k < 4; k++) {
            uint32_t bits = in_u32(in);     /* scripts pass flags in these, not only numbers */
            memcpy(&m->p[k], &bits, sizeof bits);
        }
        if (m->next != 0)               /* the entry was there already */
            in->bad = 1;
        m->next = in_range(in, in_i32(in), -1, WORLD_MSG_MAX - 1);
        if (m->next == 0)               /* that means unused */
            in->bad = 1;
    }
    for (i = 0; i < WORLD_COROUTINE_MAX && !in->bad; i++)
        in_process(in, &s->procs[i], scripts, pool);
    n = in_u32(in);
    if (!in->bad && n > (size_t)(in->end - in->p) / 6u)
        in->bad = 1;
    if (!in->bad && n > 0u) {
        s->faceFlags   = (uint32_t *)PAL_Mem_Alloc(n * sizeof(uint32_t));
        s->faceTexture = (uint16_t *)PAL_Mem_Alloc(n * sizeof(uint16_t));
        if (s->faceFlags == NULL || s->faceTexture == NULL)
            in->oom = in->bad = 1;
        for (i = 0; i < n && !in->bad; i++) {
            s->faceFlags[i]   = in_u32(in);
            s->faceTexture[i] = (uint16_t)in_u16(in);
        }
        s->faceCount = n;
    }
    if (in->bad) {
        Save_LevelFree(s);
        return NULL;
    }
    return s;
}

/* A slot number that names a live actor of the level, or -1. */
static int in_actor_slot(In *in, int v, const SaveLevel *s)
{
    v = in_range(in, v, -1, ENTITY_MAX_SLOTS - 1);
    if (!in->bad && v >= 0 && !Entity_HasFlag(&s->slots[v], ENTITY_FLAG_IN_USE))
        in->bad = 1;
    return v;
}

static void in_game(In *in, SaveGame *g, const PcodeObject *scripts, EntityPool *pool)
{
    int i, n, player, camera;

    in_name(in, g->from, 1);
    for (i = 0; i < SAVE_RULES; i++)
        g->rule[i] = in_f32(in);
    player = in_i32(in);
    camera = in_i32(in);
    g->cameraTarget = in_range(in, in_i32(in), -1, ENTITY_MAX_SLOTS - 1);
    g->song = in_i32(in);
    g->powers = in_u32(in);
    g->playerFlags = in_u32(in);
    g->randSeed = in_u32(in);
    g->enterTime = in_f32(in);
    g->score = in_i32(in);
    in_pdd(in, &g->pdd);
    in_values(in, g->globals, PC_GLOBALS_MAX, scripts);
    g->current = in_level(in, scripts, pool);
    if (in->bad)
        return;
    g->player = in_actor_slot(in, player, g->current);
    if (g->player < 0)
        in->bad = 1;                    /* no game without its player */
    g->camera = in_actor_slot(in, camera, g->current);
    n = in_range(in, (int32_t)in_u8(in), 0, SAVE_LEVELS_MAX);
    for (i = 0; i < n && !in->bad; i++)
        g->levels[i] = in_level(in, scripts, pool);
    g->respawn.player = -1;
    if (in_u8(in) != 0u) {
        in_name(in, g->respawn.from, 1);
        player = in_i32(in);
        in_values(in, g->respawn.globals, PC_GLOBALS_MAX, scripts);
        in_pdd(in, &g->respawn.pdd);
        g->respawn.level = in_level(in, scripts, pool);
        if (!in->bad)
            g->respawn.player = in_actor_slot(in, player, g->respawn.level);
    }
    if (in_u32(in) != END_MARK || in->p != in->end)
        in->bad = 1;
}

static SaveResult check_header(const uint8_t *h, size_t size, SaveInfo *info)
{
    if (size < SAVE_HEADER_BYTES || memcmp(h, "TNPS", 4u) != 0)
        return SAVE_CORRUPT;
    if (h[4] != SAVE_VERSION || h[5] != 0u)
        return SAVE_WRONG_VERSION;
    if (get32(h + SAVE_HEADER_BYTES - 4) != Save_Crc32(0u, h, SAVE_HEADER_BYTES - 4u))
        return SAVE_CORRUPT;
    if (info != NULL) {
        uint32_t clock = get32(h + SAVE_HEADER_BYTES - 8);
        int      i;

        memcpy(info->description, h + 20, SAVE_DESC_MAX);
        info->description[SAVE_DESC_MAX - 1] = '\0';
        for (i = 0; info->description[i] != '\0'; i++)      /* it is drawn as text */
            if (info->description[i] < ' ' || info->description[i] > '~')
                info->description[i] = '?';
        memcpy(info->level, h + 20 + SAVE_DESC_MAX, WORLD_LEVEL_NAME);
        info->level[WORLD_LEVEL_NAME - 1] = '\0';
        memcpy(&info->time, &clock, sizeof info->time);
    }
    return SAVE_OK;
}

SaveResult Save_Parse(const void *file, size_t size, const PcodeObject *scripts,
                      EntityPool *pool, SaveGame **out)
{
    const uint8_t *b = (const uint8_t *)file;
    SaveInfo       info;
    SaveGame      *g;
    In             in;
    SaveResult     r;
    size_t         textUsed = g_textUsed;

    *out = NULL;
    r = check_header(b, size, &info);
    if (r != SAVE_OK)
        return r;
    in.p = b + SAVE_HEADER_BYTES;
    in.end = b + size;
    in.bad = in.oom = 0;
    if (get32(b + 8) != size - SAVE_HEADER_BYTES ||
        get32(b + 12) != Save_Crc32(0u, in.p, size - SAVE_HEADER_BYTES))
        return SAVE_CORRUPT;
    if (scripts == NULL || get32(b + 16) != scripts_crc(scripts))
        return SAVE_WRONG_VERSION;
    g = (SaveGame *)PAL_Mem_Alloc(sizeof *g);
    if (g == NULL)
        return SAVE_NO_MEMORY;
    memcpy(g->description, info.description, sizeof g->description);
    in_game(&in, g, scripts, pool);
    if (in.bad) {
        g_textUsed = textUsed;
        Save_GameFree(g);
        return in.oom ? SAVE_NO_MEMORY : SAVE_CORRUPT;
    }
    *out = g;
    return SAVE_OK;
}

SaveResult Save_Read(int slot, const PcodeObject *scripts, EntityPool *pool, SaveGame **out)
{
    char       path[32];
    void      *file = NULL;
    size_t     size = 0;
    SaveResult r;

    *out = NULL;
    if (slot < SAVE_SLOT_FIRST || slot > SAVE_SLOT_QUICK)
        return SAVE_NOT_FOUND;
    find(slot, path);
    if (!PAL_FS_Exists(path))
        return SAVE_NOT_FOUND;
    if (PAL_FS_LoadFile(path, &file, &size) != PAL_OK || file == NULL)
        return SAVE_IO;
    r = Save_Parse(file, size, scripts, pool, out);
    PAL_FS_FreeFile(file);
    return r;
}

int Save_Describe(int slot, SaveInfo *out)
{
    char     path[32];
    uint8_t  h[SAVE_HEADER_BYTES];
    pal_file f = PAL_FILE_NONE;
    size_t   size = 0, n;

    memset(out, 0, sizeof *out);
    if (slot < SAVE_SLOT_FIRST || slot > SAVE_SLOT_QUICK)
        return 0;
    find(slot, path);
    if (PAL_FS_Open(path, &f, &size) != PAL_OK || f == PAL_FILE_NONE)
        return 0;
    n = PAL_FS_Read(f, h, sizeof h);
    PAL_FS_Close(f);
    return check_header(h, n, out) == SAVE_OK;
}
