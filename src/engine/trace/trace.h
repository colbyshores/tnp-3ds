/*
 * trace.h — `.tnptrace` golden-trace WRITER (Phase 3 differential parity).
 *
 * This is the engine-side half of the parity harness described in
 * tools/parity/DESIGN.md §7: the port emits the same byte layout the original's
 * (future) Wine-instrumented dumper will emit, so `parity trace-diff` can
 * compare them. The byte layout is owned by tools/parity/parity/trace_format.py
 * and DESIGN.md §3; this writer reproduces it byte-for-byte (little-endian,
 * fixed 160 B header, CRC32 over the whole payload, 8 B record framing).
 *
 * Enablement is the environment variable TNP_TRACE (a path), NOT a config flag —
 * deliberately, so this lane does not touch the config subsystem. When TNP_TRACE
 * is unset every Trace_* call is a cheap no-op (one flag test), so the frame hook
 * costs nothing in a normal build.
 *
 * I/O and memory go through the PAL only (PAL_FS_OpenMode/PAL_FS_Write/
 * PAL_FS_Close, PAL_Mem_*); the writer core uses no stdio. The only non-PAL
 * calls are ISO C `getenv` (read TNP_TRACE) and `atexit` (flush at normal exit),
 * both portable C11 and consistent with the engine's "compiles unmodified for a
 * non-Windows target" boundary (pal.h / engine.h).
 *
 * Licensing: GPL v2 derivative posture (PROJECT-SPEC §3.1.1).
 *
 * Provenance: original.
 */
#ifndef TNP_TRACE_H
#define TNP_TRACE_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Trace_Enabled — non-zero while a trace is open. On the first call it lazily
 * reads TNP_TRACE and, if it names a path, opens that path (and registers an
 * atexit flush). Safe and cheap to call once per frame; this is the guard the
 * frame hook tests.
 */
int Trace_Enabled(void);

/*
 * Trace_Open — begin a trace at `path`, truncating any existing file at close.
 * Returns 1 on success, 0 on failure (bad path / allocation). Idempotent: if a
 * trace is already open it returns 1 without reopening. Records are buffered in
 * memory and written once by Trace_Close (which also runs at process exit).
 */
int Trace_Open(const char *path);

/*
 * Trace_Meta — one META record (kind 0x01) for `tick`. Mirrors META_FMT
 * "<ifiii": rng_calls, time, rng_value, collisions, pad. `tick` is carried in
 * the record header, not the payload.
 */
void Trace_Meta(int tick, float time, int rng_calls, int rng_value, int collisions);

/*
 * Trace_Entity — one ENTITY record (kind 0x02) for `tick`. Field order matches
 * ENTITY_FMT "<iHiiifffffffffff" exactly:
 *   ent, model, health, flags, frame,
 *   x, y, z, vx, vy, vz, yaw, pitch, roll, scale_x, scale_y
 * Orientation is {yaw=+0xa4, pitch=+0xa8, roll=+0xac} per analysis/entity-axis.md
 * (DESIGN.md §4.4). `model` and `frame` sources are unresolved (DESIGN.md §3.4);
 * callers must not sample a contested offset and assert it — pass what the engine
 * actually has, or 0.
 */
void Trace_Entity(int tick, int ent, unsigned int model, int health,
                  unsigned int flags, int frame,
                  float x, float y, float z,
                  float vx, float vy, float vz,
                  float yaw, float pitch, float roll,
                  float scale_x, float scale_y);

/*
 * Trace_Frame — convenience that emits one META + one synthetic ENTITY for a
 * frame, so the engine frame loop carries a single guarded call. `time` is the
 * frame clock (seconds), `frametime` the frame delta (recorded in the header).
 * The synthetic entity moves deterministically so every float field is exercised.
 */
void Trace_Frame(int tick, float time, float frametime);

/*
 * Trace_Close — assemble and write the container (u32 CRC32 | 160 B header |
 * meta JSON | body) and release buffers. Idempotent; also registered via atexit
 * so a normal process exit flushes an open trace.
 */
void Trace_Close(void);

#ifdef __cplusplus
}
#endif

#endif /* TNP_TRACE_H */
