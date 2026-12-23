/*
 * camera_transport_test.c — end-to-end test of the pinned camera view-angle
 * transport: camera actor entity angles -> the camera actor's OWN CLACTORS record
 * (+0x10 pitch / +0x0c yaw, flagged present|camera) -> COPY_ONLY view copy
 * (tilt-90), selected by the present|camera scan.
 *
 * This links camera.c AND clactors.c so it exercises the REAL functions the
 * engine glue uses (Camera_ActorSeed / Camera_AnglesUpdate for the synthesized
 * source, Clactors_SetAnglePitch/GetAnglePitch + Clactors_FindCameraSlot for the
 * entity->CLACTORS hop and the COPY_ONLY read, Camera_ViewPitchDeg for the tilt-90
 * mapping). The value actually crosses the record bytes, so a broken offset or a
 * lossy float codec fails.
 *
 * The transport modelled (verification/camera-escalation.md §B; CL_UpdateConsole
 * PlayerCamera decomp 0x414ff0 (snapshot 19135-19148)): the camera entity pitch +0xa8 / yaw +0xa4
 * reach the camera entity's OWN CLACTORS record through the entity delta (mask
 * 0x40 / 0x80 -> CL_ReadEntityDelta -> +0x10 / +0x0c), and COPY_ONLY SELECTS that
 * record by scanning CLACTORS +0x28 for present|camera (bit31|bit30) and copies
 * +0x10/+0x0c to the view. The camera record is DISTINCT from the console player's
 * record — CAM_Init spawns the camera as a separate entity. The port reserves a
 * dedicated camera slot; this test models that with a camera slot distinct from the
 * player slot and reads it back via the faithful Clactors_FindCameraSlot scan.
 *
 * The angle SOURCE is synthesized (the pcode CameraUpdatePosition is not
 * executable); this test pins the transport, not the source's branch semantics.
 *
 * Provenance: original.
 */
#include "camera/camera.h"
#include "clactors/clactors.h"

#include <math.h>
#include <stdio.h>

#define EPS 1e-3f

static int checks;
static int failures;

static void check_near(float got, float want, const char *what)
{
    checks++;
    if (fabsf(got - want) <= EPS) { printf("  ok    %s (~= %g)\n", what, (double)want); return; }
    failures++;
    printf("  FAIL  %s: got %g want %g (eps %g)\n", what, (double)got, (double)want, (double)EPS);
}

static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

/* Write the camera actor's entity angles into its OWN CLACTORS record, flagged
 * present|camera (the camera_reserve_slot + Clactors_SetFlags + SetAngle* the
 * engine glue does in camera_actor_step). */
static void write_camera_record(ClactorsArray *a, int cam_slot, const CameraAngleState *st)
{
    Clactors_SetFlags(a, cam_slot, CLACTORS_FLAG_PRESENT | CLACTORS_FLAG_CAMERA);
    Clactors_SetAnglePitch(a, cam_slot, st->pitchRad);
    Clactors_SetAngleYaw(a, cam_slot, st->yawRad);
}

/* COPY_ONLY view copy (engine_frame phase_render): select the camera record by the
 * present|camera scan (CL_UpdateConsolePlayerCamera decomp 0x414ff0 (snapshot 19135-19148)), read its
 * pitch, apply the tilt-90 mapping. No camera record -> entity pitch 0 -> view -90
 * (the degraded fallback). */
