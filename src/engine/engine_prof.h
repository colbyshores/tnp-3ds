/*
 * engine_prof.h — exclusive per-phase frame timer (`--profile`). Port tooling, no retail
 * counterpart. Header only, on purpose: world/ and render/ units carry the marks, and
 * their selftests link by file list, so a mark must not need another object. The state is
 * one weak definition shared by every unit that includes this file. Off (no clock
 * installed) a mark costs one load and one branch.
 *
 *   int was = Prof_Enter(PROF_QUERY); ... Prof_Leave(was);
 *
 * Time always belongs to exactly one phase: entering a nested phase stops the outer one,
 * so the phases of a frame add up to the frame.
 *
 * Provenance: original.
 */
#ifndef TNP_ENGINE_PROF_H
#define TNP_ENGINE_PROF_H

enum {
    PROF_OTHER,                 /* between the marks: camera, music, log */
    PROF_INPUT,
    PROF_SCRIPTS,               /* message pump + VM */
    PROF_MOTION,                /* World_Tick minus scripts, animation and queries     */
    PROF_EFFECTS,               /* doors, subactors, actor grid, animation cursors     */
    PROF_QUERY,                 /* sight traces, hull tests, actor finders             */
    PROF_WALK,                  /* BSP collection, polyobj merge, frame caches         */
    PROF_FACES,                 /* projection, clipping, visibility, depth             */
    PROF_BAKE,                  /* texture loads and surface-cache bakes               */
    PROF_SPANS,                 /* visible world pixels                                */
    PROF_SPRITES,               /* props, actors, particles                            */
    PROF_HUD,
    PROF_PRESENT,
    PROF_NET,                   /* a network game, without the scripts it runs          */
    PROF_WAIT,                  /* for the second core, in the middle of a picture      */
    PROF_LAST,                  /* for the second core, which still hands the last picture to the chip or the screen: idle */
    PROF_BEGIN,                 /* a picture's lights and frame, before anything is drawn */
    PROF_SOUND,                 /* listener, voices, and what the console had put off    */
    PROF_LOWER,                 /* the second screen, in the middle of `present`         */
    PROF_COUNT
};

typedef struct EngineProf {
    double (*clock)(void);      /* NULL = off */
    double   mark;
    int      phase;
    unsigned enters[PROF_COUNT];
    double   sec[PROF_COUNT];
    unsigned bakes, reloads;    /* surfaces baked; textures the zone had purged */
} EngineProf;

__attribute__((weak)) EngineProf g_prof;

static inline int Prof_Enter(int phase)
{
    int was = g_prof.phase;

    if (g_prof.clock != 0) {
        double now = g_prof.clock();

        g_prof.sec[was] += now - g_prof.mark;
        g_prof.mark = now;
        g_prof.phase = phase;
        g_prof.enters[phase]++;
    }
    return was;
}

static inline void Prof_Leave(int was)
{
    if (g_prof.clock != 0) {
        double now = g_prof.clock();

        g_prof.sec[g_prof.phase] += now - g_prof.mark;
        g_prof.mark = now;
        g_prof.phase = was;
    }
}

#endif /* TNP_ENGINE_PROF_H */
