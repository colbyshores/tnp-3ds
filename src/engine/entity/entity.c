/*
 * entity.c — the 444-byte runtime Entity, its 512-slot pool, and the map
 * world-actor spawn pass. Subsystem 7 (ENT), Phase 3.
 *
 * Everything in this file is either a pinned byte layout or a pinned behaviour;
 * the grades and citations live in entity.h. No libc beyond <stdint.h>,
 * <stddef.h> and <string.h> (memcpy for float/bit punning only), no PAL, no
 * zone, no resource: the module is pure computation over caller-owned memory.
 */
#include "entity.h"

#include <stddef.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Little-endian primitives                                            */
/* ------------------------------------------------------------------ */

/*
 * The retail entity lives in x86 memory, so its bytes are little-endian. Reading
 * and writing byte-wise keeps the port's buffer byte-identical to the original on
 * any host, and avoids both alignment and strict-aliasing exposure. The pcode VM
 * does the same thing (pc_rd32/pc_wr32 in pcode/vm.c), so a buffer written here
 * is readable there member-for-member.
 */
static uint32_t ent_rd32(const uint8_t *p)
{
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static void ent_wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static float ent_bits_to_float(uint32_t bits)
{
    float f;
    memcpy(&f, &bits, sizeof f);
    return f;
}

static uint32_t ent_float_to_bits(float f)
{
    uint32_t bits;
    memcpy(&bits, &f, sizeof bits);
    return bits;
}

/* ------------------------------------------------------------------ */
/* Small string helpers (no libc strcasecmp: it is not portable)       */
/* ------------------------------------------------------------------ */

static int ent_lower(int c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A' + 'a';
    }
    return c;
}

/* Case-insensitive compare of two NUL-terminated strings, like the engine's
 * __strcmpi used by every KV lookup. */
static int ent_stricmp(const char *a, const char *b)
{
    for (;;) {
        int ca = ent_lower((unsigned char)*a);
        int cb = ent_lower((unsigned char)*b);
        if (ca != cb) {
            return ca - cb;
        }
        if (ca == 0) {
            return 0;
        }
        a++;
        b++;
    }
}

/*
 * Compare a fixed 32-byte KV field against a NUL-terminated name, case-insensitively.
 * The KV fields are char[MAP_KV_LEN] and are NUL-padded by the writer, but the
 * comparison stops at the first difference or the end of the field either way, so
 * an unterminated field cannot run past it. This is what Map_FindKey does
 * (map.c map_streq_ni).
 */
static int ent_field_is(const char *field, size_t fieldLen, const char *name)
{
    size_t i;

    for (i = 0; i < fieldLen; i++) {
        int ca = ent_lower((unsigned char)field[i]);
        int cb = (name[i] == '\0') ? 0 : ent_lower((unsigned char)name[i]);
        if (ca != cb) {
            return 0;
        }
        if (ca == 0) {
            return 1;
        }
    }
    return name[fieldLen] == '\0';
}

/* Copy a possibly-unterminated 32-byte field into a guaranteed-C string. */
static void ent_field_copy(const char *field, size_t fieldLen, char *out, size_t cap)
{
    size_t n = 0;

    while (n + 1 < cap && n < fieldLen && field[n] != '\0') {
        out[n] = field[n];
        n++;
    }
    out[n] = '\0';
}

/* ------------------------------------------------------------------ */
/* Float-token scan                                                    */
/* ------------------------------------------------------------------ */

/*
 * Parse the first float token of `s` and return how many bytes it consumed (0
 * when there is none). This is the port's equivalent of the CRT float scanner
 * the spawn-key handlers call (FUN_004acd30): leading blanks, an optional sign,
 * digits, an optional fraction and an optional exponent, stopping at the first
 * character that cannot continue the number. Hand-rolled rather than strtod so
 * this object pulls in no libc entry point.
 */
static size_t ent_scan_float(const char *s, float *out)
{
    size_t i = 0;
    size_t first;
    int    negative = 0;
    double value = 0.0;
    long   fracDigits = 0;
    long   exponent = 0;
    int    haveDigits = 0;
    double scale;
    long   k;

    while (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r') {
        i++;
    }
    if (s[i] == '+' || s[i] == '-') {
        negative = (s[i] == '-');
        i++;
    }
    first = i;
    while (s[i] >= '0' && s[i] <= '9') {
        value = value * 10.0 + (double)(s[i] - '0');
        haveDigits = 1;
        i++;
    }
    if (s[i] == '.') {
        i++;
        while (s[i] >= '0' && s[i] <= '9') {
            value = value * 10.0 + (double)(s[i] - '0');
            haveDigits = 1;
            fracDigits++;
            i++;
        }
    }
    if (!haveDigits) {
        /* A bare sign or a non-numeric value: the engine's scanner yields 0 and
         * consumes nothing meaningful; report "no token" so callers can skip. */
        (void)first;
        return 0;
    }
    if (s[i] == 'e' || s[i] == 'E') {
        size_t  j = i + 1;
        int     expNeg = 0;
        long    expVal = 0;
        int     expDigits = 0;

        if (s[j] == '+' || s[j] == '-') {
            expNeg = (s[j] == '-');
            j++;
        }
        while (s[j] >= '0' && s[j] <= '9') {
            expVal = expVal * 10 + (long)(s[j] - '0');
            expDigits = 1;
            j++;
        }
        if (expDigits) {
            exponent = expNeg ? -expVal : expVal;
            i = j;
        }
    }

    exponent -= fracDigits;
    scale = 1.0;
    if (exponent > 0) {
        for (k = 0; k < exponent && k < 308; k++) {
            scale *= 10.0;
        }
        value *= scale;
    } else if (exponent < 0) {
        for (k = 0; k < -exponent && k < 308; k++) {
            scale *= 10.0;
        }
        value /= scale;
    }
    *out = (float)(negative ? -value : value);
    return i;
}

