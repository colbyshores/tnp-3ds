/*
 * camera_transport_test.c — end-to-end test of the pinned camera view-angle
 * transport: camera actor entity angles -> CLACTORS record (+0x10 pitch /
 * +0x0c yaw) -> COPY_ONLY view copy (tilt-90).
 *
 * This links camera.c AND clactors.c so it exercises the REAL functions the
 * engine glue uses (Camera_ActorSeed / Camera_AnglesUpdate for the synthesized
 * source, Clactors_SetAnglePitch/GetAnglePitch for the entity->CLACTORS hop and
 * the COPY_ONLY read, Camera_ViewPitchDeg for the tilt-90 mapping). Unlike the
 * camera_test "scaffold" cases, the value here actually crosses the record bytes,
 * so a broken offset or a lossy float codec fails.
 *
 * The transport modelled (verification/camera-escalation.md §B, snapshot_v2):
 *   camera entity +0xa8/+0xa4 -> CLACTORS +0x10/+0x0c  (SV_WriteEntityDelta mask
 *   0x40/0x80 -> CL_ReadEntityDelta 24761-24791), then CL_UpdateConsolePlayerCamera
 *   COPY_ONLY (19223-19229) copies +0x10/+0x0c to the view pitch/yaw. The port
 *   collapses the delta to a direct mirror into the console player's record.
 *
 * The angle SOURCE is synthesized (the pcode CameraUpdatePosition is not
 * executable); this test pins the transport, not the source's branch semantics.
 */
#include "camera/camera.h"
#include "clactors/clactors.h"

#include <math.h>
#include <stdio.h>

#define EPS 1e-3f

static int checks;
static int failures;

static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

static void check_near(float got, float want, const char *what)
{
    checks++;
    if (fabsf(got - want) <= EPS) { printf("  ok    %s (~= %g)\n", what, (double)want); return; }
    failures++;
    printf("  FAIL  %s: got %g want %g (eps %g)\n", what, (double)got, (double)want, (double)EPS);
}

/* Mirror the camera actor's entity angles into the console player's CLACTORS
 * record — the entity->CLACTORS hop (engine_frame camera_actor_step). */
static void mirror_to_clactors(ClactorsArray *a, int slot, const CameraAngleState *st)
{
    Clactors_SetAnglePitch(a, slot, st->pitchRad);
    Clactors_SetAngleYaw(a, slot, st->yawRad);
}

/* COPY_ONLY view copy (engine_frame phase_render): read the record pitch and
 * apply the tilt-90 mapping. */
static float copy_only_view_pitch(const ClactorsArray *a, int slot)
{
    return Camera_ViewPitchDeg(Clactors_GetAnglePitch(a, slot));
}

/* Drive the synthesized source for one frame (player pitch/yaw -> camera actor). */
static void step_actor(CameraAngleState *st, float playerPitchRad, float playerYawRad, float dt)
{
    CameraAngleInput in;
    in.playerPitchRad = playerPitchRad;
    in.playerYawRad   = playerYawRad;
    in.cameraTiltDeg  = CAMERA_TILT_DEFAULT_DEG;
    in.pitchRate      = CAMERA_PITCH_SLEW_RATE;
    in.yawRate        = CAMERA_YAW_SLEW_RATE;
    in.dt             = dt;
    Camera_AnglesUpdate(st, &in);
}

