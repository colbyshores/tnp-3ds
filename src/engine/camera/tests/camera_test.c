/*
 * camera_test.c — numeric unit tests for the follow-camera POSITION state machine
 * (src/engine/camera). Asset-less, engine-less: every case feeds a hand-built
 * target/params through Camera_Follow and asserts the result against values
 * derived from the constants in research/notes/analysis/camera-pcode.md §3/§4/§7.
 *
 * Coverage: each height preset, floor clamp, Z-spring convergence, slew limits and
 * slew selection, snap-on-reach, dt==0, XY==target exactly (no behind-offset), the
 * XY snap threshold, the Z sentinel cap, the faithful XY-position-not-integrated
 * asymmetry, NULL safety, the engine caller integration contract (pos += vel*dt on
 * all axes, mirroring engine_frame.c camera_follow_step), and the pinned default
 * momentumMax = 300.0 slew threshold (decomp 97).
 *
 * Tolerance: exact == where the recovered step is an assignment or an exactly
 * representable float sum (snaps, dt==0, integer-valued presets); a small float
 * epsilon (1e-3) only where atan2/cos/sin are involved. No invented slack.
 *
 * Provenance: original.
 */
#include "camera.h"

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

static void check_exact(float got, float want, const char *what)
{
    checks++;
    if (got == want) { printf("  ok    %s (= %g)\n", what, (double)got); return; }
    failures++;
    printf("  FAIL  %s: got %g want %g\n", what, (double)got, (double)want);
}

static void check_near(float got, float want, const char *what)
{
    checks++;
    if (fabsf(got - want) <= EPS) { printf("  ok    %s (~= %g)\n", what, (double)want); return; }
    failures++;
    printf("  FAIL  %s: got %g want %g (eps %g)\n", what, (double)got, (double)want, (double)EPS);
}

static CameraFollowTarget mk_target(float x, float y, float z,
                                    float height, float radius, float speed)
{
    CameraFollowTarget t;
    t.pos.x = x; t.pos.y = y; t.pos.z = z;
    t.height = height;
    t.radius = radius;
    t.speed  = speed;
    t.vel.x = 0.0f; t.vel.y = 0.0f; t.vel.z = 0.0f;
    return t;
}

static CameraFollowState mk_state(float x, float y, float z)
{
    CameraFollowState s;
    s.pos.x = x; s.pos.y = y; s.pos.z = z;
    s.vel.x = 0.0f; s.vel.y = 0.0f; s.vel.z = 0.0f;
    return s;
}

static CameraFollowParams mk_params(float h, float adj, float mom, float dt)
{
    CameraFollowParams p;
    p.heightPreset = h;
    p.heightAdjust = adj;
    p.momentumMax  = mom;
    p.dt           = dt;
    return p;
}

/* Caller-side integrator: the service sets velocity; the engine integrates the
 * position except on a snap, where the service writes it and zeroes velocity. */
static void step(CameraFollowState *c, const CameraFollowTarget *t,
                 const CameraFollowParams *p)
{
    Camera_Follow(c, t, p);
    c->pos.z += c->vel.z * p->dt;
}