/* Scan up to `n` floats in sequence (the `centroid` handler's "%g %g %g").
 * Returns how many were parsed; `offsets[j]` receives the j-th value. */
static size_t ent_scan_floats(const char *s, const size_t *offsets, size_t n, Entity *e)
{
    size_t parsed = 0;
    size_t i = 0;
    size_t slot;

    for (slot = 0; slot < n; slot++) {
        float v = 0.0f;
        size_t used = ent_scan_float(s + i, &v);
        if (used == 0) {
            break;
        }
        i += used;
        Entity_SetFloat(e, (unsigned)(offsets[slot] / 4u), v);
        parsed++;
    }
    return parsed;
}

/* ------------------------------------------------------------------ */
/* Member access                                                       */
/* ------------------------------------------------------------------ */

int Entity_MemberOffset(unsigned memberIndex, size_t *outOffset)
{
    if (outOffset == NULL) {
        return ENTITY_ERR_ARG;
    }
    if (memberIndex >= (unsigned)ENTITY_MEMBER_COUNT) {
        return ENTITY_ERR_RANGE;
    }
    *outOffset = (size_t)memberIndex * 4u;
    return ENTITY_OK;
}

uint32_t Entity_GetRaw(const Entity *e, unsigned memberIndex)
{
    size_t off;

    if (e == NULL || Entity_MemberOffset(memberIndex, &off) != ENTITY_OK) {
        return 0;
    }
    return ent_rd32(e->bytes + off);
}

int Entity_SetRaw(Entity *e, unsigned memberIndex, uint32_t bits)
{
    size_t off;

    if (e == NULL) {
        return ENTITY_ERR_ARG;
    }
    if (Entity_MemberOffset(memberIndex, &off) != ENTITY_OK) {
        return ENTITY_ERR_RANGE;
    }
    ent_wr32(e->bytes + off, bits);
    return ENTITY_OK;
}

float Entity_GetFloat(const Entity *e, unsigned memberIndex)
{
    return ent_bits_to_float(Entity_GetRaw(e, memberIndex));
}

int Entity_SetFloat(Entity *e, unsigned memberIndex, float value)
{
    return Entity_SetRaw(e, memberIndex, ent_float_to_bits(value));
}

int32_t Entity_GetInt(const Entity *e, unsigned memberIndex)
{
    return (int32_t)Entity_GetRaw(e, memberIndex);
}

int Entity_SetInt(Entity *e, unsigned memberIndex, int32_t value)
{
    return Entity_SetRaw(e, memberIndex, (uint32_t)value);
}

/* ------------------------------------------------------------------ */
/* Typed accessors for the pinned fields                               */
/* ------------------------------------------------------------------ */

#define ENT_MEMBER(byteOff) ((unsigned)((byteOff) / 4u))

void Entity_SetOrigin(Entity *e, float x, float y, float z)
{
    if (e == NULL) {
        return;
    }
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_ORIGIN_X), x);
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_ORIGIN_Y), y);
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_ORIGIN_Z), z);
}

void Entity_GetOrigin(const Entity *e, float out[3])
{
    if (e == NULL || out == NULL) {
        return;
    }
    out[0] = Entity_GetFloat(e, ENT_MEMBER(ENTITY_O_ORIGIN_X));
    out[1] = Entity_GetFloat(e, ENT_MEMBER(ENTITY_O_ORIGIN_Y));
    out[2] = Entity_GetFloat(e, ENT_MEMBER(ENTITY_O_ORIGIN_Z));
}

void Entity_SetVelocity(Entity *e, float x, float y, float z)
{
    if (e == NULL) {
        return;
    }
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_VELOCITY_X), x);
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_VELOCITY_Y), y);
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_VELOCITY_Z), z);
}

void Entity_GetVelocity(const Entity *e, float out[3])
{
    if (e == NULL || out == NULL) {
        return;
    }
    out[0] = Entity_GetFloat(e, ENT_MEMBER(ENTITY_O_VELOCITY_X));
    out[1] = Entity_GetFloat(e, ENT_MEMBER(ENTITY_O_VELOCITY_Y));
    out[2] = Entity_GetFloat(e, ENT_MEMBER(ENTITY_O_VELOCITY_Z));
}