int main(void)
{
    static ClactorsArray arr;   /* ~88 KB: static, never a stack temporary */
    const int slot = 5;         /* arbitrary console-player slot */

    /* ================================================================= */
    /* 1. Default level case: seed -> mirror -> COPY_ONLY == -65          */
    /* ================================================================= */
    {
        CameraAngleState st;
        Clactors_Init(&arr);
        Camera_ActorSeed(&st, CAMERA_TILT_DEFAULT_DEG, 0.0f);
        mirror_to_clactors(&arr, slot, &st);
        check_near(copy_only_view_pitch(&arr, slot), -65.0f,
                   "transport default: COPY_ONLY view pitch is -65");
        /* The record holds the camera entity pitch (25 deg in radians). */
        check_near(Clactors_GetAnglePitch(&arr, slot), 25.0f * CAMERA_DEG2RAD,
                   "transport: CLACTORS +0x10 holds the camera entity pitch");
        check_near(Clactors_GetAngleYaw(&arr, slot), -1.5707963267948966f,
                   "transport: CLACTORS +0x0c holds the camera entity yaw");
    }

    /* ================================================================= */
    /* 2. Round-trip is lossless: COPY_ONLY read == direct tilt-90 of the  */
    /*    camera actor pitch (the record does not corrupt the float).      */
    /* ================================================================= */
    {
        CameraAngleState st;
        int i;
        Clactors_Init(&arr);
        Camera_ActorSeed(&st, CAMERA_TILT_DEFAULT_DEG, 0.0f);
        for (i = 0; i < 30; i++) {
            step_actor(&st, 0.0f, 0.0f, 0.05f);
            mirror_to_clactors(&arr, slot, &st);
            check_near(copy_only_view_pitch(&arr, slot), Camera_ViewPitchDeg(st.pitchRad),
                       "transport: COPY_ONLY read equals the direct tilt-90");
        }
    }

    /* ================================================================= */
    /* 3. Look-up / look-down travel through the transport: the tilt delta */
    /*    (+7 / -10) reaches the view via the record, not a direct write.  */
    /* ================================================================= */
    {
        CameraAngleState st;
        int i;
        Clactors_Init(&arr);
        Camera_ActorSeed(&st, CAMERA_TILT_DEFAULT_DEG, 0.0f);
        /* look up: tilt 32 -> entity pitch 32 deg -> view -58 */
        for (i = 0; i < 60; i++) {
            step_actor(&st, 0.2f, 0.0f, 0.05f);
            mirror_to_clactors(&arr, slot, &st);
        }
        check_near(copy_only_view_pitch(&arr, slot), -58.0f,
                   "transport look-up: COPY_ONLY view pitch -> -58 (tilt 32)");
        /* look down: tilt 15 -> view -75 */
        for (i = 0; i < 60; i++) {
            step_actor(&st, -0.2f, 0.0f, 0.05f);
            mirror_to_clactors(&arr, slot, &st);
        }
        check_near(copy_only_view_pitch(&arr, slot), -75.0f,
                   "transport look-down: COPY_ONLY view pitch -> -75 (tilt 15)");
    }

    /* ================================================================= */
    /* 4. Per-slot isolation: the view reads the console player's record,  */
    /*    not a neighbour's (the COPY_ONLY indexes by console player).     */
    /* ================================================================= */
    {
        CameraAngleState st;
        Clactors_Init(&arr);
        Camera_ActorSeed(&st, CAMERA_TILT_DEFAULT_DEG, 0.0f);
        mirror_to_clactors(&arr, slot, &st);
        /* A different slot stays at 0 -> COPY_ONLY there is -90 (entity pitch 0). */
        check_near(copy_only_view_pitch(&arr, slot + 1), -90.0f,
                   "transport: an untouched record reads entity pitch 0 -> view -90");
        check_near(copy_only_view_pitch(&arr, slot), -65.0f,
                   "transport: the console player's record is unaffected by a neighbour");
    }

    /* ================================================================= */
    /* 5. Lifecycle: a fresh actor seeded at the calibrated pose, then run */
    /*    with a constant destination, holds -65 across many frames.       */
    /* ================================================================= */
    {
        CameraAngleState st;
        int i;
        float first, last;
        Clactors_Init(&arr);
        Camera_ActorSeed(&st, CAMERA_TILT_DEFAULT_DEG, 0.3f);
        mirror_to_clactors(&arr, slot, &st);
        first = copy_only_view_pitch(&arr, slot);
        for (i = 0; i < 100; i++) {
            step_actor(&st, 0.0f, 0.3f, 0.05f);
            mirror_to_clactors(&arr, slot, &st);
        }
        last = copy_only_view_pitch(&arr, slot);
        check_near(first, -65.0f, "lifecycle: first frame view pitch is -65");
        check_near(last, -65.0f, "lifecycle: view pitch holds -65 over 100 frames");
        check_near(first, last, "lifecycle: no drift in the transported pitch");
    }

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