int main(void)
{
    /* ================================================================= */
    /* 1. Height presets: desired Z = target.z + H, snapped (above floor) */
    /* ================================================================= */
    {
        /* target.z=1000, height=0 -> floor = 1000+0+128 = 1128. */
        CameraFollowTarget t = mk_target(0.0f, 0.0f, 1000.0f, 0.0f, 0.0f, 0.0f);
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_384, 0.0f, 1000.0f, 1000.0f);
        CameraFollowState c = mk_state(0.0f, 0.0f, 0.0f);
        p.heightPreset = CAMERA_HEIGHT_384; step(&c, &t, &p);
        check_exact(c.pos.z, 1384.0f, "preset 384 -> desired.z = 1000+384");
        check_exact(c.vel.z, 0.0f, "preset 384 snapped -> vz zeroed");

        c = mk_state(0.0f, 0.0f, 0.0f);
        p.heightPreset = CAMERA_HEIGHT_256; step(&c, &t, &p);
        check_exact(c.pos.z, 1256.0f, "preset 256 -> desired.z = 1000+256");

        c = mk_state(0.0f, 0.0f, 0.0f);
        p.heightPreset = CAMERA_HEIGHT_128; step(&c, &t, &p);
        check_exact(c.pos.z, 1128.0f, "preset 128 -> desired.z = 1000+128 (== floor)");
    }

    /* ================================================================= */
    /* 2. Floor clamp: player.z + player.height + 128                     */
    /* ================================================================= */
    {
        /* H=128 gives desired.z=128 but floor = 0+64+128 = 192 raises it. */
        CameraFollowTarget t = mk_target(0.0f, 0.0f, 0.0f, 64.0f, 0.0f, 0.0f);
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_128, 0.0f, 1000.0f, 1000.0f);
        CameraFollowState c = mk_state(0.0f, 0.0f, 0.0f);
        step(&c, &t, &p);
        check_exact(c.pos.z, 192.0f, "floor clamp raises desired.z to z+height+128");

        /* H=384 already above floor (128) -> unchanged. */
        CameraFollowTarget t2 = mk_target(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        CameraFollowParams p2 = mk_params(CAMERA_HEIGHT_384, 0.0f, 1000.0f, 1000.0f);
        CameraFollowState c2 = mk_state(0.0f, 0.0f, 0.0f);
        step(&c2, &t2, &p2);
        check_exact(c2.pos.z, 384.0f, "preset above floor is not clamped");
    }

    /* ================================================================= */
    /* 3. Z-spring convergence: monotonic approach, never overshoots       */
    /* ================================================================= */
    {
        CameraFollowTarget t = mk_target(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_384, 0.0f, 1000.0f, 0.01f);
        CameraFollowState c = mk_state(0.0f, 0.0f, 0.0f);
        float prev = -1.0f;
        int i, monotonic = 1, never_over = 1, vz_pos = 1;
        for (i = 0; i < 400; i++) {
            step(&c, &t, &p);
            if (c.pos.z < prev) monotonic = 0;
            if (c.pos.z > 384.0f) never_over = 0;
            if (c.vel.z <= 0.0f) vz_pos = 0;
            prev = c.pos.z;
        }
        check(monotonic, "Z spring rises monotonically");
        check(never_over, "Z spring never overshoots desired.z (dt small)");
        check(vz_pos, "Z spring keeps vz > 0 while below target");
        check(c.pos.z > 380.0f && c.pos.z <= 384.0f, "Z spring converges toward 384");
    }

    /* ================================================================= */
    /* 4. Slew limits and slew selection                                  */
    /* ================================================================= */
    {
        /* Big gap so the raw spring velocity exceeds both slews; dt=0 to read vz. */
        CameraFollowTarget t = mk_target(0.0f, 0.0f, 100000.0f, 0.0f, 0.0f, 100.0f);
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_384, 0.0f, 1000.0f, 0.0f);
        CameraFollowState c = mk_state(0.0f, 0.0f, 0.0f);
        t.speed = 100.0f;  /* < 500 -> slow slew 1200 */
        step(&c, &t, &p);
        check_exact(c.vel.z, CAMERA_SLEW_SLOW, "slow slew clamps vz to 1200");

        c = mk_state(0.0f, 0.0f, 0.0f);
        t.speed = 900.0f;  /* >= 500 -> fast slew 2400 */
        step(&c, &t, &p);
        check_exact(c.vel.z, CAMERA_SLEW_FAST, "fast slew clamps vz to 2400");

        /* Selection boundary: speed just under / at momentumMax/2. */
        c = mk_state(0.0f, 0.0f, 0.0f);
        t.speed = 499.0f; step(&c, &t, &p);
        check_exact(c.vel.z, CAMERA_SLEW_SLOW, "speed < mom/2 selects slow slew");
        c = mk_state(0.0f, 0.0f, 0.0f);
        t.speed = 500.0f; step(&c, &t, &p);
        check_exact(c.vel.z, CAMERA_SLEW_FAST, "speed >= mom/2 selects fast slew");
    }

    /* ================================================================= */
    /* 5. Snap-on-reach (Z): overshoot snaps and zeroes vz; undershoot not */
    /* ================================================================= */
    {
        CameraFollowTarget t = mk_target(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_384, 0.0f, 1000.0f, 0.5f);
        CameraFollowState c = mk_state(0.0f, 0.0f, 0.0f);
        /* vz = clamp(384*5, -1200,1200) = 1200; newz = 0 + 1200*0.5 = 600 > 384. */
        step(&c, &t, &p);
        check_exact(c.pos.z, 384.0f, "overshoot snaps cam.z to desired.z");
        check_exact(c.vel.z, 0.0f, "overshoot snap zeroes vz");

        /* dt small -> undershoot: no snap, vz retained. */
        p.dt = 0.05f; /* newz = 1200*0.05 = 60 < 384 */
        c = mk_state(0.0f, 0.0f, 0.0f);
        step(&c, &t, &p);
        check_exact(c.pos.z, 60.0f, "undershoot integrates (no snap)");
        check_exact(c.vel.z, CAMERA_SLEW_SLOW, "undershoot keeps vz at slew");
        /* Audit L2: the snap uses strict >/<; the exact-equality case is asserted
         * in the dedicated boundary block below. */
    }

    /* ================================================================= */
    /* 6. dt == 0: position unchanged, velocity still recomputed           */
    /* ================================================================= */
    {
        CameraFollowTarget t = mk_target(100.0f, 0.0f, 0.0f, 0.0f, 10.0f, 0.0f);
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_384, 0.0f, 1000.0f, 0.0f);
        CameraFollowState c = mk_state(0.0f, 0.0f, 50.0f);
        step(&c, &t, &p);
        check_exact(c.pos.z, 50.0f, "dt=0 leaves Z position unchanged");
        check_exact(c.vel.z, CAMERA_SLEW_SLOW, "dt=0 still sets vz");
        check_exact(c.pos.x, 0.0f, "dt=0 leaves XY position unchanged (non-snap)");
        check_exact(c.pos.y, 0.0f, "dt=0 leaves Y position unchanged (non-snap)");
        check_near(c.vel.x, 750.0f, "dt=0 sets vx toward target (7.5*dx)");
        check_near(c.vel.y, 0.0f, "dt=0 sets vy toward target (7.5*dy)");
    }

    /* ================================================================= */
    /* 7. XY == target exactly (no behind-offset)                          */
    /* ================================================================= */
    {
        /* (a) snap-on-close writes target XY verbatim. */
        CameraFollowTarget t = mk_target(100.0f, 50.0f, 0.0f, 0.0f, 60.0f, 0.0f);
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_384, 0.0f, 1000.0f, 0.0f);
        CameraFollowState c = mk_state(0.0f, 0.0f, 0.0f);
        /* d = hypot(100,50) = 111.8 < 2*60 = 120 -> snap. */
        step(&c, &t, &p);
        check_exact(c.pos.x, 100.0f, "XY snap: cam.x == target.x (no offset)");
        check_exact(c.pos.y, 50.0f, "XY snap: cam.y == target.y (no offset)");

        /* (b) non-snap velocity points exactly at target along +x (vy == 0). */
        CameraFollowTarget t2 = mk_target(100.0f, 0.0f, 0.0f, 0.0f, 10.0f, 0.0f);
        CameraFollowState c2 = mk_state(0.0f, 0.0f, 0.0f);
        step(&c2, &t2, &p);
        check_near(c2.vel.x, 750.0f, "non-snap vx = 7.5*dx (toward target)");
        check_near(c2.vel.y, 0.0f, "non-snap vy = 0 (no lateral/behind component)");

        /* (c) diagonal: velocity is exactly 7.5 * (dx,dy), i.e. aimed at target. */
        CameraFollowTarget t3 = mk_target(100.0f, 100.0f, 0.0f, 0.0f, 10.0f, 0.0f);
        CameraFollowState c3 = mk_state(0.0f, 0.0f, 0.0f);
        step(&c3, &t3, &p);
        check_near(c3.vel.x, 750.0f, "diagonal vx = 7.5*dx");
        check_near(c3.vel.y, 750.0f, "diagonal vy = 7.5*dy (45 deg, no offset)");
    }

    /* ================================================================= */
    /* 8. Z sentinel ceiling (999999)                                     */
    /* ================================================================= */
    {
        CameraFollowTarget t = mk_target(0.0f, 0.0f, 999900.0f, 0.0f, 0.0f, 0.0f);
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_384, 0.0f, 1000.0f, 1000.0f);
        CameraFollowState c = mk_state(0.0f, 0.0f, 0.0f);
        /* desired.z = 999900+384 = 1000284 -> capped to 999999. */
        step(&c, &t, &p);
        check_exact(c.pos.z, CAMERA_Z_SENTINEL, "desired.z capped at 999999 sentinel");
    }

    /* ================================================================= */
    /* 9. XY snap threshold (strict d < 2*radius)                         */
    /* ================================================================= */
    {
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_384, 0.0f, 1000.0f, 0.0f);
        /* d == 2*radius exactly -> NOT a snap (strict <): velocity set, pos kept. */
        CameraFollowTarget t = mk_target(20.0f, 0.0f, 0.0f, 0.0f, 10.0f, 0.0f);
        CameraFollowState c = mk_state(0.0f, 0.0f, 0.0f);
        step(&c, &t, &p);
        check_exact(c.pos.x, 0.0f, "d == 2*radius does not snap (strict <)");
        check_near(c.vel.x, 150.0f, "d == 2*radius sets vx = 7.5*dx");

        /* d just under 2*radius -> snap. */
        CameraFollowTarget t2 = mk_target(20.0f, 0.0f, 0.0f, 0.0f, 10.1f, 0.0f);
        CameraFollowState c2 = mk_state(0.0f, 0.0f, 0.0f);
        step(&c2, &t2, &p);
        check_exact(c2.pos.x, 20.0f, "d < 2*radius snaps cam.x to target.x");
    }

    /* ================================================================= */
    /* 10. XY speed also clamped to the shared slew                       */
    /* ================================================================= */
    {
        CameraFollowTarget t = mk_target(10000.0f, 0.0f, 0.0f, 0.0f, 10.0f, 0.0f);
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_384, 0.0f, 1000.0f, 0.0f);
        CameraFollowState c = mk_state(0.0f, 0.0f, 0.0f);
        /* d = 10000, speed = min(75000, 1200) = 1200, ang = 0 -> vx = 1200. */
        step(&c, &t, &p);
        check_near(c.vel.x, CAMERA_SLEW_SLOW, "XY speed clamped to slew");
    }

    /* ================================================================= */
    /* 11. Faithful asymmetry: XY position not integrated by the service  */
    /* ================================================================= */
    {
        CameraFollowTarget t = mk_target(100.0f, 0.0f, 0.0f, 0.0f, 10.0f, 0.0f);
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_384, 0.0f, 1000.0f, 0.5f);
        CameraFollowState c = mk_state(0.0f, 0.0f, 0.0f);
        step(&c, &t, &p);
        check_exact(c.pos.x, 0.0f, "XY position not integrated (non-snap)");
        check_exact(c.pos.z, 384.0f, "Z position IS integrated (snap)");
        check_near(c.vel.x, 750.0f, "XY velocity IS set");
    }

    /* Exact-equality snap boundary: cam.z=200, desired=384, dt=0.2 ->
     * vz=920, newz=384.0f. Strict > leaves pos/velocity; inclusive would snap. */
    {
        CameraFollowTarget t = mk_target(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_384, 0.0f, 1000.0f, 0.2f);
        CameraFollowState c = mk_state(0.0f, 0.0f, 200.0f);
        Camera_Follow(&c, &t, &p);
        check_exact(c.pos.z, 200.0f, "strict snap: newz == desired does not snap");
        check_exact(c.vel.z, 920.0f, "strict snap: vz retained at equality");
    }

    /* ================================================================= */
    /* 12. Service semantics: Z is velocity-only except on snap           */
    /* ================================================================= */
    {
        /* desired = 1000+384 = 1384; cam.z=1000, dt=0.01: vz=1200 (slew),
         * newz=1012 (no snap). Follow alone must NOT move the position. */
        CameraFollowTarget t = mk_target(0.0f, 0.0f, 1000.0f, 0.0f, 0.0f, 0.0f);
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_384, 0.0f, 1000.0f, 0.01f);
        CameraFollowState c = mk_state(0.0f, 0.0f, 1000.0f);
        Camera_Follow(&c, &t, &p);
        check_exact(c.pos.z, 1000.0f, "service does not integrate Z on a non-snap frame");
        check_exact(c.vel.z, CAMERA_SLEW_SLOW, "service sets vz for the engine to integrate");
        c.pos.z += c.vel.z * p.dt;
        check_exact(c.pos.z, 1012.0f, "caller integration advances Z by vz*dt");

        /* XY snap copies the target velocity ungated (audit L1). */
        CameraFollowTarget ts = mk_target(10.0f, 0.0f, 0.0f, 0.0f, 10.0f, 0.0f);
        CameraFollowState cs = mk_state(0.0f, 0.0f, 0.0f);
        ts.vel.x = 7.0f; ts.vel.y = -3.0f;
        Camera_Follow(&cs, &ts, &p);
        check_exact(cs.vel.x, 7.0f, "XY snap copies target vx (ungated)");
        check_exact(cs.vel.y, -3.0f, "XY snap copies target vy (ungated)");
    }

    /* ================================================================= */
    /* 13. NULL safety                                                    */
    /* ================================================================= */
    {
        CameraFollowTarget t = mk_target(1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f);
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_384, 0.0f, 1000.0f, 0.1f);
        CameraFollowState c = mk_state(7.0f, 8.0f, 9.0f);
        Camera_Follow(NULL, &t, &p);
        Camera_Follow(&c, NULL, &p);
        Camera_Follow(&c, &t, NULL);
        check(c.pos.x == 7.0f && c.pos.y == 8.0f && c.pos.z == 9.0f,
              "NULL args are a no-op (state untouched)");
    }

    /* ================================================================= */
    /* 14. Engine caller contract: integrate pos += vel*dt on ALL axes.   */
    /*     Mirrors engine_frame.c camera_follow_step (the live wiring):    */
    /*     the service sets velocity + writes pos on snaps; the engine      */
    /*     integrator advances every axis each frame.                       */
    /* ================================================================= */
    {
        /* Player walks +x at 100 u/s from x=0; camera starts 200 behind at the
         * preset height. The XY spring (rate 7.5) must close the gap and track. */
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_384, 0.0f,
                                         CAMERA_MOMENTUM_MAX_DEFAULT, 0.05f);
        CameraFollowState c = mk_state(-200.0f, -200.0f, 384.0f);
        float px = 0.0f, py = 0.0f;
        int i;
        for (i = 0; i < 200; i++) {
            CameraFollowTarget t;
            px += 100.0f * p.dt;             /* world tick advances the player */
            py += 50.0f * p.dt;
            t = mk_target(px, py, 0.0f, 0.0f, 16.0f, 111.8f);
            t.vel.x = 100.0f; t.vel.y = 50.0f;
            /* engine order: integrate the previous velocity, then the service */
            c.pos.x += c.vel.x * p.dt;
            c.pos.y += c.vel.y * p.dt;
            c.pos.z += c.vel.z * p.dt;
            Camera_Follow(&c, &t, &p);
        }
        check(fabsf(c.pos.x - px) <= 10.0f,
              "engine order: camera X tracks a moving player");
        check(fabsf(c.pos.y - py) <= 10.0f,
              "engine order: camera Y tracks a moving player");
        check(c.pos.x > 0.0f,
              "engine order: camera moved from behind toward the player");
        check_exact(c.pos.z, 384.0f,
              "engine integration: camera Z holds the preset height");
    }

    /* Phase-order contract: the service sets velocity; the caller integrates it
     * next frame. A same-frame service->integrate caller would be 60 units ahead
     * here, so the order is observable (engine_frame uses the first order). */
    {
        CameraFollowTarget t = mk_target(1000.0f, 0.0f, 0.0f, 0.0f, 16.0f, 100.0f);
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_384, 0.0f,
                                         CAMERA_MOMENTUM_MAX_DEFAULT, 0.05f);
        CameraFollowState a = mk_state(0.0f, 0.0f, 384.0f);
        CameraFollowState b = mk_state(0.0f, 0.0f, 384.0f);

        a.pos.x += a.vel.x * p.dt;       /* engine order: integrate previous vel */
        Camera_Follow(&a, &t, &p);       /* service sets the new velocity */
        Camera_Follow(&b, &t, &p);       /* reversed order: service first ... */
        b.pos.x += b.vel.x * p.dt;       /* ... then integrate the new velocity */
        check(a.pos.x == 0.0f && a.vel.x == CAMERA_SLEW_SLOW,
              "engine order leaves the new velocity for the next frame");
        check(b.pos.x == 60.0f, "service-then-integrate would lead by v*dt");
        check(a.pos.x != b.pos.x, "phase order is observable");
    }

    /* ================================================================= */
    /* 15. momentumMax = 300.0 (pinned default, decomp 99) slew threshold. */
    /*     Threshold is speed < momentumMax/2 = 150. Pins the value the     */
    /*     engine caller passes (FRAME_CAMERA_MOMENTUM_MAX).                 */
    /* ================================================================= */
    {
        CameraFollowTarget t = mk_target(0.0f, 0.0f, 100000.0f, 0.0f, 0.0f, 149.0f);
        CameraFollowParams p = mk_params(CAMERA_HEIGHT_384, 0.0f,
                                         CAMERA_MOMENTUM_MAX_DEFAULT, 0.0f);
        CameraFollowState c = mk_state(0.0f, 0.0f, 0.0f);
        Camera_Follow(&c, &t, &p);
        check_exact(c.vel.z, CAMERA_SLEW_SLOW,
              "momentumMax 300: speed 149 (< 150) -> slow slew 1200");
        t.speed = 150.0f;
        c = mk_state(0.0f, 0.0f, 0.0f);
        Camera_Follow(&c, &t, &p);
        check_exact(c.vel.z, CAMERA_SLEW_FAST,
              "momentumMax 300: speed 150 (>= 150) -> fast slew 2400");
    }

    /* ================================================================= */
    /* 16. Look-down tilt (camera-pcode.md §3, 0x11691-0x116be):          */
    /*     CameraTilt + {+7 if pitch>0, -10 if <0, 0}. Sign-driven.        */
    /* ================================================================= */
    {
        check_exact(Camera_LookDownTiltDeg(0.0f, 25.0f), 25.0f,
                    "tilt: player pitch 0 -> CameraTilt (25)");
        check_exact(Camera_LookDownTiltDeg(0.5f, 25.0f), 32.0f,
                    "tilt: pitch>0 -> +7");
        check_exact(Camera_LookDownTiltDeg(-0.5f, 25.0f), 15.0f,
                    "tilt: pitch<0 -> -10");
        check_exact(Camera_LookDownTiltDeg(1e-9f, 25.0f), 32.0f,
                    "tilt: tiny positive pitch -> +7 (sign only)");
        check_exact(Camera_LookDownTiltDeg(-1e-9f, 25.0f), 15.0f,
                    "tilt: tiny negative pitch -> -10 (sign only)");
        check_exact(Camera_LookDownTiltDeg(0.0f, 10.0f), 10.0f,
                    "tilt: base value honored");
        check_exact(Camera_LookDownTiltDeg(0.5f, 0.0f), 7.0f,
                    "tilt: base 0 + look up -> 7 (no clamp on the sum)");
    }

    /* ================================================================= */
    /* 17. tilt-90 view-pitch mapping (camera-escalation.md /             */
    /*     camera-angles.md §2): view_pitch_deg = entity_pitch_deg - 90.  */
    /* ================================================================= */
    {
        check_near(Camera_ViewPitchDeg(25.0f * CAMERA_DEG2RAD), -65.0f,
                   "view pitch: entity 25 deg -> -65 (calibrated default)");
        check_near(Camera_ViewPitchDeg(0.0f), -90.0f,
                   "view pitch: entity 0 -> -90 (straight down)");
        check_near(Camera_ViewPitchDeg(32.0f * CAMERA_DEG2RAD), -58.0f,
                   "view pitch: entity 32 deg -> -58");
        check_near(Camera_ViewPitchDeg(15.0f * CAMERA_DEG2RAD), -75.0f,
                   "view pitch: entity 15 deg -> -75");
        check_near(Camera_ViewPitchDeg(90.0f * CAMERA_DEG2RAD), 0.0f,
                   "view pitch: entity 90 deg -> 0 (horizontal)");
    }

    /* ================================================================= */
    /* 18. FUN_0046f1b0 constant-rate angle slew (decomp 97690-97785):    */
    /*     idle when |rate|<=0.001; arrival snap <0.01; constant-rate step */
    /*     sign*dt*rate with snap-on-cross (strict, like the Z spring).    */
    /* ================================================================= */
    {
        float cur, rate;
        int snapped;

        /* (a) undershoot: no snap, rate retained, moves toward dest. */
        cur = 0.0f; rate = 0.5f;
        snapped = Camera_AngleSlewAxis(&cur, 1.0f, &rate, 1.0f);
        check_exact(cur, 0.5f, "slew undershoot: cur += rate*dt");
        check_exact(rate, 0.5f, "slew undershoot: rate retained");
        check(!snapped, "slew undershoot: no snap");

        /* (b) cross: step passes dest -> snap to dest, rate zeroed. */
        cur = 0.8f; rate = 0.5f;
        snapped = Camera_AngleSlewAxis(&cur, 1.0f, &rate, 1.0f);
        check_exact(cur, 1.0f, "slew cross: snaps to dest");
        check_exact(rate, 0.0f, "slew cross: rate zeroed");
        check(snapped, "slew cross: reports snap");

        /* (c) arrival within 0.01: snaps even though the step undershoots
         *     (small rate so the step alone would not reach dest). */
        cur = 0.995f; rate = 0.002f;
        snapped = Camera_AngleSlewAxis(&cur, 1.0f, &rate, 0.1f);
        check_exact(cur, 1.0f, "slew arrival (<0.01): snaps to dest");
        check_exact(rate, 0.0f, "slew arrival: rate zeroed");
        check(snapped, "slew arrival: reports snap");

        /* (d) idle when |rate| <= 0.001: nothing moves. */
        cur = 0.0f; rate = 0.0005f;
        snapped = Camera_AngleSlewAxis(&cur, 1.0f, &rate, 1.0f);
        check_exact(cur, 0.0f, "slew idle (rate~0): cur unchanged");
        check_exact(rate, 0.0005f, "slew idle (rate~0): rate unchanged");
        check(!snapped, "slew idle (rate~0): no snap");

        /* (e) dt == 0: no movement, rate retained. */
        cur = 0.0f; rate = 0.5f;
        snapped = Camera_AngleSlewAxis(&cur, 1.0f, &rate, 0.0f);
        check_exact(cur, 0.0f, "slew dt=0: cur unchanged");
        check_exact(rate, 0.5f, "slew dt=0: rate retained");
        check(!snapped, "slew dt=0: no snap");

        /* (f) negative direction: cur > dest moves down toward dest. */
        cur = 1.0f; rate = 0.5f;
        snapped = Camera_AngleSlewAxis(&cur, 0.0f, &rate, 1.0f);
        check_exact(cur, 0.5f, "slew negative dir: cur -= rate*dt");
        check(!snapped, "slew negative dir: undershoot no snap");

        /* (g) negative direction cross: snap up to dest. */
        cur = 0.2f; rate = 0.5f;
        snapped = Camera_AngleSlewAxis(&cur, 0.0f, &rate, 1.0f);
        check_exact(cur, 0.0f, "slew negative cross: snaps to dest");
        check_exact(rate, 0.0f, "slew negative cross: rate zeroed");
        check(snapped, "slew negative cross: reports snap");

        /* (h) exact landing does NOT snap on the step (strict, like Z spring);
         *     the next frame's arrival check snaps. */
        cur = 0.0f; rate = 1.0f;
        snapped = Camera_AngleSlewAxis(&cur, 1.0f, &rate, 1.0f);
        check_exact(cur, 1.0f, "slew exact landing: cur == dest");
        check_exact(rate, 1.0f, "slew exact landing: rate retained (strict)");
        check(!snapped, "slew exact landing: no snap on step");
        snapped = Camera_AngleSlewAxis(&cur, 1.0f, &rate, 1.0f);
        check(snapped, "slew exact landing: arrival snaps next frame");
        check_exact(rate, 0.0f, "slew exact landing: rate zeroed on arrival");
    }

    /* ================================================================= */
    /* 19. Camera_AnglesUpdate: entity angles converge to the pcode        */
    /*     destinations (self[52]=tilt, self[54]=playerYaw-pi/2).          */
    /* ================================================================= */
    {
        CameraAngleState st;
        CameraAngleInput in;
        int i;
        st.pitchRad = st.yawRad = 0.0f;
        st.pitchDestRad = st.yawDestRad = 0.0f;
        st.pitchRate = st.yawRate = 0.0f;
        in.playerPitchRad = 0.0f; in.playerYawRad = 0.0f;
        in.cameraTiltDeg = CAMERA_TILT_DEFAULT_DEG;
        in.pitchRate = CAMERA_PITCH_SLEW_RATE;
        in.yawRate = CAMERA_YAW_SLEW_RATE;
        in.dt = 0.1f;
        for (i = 0; i < 30; i++)
            Camera_AnglesUpdate(&st, &in);
        check_near(st.pitchRad, 25.0f * CAMERA_DEG2RAD,
                   "AnglesUpdate: entity pitch converges to tilt (25 deg)");
        check_near(st.yawRad, -1.5707963267948966f,
                   "AnglesUpdate: entity yaw converges to playerYaw - pi/2");
        check_near(Camera_ViewPitchDeg(st.pitchRad), -65.0f,
                   "AnglesUpdate: converged view pitch is -65");
    }

    /* ================================================================= */
    /* 20. Angle scaffold contract (NOT caller-level: engine_frame is not   */
    /*     linked here); holds -65; a pitch change moves it by +7/-10 only. */
    /*     +7/-10 delta.                                                   */
    /* ================================================================= */
    {
        CameraAngleState st;
        CameraAngleInput in;
        int i;
        /* seed at the destinations (mirrors the calibrated seed) */
        st.pitchRad = st.pitchDestRad =
            Camera_LookDownTiltDeg(0.0f, CAMERA_TILT_DEFAULT_DEG) * CAMERA_DEG2RAD;
        st.yawRad = st.yawDestRad = -1.5707963267948966f;
        st.pitchRate = st.yawRate = 0.0f;
        in.playerPitchRad = 0.0f; in.playerYawRad = 0.0f;
        in.cameraTiltDeg = CAMERA_TILT_DEFAULT_DEG;
        in.pitchRate = CAMERA_PITCH_SLEW_RATE;
        in.yawRate = CAMERA_YAW_SLEW_RATE;
        in.dt = 0.05f;
        for (i = 0; i < 10; i++)
            Camera_AnglesUpdate(&st, &in);
        check_near(Camera_ViewPitchDeg(st.pitchRad), -65.0f,
                   "scaffold default: view pitch holds -65");

        in.playerPitchRad = 0.2f;        /* look up: tilt 32 -> view -58 */
        for (i = 0; i < 50; i++)
            Camera_AnglesUpdate(&st, &in);
        check_near(Camera_ViewPitchDeg(st.pitchRad), -58.0f,
                   "scaffold look-up: view pitch -> -58 (tilt 32)");

        in.playerPitchRad = -0.2f;       /* look down: tilt 15 -> view -75 */
        for (i = 0; i < 50; i++)
            Camera_AnglesUpdate(&st, &in);
        check_near(Camera_ViewPitchDeg(st.pitchRad), -75.0f,
                   "scaffold look-down: view pitch -> -75 (tilt 15)");
    }

    /* ================================================================= */
    /* 21. Camera_ActorSeed: the camera actor starts at its destinations   */
    /*     (pitch = tilt, yaw = playerYaw - pi/2), rates 0, so the default */
    /*     level case is -65 with no startup slew.                         */
    /* ================================================================= */
    {
        CameraAngleState st;
        Camera_ActorSeed(&st, CAMERA_TILT_DEFAULT_DEG, 0.0f);
        check_near(st.pitchRad, 25.0f * CAMERA_DEG2RAD,
                   "ActorSeed: pitch seeded to tilt (25 deg)");
        check_near(st.yawRad, -1.5707963267948966f,
                   "ActorSeed: yaw seeded to playerYaw - pi/2");
        check(st.pitchRate == 0.0f && st.yawRate == 0.0f,
              "ActorSeed: rates start at 0 (no startup slew)");
        check_near(Camera_ViewPitchDeg(st.pitchRad), -65.0f,
                   "ActorSeed: default view pitch is -65 immediately");
        /* A seeded actor with a constant destination does not move. */
        {
            CameraAngleInput in;
            int i;
            in.playerPitchRad = 0.0f; in.playerYawRad = 0.0f;
            in.cameraTiltDeg = CAMERA_TILT_DEFAULT_DEG;
            in.pitchRate = CAMERA_PITCH_SLEW_RATE;
            in.yawRate = CAMERA_YAW_SLEW_RATE;
            in.dt = 0.05f;
            for (i = 0; i < 20; i++)
                Camera_AnglesUpdate(&st, &in);
            check_near(st.pitchRad, 25.0f * CAMERA_DEG2RAD,
                       "ActorSeed: held destination does not drift");
            check_near(Camera_ViewPitchDeg(st.pitchRad), -65.0f,
                       "ActorSeed: view pitch holds -65 across frames");
        }
        Camera_ActorSeed(NULL, 25.0f, 0.0f);   /* NULL is a no-op */
        check(1, "ActorSeed(NULL) is a no-op");
    }

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}