void Entity_SetAngles(Entity *e, float yaw, float pitch, float roll)
{
    if (e == NULL) {
        return;
    }
    /* Pinned order: +0xa4 yaw, +0xa8 pitch, +0xac roll (entity-axis.md §0). */
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_YAW),   yaw);
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_PITCH), pitch);
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_ROLL),  roll);
}

void Entity_GetAngles(const Entity *e, float out[3])
{
    if (e == NULL || out == NULL) {
        return;
    }
    out[0] = Entity_GetFloat(e, ENT_MEMBER(ENTITY_O_YAW));
    out[1] = Entity_GetFloat(e, ENT_MEMBER(ENTITY_O_PITCH));
    out[2] = Entity_GetFloat(e, ENT_MEMBER(ENTITY_O_ROLL));
}

int32_t Entity_Health(const Entity *e)
{
    return Entity_GetInt(e, ENT_MEMBER(ENTITY_O_HEALTH));
}

void Entity_SetHealth(Entity *e, int32_t health)
{
    Entity_SetInt(e, ENT_MEMBER(ENTITY_O_HEALTH), health);
}

int32_t Entity_KVIndex(const Entity *e)
{
    return Entity_GetInt(e, ENT_MEMBER(ENTITY_O_KV_INDEX));
}

void Entity_SetKVIndex(Entity *e, int32_t worldActorIndex)
{
    Entity_SetInt(e, ENT_MEMBER(ENTITY_O_KV_INDEX), worldActorIndex);
}

uint32_t Entity_Flags(const Entity *e)
{
    return Entity_GetRaw(e, ENT_MEMBER(ENTITY_O_FLAGS));
}

int Entity_HasFlag(const Entity *e, uint32_t mask)
{
    return (Entity_Flags(e) & mask) != 0u;
}

void Entity_OrFlags(Entity *e, uint32_t mask)
{
    Entity_SetRaw(e, ENT_MEMBER(ENTITY_O_FLAGS), Entity_Flags(e) | mask);
}

void Entity_AndFlags(Entity *e, uint32_t mask)
{
    Entity_SetRaw(e, ENT_MEMBER(ENTITY_O_FLAGS), Entity_Flags(e) & mask);
}

void Entity_SetFlags(Entity *e, uint32_t flags)
{
    Entity_SetRaw(e, ENT_MEMBER(ENTITY_O_FLAGS), flags);
}

int Entity_IsPresent(const Entity *e)
{
    return Entity_HasFlag(e, ENTITY_FLAG_IN_USE);
}

float Entity_DegToRad(float degrees)
{
    /* The handlers multiply in double precision and store a float. */
    return (float)((double)degrees * ENTITY_DEG_TO_RAD_D);
}

/* ------------------------------------------------------------------ */
/* Entity_Init — the pinned initial state (FUN_00401370)               */
/* ------------------------------------------------------------------ */

void Entity_InitTimed(Entity *e, float nextThink)
{
    if (e == NULL) {
        return;
    }
    memset(e->bytes, 0, ENTITY_SIZE_BYTES);

    /* Every value below is the constant the initialiser stores at that dword.
     * Fields whose meaning is not established are still initialised, because the
     * initial value is pinned evidence in its own right (entity.h table). */
    Entity_SetRaw  (e, ENT_MEMBER(ENTITY_O_FLAGS),       ENTITY_INIT_FLAGS);
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_NEXT_THINK),  nextThink);
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_RADIUS),      ENTITY_INIT_RADIUS);
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_HEIGHT),      ENTITY_INIT_HEIGHT);
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_E4),          ENTITY_INIT_E4);
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_MASS),        ENTITY_INIT_MASS);
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_HSCALE),      ENTITY_INIT_HSCALE);
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_VSCALE),      ENTITY_INIT_VSCALE);
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_ANIM_SPEED),  ENTITY_INIT_ANIM_SPEED);
    Entity_SetInt  (e, ENT_MEMBER(ENTITY_O_ANGLE_DIRTY), ENTITY_INIT_ANGLE_DIRTY);

    Entity_SetInt(e, ENT_MEMBER(ENTITY_O_FLOORREF),      ENTITY_INIT_NEG1);
    Entity_SetInt(e, ENT_MEMBER(ENTITY_O_SPAWNER),       ENTITY_INIT_NEG1);
    Entity_SetInt(e, ENT_MEMBER(ENTITY_O_KV_INDEX),      ENTITY_INIT_NEG1);
    Entity_SetInt(e, ENT_MEMBER(ENTITY_O_ITEM_CHAIN),    ENTITY_INIT_NEG1);
    Entity_SetInt(e, ENT_MEMBER(ENTITY_O_13C),           ENTITY_INIT_NEG1);
    Entity_SetInt(e, ENT_MEMBER(ENTITY_O_WEAPON_CHAIN),  ENTITY_INIT_NEG1);
    Entity_SetInt(e, ENT_MEMBER(ENTITY_O_144),           ENTITY_INIT_NEG1);
    Entity_SetInt(e, ENT_MEMBER(ENTITY_O_148),           ENTITY_INIT_NEG1);
    Entity_SetInt(e, ENT_MEMBER(ENTITY_O_1B4),           ENTITY_INIT_NEG1);

    /* +0x1b8 is a 16-bit -1, not a dword -1: the initialiser stores 0xffff into
     * the low half and leaves the upper half zero. */
    e->bytes[ENTITY_O_1B8_I16 + 0u] = 0xffu;
    e->bytes[ENTITY_O_1B8_I16 + 1u] = 0xffu;

    /* The initialiser then links the entity into the actor grid, which sets
     * +0x11c bit 14 and writes the +0x1a4/+0x1a8 links. The grid belongs to the
     * collision lane and is not built here, so the links stay 0 and the
     * grid-linked bit stays clear — a documented omission, not a silent one. */
}