static float copy_only_view_pitch(const ClactorsArray *a)
{
    int cs = Clactors_FindCameraSlot(a);
    float p = (cs >= 0) ? Clactors_GetAnglePitch(a, cs) : 0.0f;
    return Camera_ViewPitchDeg(p);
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
    const int player_slot = 5;  /* the console player's CLACTORS slot       */
    const int cam_slot    = 500;/* the camera actor's dedicated slot        */

    /* ================================================================= */
    /* 1. Default level case: seed -> write camera record -> COPY_ONLY -65 */
    /* ================================================================= */
    {
        CameraAngleState st;
        Clactors_Init(&arr);
        Camera_ActorSeed(&st, CAMERA_TILT_DEFAULT_DEG, 0.0f);
        write_camera_record(&arr, cam_slot, &st);
        check_near(copy_only_view_pitch(&arr), -65.0f,
                   "transport default: COPY_ONLY view pitch is -65");
        check(Clactors_FindCameraSlot(&arr) == cam_slot,
              "transport: the camera record is selected by present|camera");
        check_near(Clactors_GetAnglePitch(&arr, cam_slot), 25.0f * CAMERA_DEG2RAD,
                   "transport: camera record +0x10 holds the camera entity pitch");
        check_near(Clactors_GetAngleYaw(&arr, cam_slot), -1.5707963267948966f,
                   "transport: camera record +0x0c holds the camera entity yaw");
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
            write_camera_record(&arr, cam_slot, &st);
            check_near(copy_only_view_pitch(&arr), Camera_ViewPitchDeg(st.pitchRad),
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
            write_camera_record(&arr, cam_slot, &st);
        }
        check_near(copy_only_view_pitch(&arr), -58.0f,
                   "transport look-up: COPY_ONLY view pitch -> -58 (tilt 32)");
        /* look down: tilt 15 -> view -75 */
        for (i = 0; i < 60; i++) {
            step_actor(&st, -0.2f, 0.0f, 0.05f);
            write_camera_record(&arr, cam_slot, &st);
        }
        check_near(copy_only_view_pitch(&arr), -75.0f,
                   "transport look-down: COPY_ONLY view pitch -> -75 (tilt 15)");
    }

    /* ================================================================= */
    /* 4. The camera record is DISTINCT from the console player's record:  */
    /*    writing the camera record does NOT clobber the player's angles.  */
    /* ================================================================= */
    {
        CameraAngleState st;
        Clactors_Init(&arr);
        /* The player record carries its own (distinct) angles; the camera must not
         * overwrite them. */
        Clactors_SetAnglePitch(&arr, player_slot, 0.11f);
        Clactors_SetAngleYaw(&arr, player_slot, 0.22f);
        Camera_ActorSeed(&st, CAMERA_TILT_DEFAULT_DEG, 0.0f);
        write_camera_record(&arr, cam_slot, &st);
        check_near(Clactors_GetAnglePitch(&arr, player_slot), 0.11f,
                   "player record: pitch NOT clobbered by the camera record");
        check_near(Clactors_GetAngleYaw(&arr, player_slot), 0.22f,
                   "player record: yaw NOT clobbered by the camera record");
        check(Clactors_FindCameraSlot(&arr) == cam_slot,
              "the camera slot is the camera record, not the player slot");
        check(Clactors_FindCameraSlot(&arr) != player_slot,
              "the player slot is not selected as the camera record");
    }

    /* ================================================================= */
    /* 5. Transport is load-bearing: the COPY_ONLY read reflects the write. */
    /*    No camera record -> -90 (entity pitch 0); after the write -> -65. */
    /* ================================================================= */
    {
        CameraAngleState st;
        Clactors_Init(&arr);
        check_near(copy_only_view_pitch(&arr), -90.0f,
                   "load-bearing: with no camera record the view reads pitch 0 -> -90");
        Camera_ActorSeed(&st, CAMERA_TILT_DEFAULT_DEG, 0.0f);
        write_camera_record(&arr, cam_slot, &st);
        check_near(copy_only_view_pitch(&arr), -65.0f,
                   "load-bearing: writing the camera record moves the view to -65");
    }

    /* ================================================================= */
    /* 6. Lifecycle: a fresh actor seeded at the calibrated pose, then run */
    /*    with a constant destination, holds -65 across many frames.       */
    /* ================================================================= */
    {
        CameraAngleState st;
        int i;
        float first, last;
        Clactors_Init(&arr);
        Camera_ActorSeed(&st, CAMERA_TILT_DEFAULT_DEG, 0.3f);
        write_camera_record(&arr, cam_slot, &st);
        first = copy_only_view_pitch(&arr);
        for (i = 0; i < 100; i++) {
            step_actor(&st, 0.0f, 0.3f, 0.05f);
            write_camera_record(&arr, cam_slot, &st);
        }
        last = copy_only_view_pitch(&arr);
        check_near(first, -65.0f, "lifecycle: first frame view pitch is -65");
        check_near(last, -65.0f, "lifecycle: view pitch holds -65 over 100 frames");
        check_near(first, last, "lifecycle: no drift in the transported pitch");
    }

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