void Entity_Init(Entity *e)
{
    Entity_InitTimed(e, 0.0f);
}

/* ------------------------------------------------------------------ */
/* Spawn-key dispatch table (image VA 0x0051ab90)                      */
/* ------------------------------------------------------------------ */

#define ENT_KEY_APPLIED    ENTITY_KEY_APPLIED
#define ENT_KEY_DEFERRED   ENTITY_KEY_DEFERRED
#define ENT_KEY_BAD_VALUE  ENTITY_KEY_BAD_VALUE
#define ENT_KEY_NOOP       ENTITY_KEY_NOOP

static int key_angle(Entity *e, const char *value)
{
    float v;
    if (ent_scan_float(value, &v) == 0) {
        return ENT_KEY_BAD_VALUE;
    }
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_YAW), Entity_DegToRad(v));
    return ENT_KEY_APPLIED;
}

static int key_name(Entity *e, const char *value)
{
    /* 0x4980c0: +0x1c = intern(value). The interner (FUN_00459d70) belongs to
     * the string-table lane, so nothing is written here (PD-E4). */
    (void)e;
    (void)value;
    return ENT_KEY_DEFERRED;
}

static int key_pitch(Entity *e, const char *value)
{
    float v;
    if (ent_scan_float(value, &v) == 0) {
        return ENT_KEY_BAD_VALUE;
    }
    Entity_SetInt(e, ENT_MEMBER(ENTITY_O_ANGLE_DIRTY), 0);
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_PITCH), Entity_DegToRad(v));
    return ENT_KEY_APPLIED;
}

/* The KV spelled `yaw` writes the +0xac slot (handler 0x498110), which
 * entity-axis.md §0 rules is the entity's roll axis. Written as the binary does. */
static int key_yaw(Entity *e, const char *value)
{
    float v;
    if (ent_scan_float(value, &v) == 0) {
        return ENT_KEY_BAD_VALUE;
    }
    Entity_SetInt(e, ENT_MEMBER(ENTITY_O_ANGLE_DIRTY), 0);
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_ROLL), Entity_DegToRad(v));
    return ENT_KEY_APPLIED;
}

static int key_hscale(Entity *e, const char *value)
{
    float v;
    if (ent_scan_float(value, &v) == 0) {
        return ENT_KEY_BAD_VALUE;
    }
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_HSCALE), v);
    return ENT_KEY_APPLIED;
}

static int key_vscale(Entity *e, const char *value)
{
    float v;
    if (ent_scan_float(value, &v) == 0) {
        return ENT_KEY_BAD_VALUE;
    }
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_VSCALE), v);
    return ENT_KEY_APPLIED;
}

static int key_height(Entity *e, const char *value)
{
    float v;
    if (ent_scan_float(value, &v) == 0) {
        return ENT_KEY_BAD_VALUE;
    }
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_HEIGHT), v);
    return ENT_KEY_APPLIED;
}

static int key_radius(Entity *e, const char *value)
{
    float v;
    if (ent_scan_float(value, &v) == 0) {
        return ENT_KEY_BAD_VALUE;
    }
    Entity_SetFloat(e, ENT_MEMBER(ENTITY_O_RADIUS), v);
    return ENT_KEY_APPLIED;
}

/* 0x4981c0 scans "%g %g %g" into +0x110, +0x3c, +0x38 — that order, verbatim
 * from the call site. The three fields' meanings are UNKNOWN. */
static int key_centroid(Entity *e, const char *value)
{
    static const size_t offsets[3] = {
        ENTITY_O_CENTROID_X, ENTITY_O_CENTROID_Y, ENTITY_O_CENTROID_Z
    };
    if (ent_scan_floats(value, offsets, 3, e) == 3) {
        return ENT_KEY_APPLIED;
    }
    return ENT_KEY_BAD_VALUE;
}

/* 0x4981f0 is a single `ret`: `normal` is accepted and ignored at spawn. The
 * verdict is NOOP, not "not in the table": the key IS in the table and the
 * binary's handler for it is provably empty. */
static int key_normal(Entity *e, const char *value)
{
    (void)e;
    (void)value;
    return ENT_KEY_NOOP;
}

/* 0x498080: intern(value) into +0x1c, but only when +0x1c is still 0. Deferred
 * with `name` for the same interner reason (PD-E4). */
static int key_actortype(Entity *e, const char *value)
{
    (void)e;
    (void)value;
    return ENT_KEY_DEFERRED;
}

typedef struct EntitySpawnKey {
    const char *name;
    int (*apply)(Entity *e, const char *value);
} EntitySpawnKey;

/* Table order matches the image at 0x0051ab90 (NULL-terminated there). */
static const EntitySpawnKey entity_spawn_keys[] = {
    { "angle",     key_angle     },
    { "name",      key_name      },
    { "pitch",     key_pitch     },
    { "yaw",       key_yaw       },
    { "hscale",    key_hscale    },
    { "vscale",    key_vscale    },
    { "height",    key_height    },
    { "radius",    key_radius    },
    { "centroid",  key_centroid  },
    { "normal",    key_normal    },
    { "actortype", key_actortype }
};

#define ENTITY_SPAWN_KEY_COUNT \
    (sizeof entity_spawn_keys / sizeof entity_spawn_keys[0])

int Entity_ApplySpawnKey(Entity *e, const char *key, const char *value)
{
    size_t i;

    if (e == NULL || key == NULL || value == NULL) {
        return 0;
    }
    for (i = 0; i < ENTITY_SPAWN_KEY_COUNT; i++) {
        if (ent_stricmp(key, entity_spawn_keys[i].name) == 0) {
            return entity_spawn_keys[i].apply(e, value);
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Pool                                                                */
/* ------------------------------------------------------------------ */

void EntityPool_Init(EntityPool *pool)
{
    uint32_t i;

    if (pool == NULL) {
        return;
    }
    for (i = 0; i < ENTITY_MAX_SLOTS; i++) {
        Entity_Init(&pool->slots[i]);
        /* A free slot must not look present: the initialiser's flag word carries
         * the in-use bit because it runs on a slot being taken. */
        Entity_AndFlags(&pool->slots[i], ~ENTITY_FLAG_IN_USE);
    }
    pool->cursor          = 0;
    pool->liveCount       = 0;
    pool->highWater       = 0;
    pool->exhausted       = 0;
    pool->spawnObserver   = NULL;
    pool->destroyObserver = NULL;
    pool->observerUser    = NULL;
}

void EntityPool_SetEventCallbacks(EntityPool *pool, EntityPoolSpawnFn spawn,
                                  EntityPoolDestroyFn destroy, void *user)
{
    if (pool == NULL)
        return;
    pool->spawnObserver   = spawn;
    pool->destroyObserver = destroy;
    pool->observerUser    = user;
}

uint32_t EntityPool_LiveCount(const EntityPool *pool)
{
    return (pool == NULL) ? 0u : pool->liveCount;
}

int Entity_Spawn(EntityPool *pool,
                 float x, float y, float z,
                 float yaw, float pitch, float roll)
{
    uint32_t start;
    uint32_t scan;

    if (pool == NULL) {
        return ENTITY_ERR_ARG;
    }
    start = pool->cursor % ENTITY_MAX_SLOTS;

    for (scan = 0; scan < ENTITY_MAX_SLOTS; scan++) {
        uint32_t slot = (start + scan) % ENTITY_MAX_SLOTS;
        Entity  *e    = &pool->slots[slot];
        uint32_t flags = Entity_Flags(e);

        if ((flags & ENTITY_FLAG_IN_USE) == 0u) {
            /* free slot — take it */
        } else if ((flags & ENTITY_FLAG_PENDING_DESTROY) != 0u) {
            /* In use but pending destruction: the original destroys it on the
             * spot and reuses it (FUN_00401460 LAB_004014fa path), so the slot
             * leaves the live set here and re-enters it below. */
            pool->liveCount--;
            if (pool->destroyObserver != NULL)
                pool->destroyObserver(pool->observerUser, (int)slot);
        } else {
            continue;
        }

        Entity_InitTimed(e, 0.0f);          /* pinned reset, in-use bit set */
        Entity_SetOrigin(e, x, y, z);
        Entity_SetAngles(e, yaw, pitch, roll);

        pool->cursor = (slot + 1u) % ENTITY_MAX_SLOTS;
        pool->liveCount++;
        if (pool->liveCount > pool->highWater) {
            pool->highWater = pool->liveCount;
        }
        if (pool->spawnObserver != NULL)
            pool->spawnObserver(pool->observerUser, e, (int)slot);
        return (int)slot;
    }

    pool->exhausted++;                       /* PD-E2: report, do not Sys_Error */
    return ENTITY_ERR_FULL;
}

void Entity_Destroy(EntityPool *pool, int slot)
{
    Entity *e;

    if (pool == NULL || slot < 0 || slot >= ENTITY_MAX_SLOTS) {
        return;
    }
    e = &pool->slots[slot];
    if ((Entity_Flags(e) & ENTITY_FLAG_IN_USE) == 0u) {
        return;                              /* already free: idempotent */
    }
    /* The original also drains the pcode message queue and destroys the
     * +0x138/+0x140 inventory chains here; those belong to later slices and are
     * not approximated. */
    Entity_AndFlags(e, ~(uint32_t)(ENTITY_FLAG_IN_USE | ENTITY_FLAG_GRID_LINKED
                                   | ENTITY_FLAG_PENDING_DESTROY));
    if (pool->liveCount > 0) {
        pool->liveCount--;
    }
    if (pool->destroyObserver != NULL)
        pool->destroyObserver(pool->observerUser, slot);
}

Entity *Entity_At(EntityPool *pool, int slot)
{
    if (pool == NULL || slot < 0 || slot >= ENTITY_MAX_SLOTS) {
        return NULL;
    }
    return &pool->slots[slot];
}

const Entity *Entity_ConstAt(const EntityPool *pool, int slot)
{
    if (pool == NULL || slot < 0 || slot >= ENTITY_MAX_SLOTS) {
        return NULL;
    }
    return &pool->slots[slot];
}

int Entity_IsLive(const EntityPool *pool, int slot)
{
    const Entity *e = Entity_ConstAt(pool, slot);

    return (e != NULL) ? Entity_IsPresent(e) : 0;
}

void *Entity_VMSelf(EntityPool *pool, int slot)
{
    Entity *e = Entity_At(pool, slot);

    return (e == NULL) ? NULL : (void *)e->bytes;
}

size_t Entity_VMSelfSize(void)
{
    return (size_t)ENTITY_SIZE_BYTES;
}

/* ------------------------------------------------------------------ */
/* World-actor spawn (SV_SpawnWorldActors 0x497620)                    */
/* ------------------------------------------------------------------ */

/* The i-th KV of a world actor, bounds-checked against the kvpairs pool. The
 * engine indexes the same way (`kvpairs[idx]*0x40 + DAT_006b5d70` for the key,
 * +0x20 for the value); the bounds test is port hardening, not a difference in
 * behaviour on shipped data, where Map_Validate already proves the indices are
 * in range. */
static const MapKeyValuePair *actor_kv(const Map *map, const MapWorldActor *wa,
                                       uint32_t j)
{
    int32_t idx;

    if (wa->kvIndices == NULL) {
        return NULL;
    }
    idx = wa->kvIndices[j];
    if (idx < 0 || (uint32_t)idx >= map->kvCount) {
        return NULL;
    }
    return &map->kvpairs[idx];
}

/* Find the actor's `actortype` value, the way the engine's scan does: first
 * matching key wins. Returns NULL when the actor has no actortype KV. */
static const char *actor_type_value(const Map *map, const MapWorldActor *wa,
                                    char *buf, size_t cap)
{
    uint32_t j;

    if (wa->kvCount <= 0) {
        return NULL;                         /* negative/huge count: no KVs */
    }
    for (j = 0; j < (uint32_t)wa->kvCount; j++) {
        const MapKeyValuePair *kv = actor_kv(map, wa, j);

        if (kv == NULL) {
            continue;
        }
        if (ent_field_is(kv->key, MAP_KV_LEN, "actortype")) {
            ent_field_copy(kv->value, MAP_KV_LEN, buf, cap);
            return buf;
        }
    }
    return NULL;
}

/* Run every KV of one actor through the dispatch table, in map order — the
 * engine's inner loop, including "later KV wins" for a repeated key. */
static void apply_actor_kvs(const Map *map, const MapWorldActor *wa, Entity *e,
                            EntityWorldSpawn *stats)
{
    char key[MAP_KV_LEN + 1];
    char value[MAP_KV_LEN + 1];
    uint32_t j;

    if (wa->kvCount <= 0) {
        return;                              /* negative/huge count: no KVs */
    }
    for (j = 0; j < (uint32_t)wa->kvCount; j++) {
        const MapKeyValuePair *kv = actor_kv(map, wa, j);
        int verdict;

        if (kv == NULL) {
            continue;
        }
        ent_field_copy(kv->key, MAP_KV_LEN, key, sizeof key);
        ent_field_copy(kv->value, MAP_KV_LEN, value, sizeof value);
        verdict = Entity_ApplySpawnKey(e, key, value);
        if (stats == NULL) {
            continue;
        }
        if (verdict == ENT_KEY_APPLIED) {
            stats->keysApplied++;
        } else if (verdict == ENT_KEY_DEFERRED) {
            stats->keysDeferred++;
        } else if (verdict == ENT_KEY_NOOP) {
            stats->keysNoop++;
        } else if (verdict == ENT_KEY_BAD_VALUE) {
            stats->keysBadValue++;
        } else {
            stats->keysUnrecognised++;
        }
    }
}

int Entity_World_Spawn(EntityPool *pool, const Map *map, EntityWorldSpawn *stats)
{
    EntityWorldSpawn local;
    uint32_t i;

    if (pool == NULL || map == NULL) {
        return ENTITY_ERR_ARG;
    }
    memset(&local, 0, sizeof local);
    local.worldActors = map->worldActorCount;

    for (i = 0; i < map->worldActorCount; i++) {
        const MapWorldActor *wa = &map->worldActors[i];
        char typeBuf[MAP_KV_LEN + 1];
        const char *actorType;
        int slot;
        Entity *e;

        if (wa->polyIndex >= 0) {
            local.polyobjActors++;
        } else {
            local.spawnPointActors++;
        }

        actorType = actor_type_value(map, wa, typeBuf, sizeof typeBuf);

        if (wa->polyIndex < 0) {
            /* Spawn point: only `actortype` actors become entities, and
             * `startspot` is recorded as a player start instead (the engine's
             * 50-entry start-spot table, not this lane). */
            if (actorType == NULL) {
                local.noActorType++;
                continue;
            }
            if (ent_stricmp(actorType, "startspot") == 0) {
                local.startSpots++;
                continue;
            }
        }

        /* Actor_Create(x, y, z, 0, 0, 0): the angles start at zero and the KVs
         * set them, exactly as the original orders it. */
        slot = Entity_Spawn(pool, wa->origin[0], wa->origin[1], wa->origin[2],
                            0.0f, 0.0f, 0.0f);
        if (slot == ENTITY_ERR_FULL) {
            local.spawnFailed++;
            continue;
        }
        e = Entity_At(pool, slot);
        if (e == NULL) {
            local.spawnFailed++;
            continue;
        }
        local.spawned++;

        /* The keyed-value store handle the pcode KV prims read back. */
        Entity_SetKVIndex(e, (int32_t)i);

        if (wa->polyIndex >= 0) {
            /* 0x4976b8..0x4976c8: polyobj index at +0x08 plus flag bit 15, which
             * is what selects the polyobj arm of the +0x08 union. */
            Entity_SetInt(e, ENT_MEMBER(ENTITY_O_UNION_08), wa->polyIndex);
            Entity_OrFlags(e, ENTITY_FLAG_POLYOBJ);
        }

        apply_actor_kvs(map, wa, e, &local);
    }

    if (stats != NULL) {
        *stats = local;
    }
    return (int)local.spawned;
}

/* ------------------------------------------------------------------ */
/* Actor grid (Actor_GridLink / Actor_GridUnlink)                      */
/* ------------------------------------------------------------------ */

/* Read / write one grid link slot (+0x1a4 prev / +0x1a8 next) as a slot index.
 * The links live inside the 444-byte entity blob; byte-wise access keeps the
 * buffer aliasing- and endianness-safe exactly like every other entity field. */
static int grid_link_get(const Entity *e, unsigned byteOff)
{
    return (int)ent_rd32(e->bytes + byteOff);
}

static void grid_link_set(Entity *e, unsigned byteOff, int slot)
{
    ent_wr32(e->bytes + byteOff, (uint32_t)(int32_t)slot);
}

void EntityGrid_Init(EntityGrid *g, uint32_t cols, uint32_t rows,
                     float originX, float originY, int32_t *heads)
{
    uint32_t i;
    uint32_t n;

    if (g == NULL) {
        return;
    }
    g->cols = cols;
    g->rows = rows;
    g->originX = originX;
    g->originY = originY;
    g->heads = heads;
    if (heads != NULL) {
        n = cols * rows;
        for (i = 0; i < n; i++) {
            heads[i] = -1;
        }
    }
}

int Entity_GridCell(const EntityGrid *g, const Entity *e)
{
    int cx, cy;
    float ox, oy;

    if (g == NULL || e == NULL || g->heads == NULL ||
        g->cols == 0u || g->rows == 0u) {
        return -1;
    }
    /* PINNED cell arithmetic (Actor_GridLink FUN_00402980): (coord - origin) *
     * 0.00390625, truncated toward zero to an int. The retail widens the float to
     * a double before truncating (FUN_004ad270 + FUN_0043e510); the widening does
     * not change the truncation result, so the port truncates the float directly. */
    ox = ent_bits_to_float(Entity_GetRaw(e, ENT_MEMBER(ENTITY_O_ORIGIN_X)));
    oy = ent_bits_to_float(Entity_GetRaw(e, ENT_MEMBER(ENTITY_O_ORIGIN_Y)));
    cx = (int)((ox - g->originX) * ENTITY_GRID_CELL_SCALE);
    cy = (int)((oy - g->originY) * ENTITY_GRID_CELL_SCALE);
    if (cx < 0 || (uint32_t)cx >= g->cols ||
        cy < 0 || (uint32_t)cy >= g->rows) {
        return -1;
    }
    return cy * (int)g->cols + cx;
}

int Entity_GridLink(EntityGrid *g, EntityPool *pool, int slot)
{
    Entity *e;
    int     cell, head;

    if (g == NULL || pool == NULL || g->heads == NULL ||
        slot < 0 || slot >= ENTITY_MAX_SLOTS) {
        return ENTITY_ERR_ARG;
    }
    e = Entity_At(pool, slot);
    if (e == NULL) {
        return ENTITY_ERR_ARG;
    }
    /* PINNED guard: skip when already linked (bit 14) or grid-blocked (bit 12). */
    if (Entity_HasFlag(e, ENTITY_FLAG_BLOCK_GRID | ENTITY_FLAG_GRID_LINKED)) {
        return ENTITY_OK;
    }
    cell = Entity_GridCell(g, e);
    if (cell < 0) {
        return ENTITY_OK;                 /* outside the grid: no-op, like retail */
    }
    /* Insert at the cell head (retail FUN_00402980 tail). */
    head = g->heads[cell];
    if (head >= 0) {
        Entity *h = Entity_At(pool, head);
        if (h != NULL) {
            grid_link_set(h, ENTITY_O_GRID_PREV, slot);
        }
    }
    grid_link_set(e, ENTITY_O_GRID_PREV, -1);
    grid_link_set(e, ENTITY_O_GRID_NEXT, head);
    g->heads[cell] = slot;
    Entity_OrFlags(e, ENTITY_FLAG_GRID_LINKED);
    return ENTITY_OK;
}

int Entity_GridUnlink(EntityGrid *g, EntityPool *pool, int slot)
{
    Entity *e;
    int     cell, head, prev, next, cur;

    if (g == NULL || pool == NULL || g->heads == NULL ||
        slot < 0 || slot >= ENTITY_MAX_SLOTS) {
        return ENTITY_ERR_ARG;
    }
    e = Entity_At(pool, slot);
    if (e == NULL) {
        return ENTITY_ERR_ARG;
    }
    /* PINNED guard: only unlink when the linked bit is set. */
    if (!Entity_HasFlag(e, ENTITY_FLAG_GRID_LINKED)) {
        return ENTITY_OK;
    }
    cell = Entity_GridCell(g, e);
    if (cell < 0) {
        return ENTITY_OK;
    }
    head = g->heads[cell];
    if (head < 0) {
        return ENTITY_OK;                 /* empty cell: nothing to remove */
    }
    Entity_AndFlags(e, ~ENTITY_FLAG_GRID_LINKED);
    if (head == slot) {
        next = grid_link_get(e, ENTITY_O_GRID_NEXT);
        g->heads[cell] = next;
        if (next >= 0) {
            Entity *n = Entity_At(pool, next);
            if (n != NULL) {
                grid_link_set(n, ENTITY_O_GRID_PREV, -1);
            }
        }
    } else {
        /* Walk the cell list to find the slot, then splice it out (PD-G3). */
        cur = head;
        while (cur >= 0 && cur != slot) {
            Entity *c = Entity_At(pool, cur);
            if (c == NULL) {
                break;
            }
            cur = grid_link_get(c, ENTITY_O_GRID_NEXT);
        }
        if (cur != slot) {
            return ENTITY_OK;             /* not in this cell's list */
        }
        prev = grid_link_get(e, ENTITY_O_GRID_PREV);
        next = grid_link_get(e, ENTITY_O_GRID_NEXT);
        if (prev >= 0) {
            Entity *p = Entity_At(pool, prev);
            if (p != NULL) {
                grid_link_set(p, ENTITY_O_GRID_NEXT, next);
            }
        }
        if (next >= 0) {
            Entity *n = Entity_At(pool, next);
            if (n != NULL) {
                grid_link_set(n, ENTITY_O_GRID_PREV, prev);
            }
        }
    }
    grid_link_set(e, ENTITY_O_GRID_PREV, -1);
    grid_link_set(e, ENTITY_O_GRID_NEXT, -1);
    return ENTITY_OK;
}

int Entity_GridContains(const EntityGrid *g, const EntityPool *pool, int slot)
{
    const Entity *e;
    int cell, cur, guard;

    if (g == NULL || pool == NULL || g->heads == NULL ||
        slot < 0 || slot >= ENTITY_MAX_SLOTS) {
        return 0;
    }
    e = Entity_ConstAt(pool, slot);
    if (e == NULL) {
        return 0;
    }
    cell = Entity_GridCell(g, e);
    if (cell < 0) {
        return 0;
    }
    cur = g->heads[cell];
    guard = 0;
    while (cur >= 0 && guard <= ENTITY_MAX_SLOTS) {
        if (cur == slot) {
            return 1;
        }
        cur = grid_link_get(Entity_ConstAt(pool, cur), ENTITY_O_GRID_NEXT);
        guard++;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Diagnostics                                                         */
/* ------------------------------------------------------------------ */

const char *Entity_StatusText(entity_result r)
{
    switch (r) {
    case ENTITY_OK:        return "ok";
    case ENTITY_ERR_ARG:   return "bad argument";
    case ENTITY_ERR_FULL:  return "entity pool full";
    case ENTITY_ERR_RANGE: return "member index out of range";
    default:               return "unknown entity error";
    }
}
