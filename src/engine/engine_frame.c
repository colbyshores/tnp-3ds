/*
 * engine_frame.c — VP_Frame 0x480a10 translated to PAL calls, phases stubbed.
 *
 * Phase sequence and names are taken from the decompiled frame loop
 * reconstruction in research/notes/analysis/renderer.md §2 (profile markers
 * FUN_004493d0("...") reveal the intended phase names: "DemoCmds", "Input",
 * "CL_Update", "SV_Update", "Before Render", "Before Blit", "AfterBlit").
 * Every phase below is an empty stub except the time bookkeeping, the two PAL
 * seams the loop is required to drive (input pump, present) and the per-frame
 * stat line — the original prints "%2.2f fps %u/%u/%u  S: %3u L: %3d" behind
 * a display flag (_DAT_006914bc); we log an equivalent line through PAL_Log.
 *
 * Platform effects in this file go through pal.h ONLY: PAL_Time_Seconds,
 * PAL_Input_Pump, PAL_Video_Update, PAL_Log. PAL_Input_Pump and
 * PAL_Video_Update are init-guarded no-ops until their subsystems call
 * PAL_Input_Init / PAL_Video_Init, so the loop is headless-safe today.
 */
#include "engine_frame.h"
#include "engine_subsystems.h"
#include "world/world.h"
#include "scene/scene.h"
#include "trace/trace.h"

#include "pal.h"

typedef struct {
    double last_time;   /* clock at previous Engine_Frame entry          */
    double frame_time;  /* DAT_006bc684 analogue: seconds this frame     */
    double total_time;  /* DAT_006bc64c analogue: monotonic total clock  */
    long   frame_count;
    /* Per-frame render counters, DAT_006b61cc (faces visited),
     * DAT_006b61d4 (faces drawn), DAT_006b73bc (spans drawn),
     * DAT_006bc60c (MungeTexture calls). Reset every frame like the
     * original does between "Before Render" and R_RenderFrame. */
    unsigned long faces_visited;
    unsigned long faces_drawn;
    unsigned long spans_drawn;
    unsigned long texture_munges;
} engine_frame_state_t;

static engine_frame_state_t fr;

/* --- VP_Frame phase stubs, in original order (renderer.md §2) ----------- */

/* renderer.md §2 line 1: "demo/time bookkeeping" + demo record/playback.
 * (The note attributes the demo step to FUN_00449830, while
 * research/notes/names/hotpath.csv names 0x449830 NET_EndFrame — the
 * attribution is unresolved, so the phase is kept by its profile-marker
 * name "DemoCmds" (FUN_004493d0) and the stub takes no side on it.) */
static void phase_demo_cmds(void) { }

/* tic / client tick pump, FUN_00419f80 in renderer.md §2. */
static void phase_tic_pump(void) { }

/* "Input" marker; device poll VP_PollInputDevices 0x47e8e0
 * (research/notes/names/hotpath.csv). The PAL seam for the input pump is
 * pal.h §7 PAL_Input_Pump ("called once per frame from the input phase of
 * the frame loop"). No-op until the input subsystem calls PAL_Input_Init. */
static void phase_input(void) { PAL_Input_Pump(); }

/* "CL_Update" marker; client frame step, e.g. CL_SendMove 0x419d30,
 * CL_PredictMove 0x416600 (research/notes/names/hotpath.csv). */
static void phase_client_update(void) { }

/* "SV_Update" marker; server frame step, e.g. SV_RunServerThink 0x44d930,
 * VP_FramePolyobjs 0x478de0 (research/notes/names/hotpath.csv).
 *
 * The entity update lives here: in VP_Frame, Actor_TickEntities (FUN_00402b80)
 * is called right after SV_RunServerThink (decomp:116276), and it is the sweep
 * that runs each entity's per-frame script. The retail per-frame entry is the
 * message pump PC_RunEntityMessages, whose handler dispatch is unpinned
 * (research/notes/analysis/pcode-messages.md §4), so the port drives the World
 * tick driver over the caller-set / pinned spawn-time entries it can resolve.
 * World_Tick is fault-isolating and a no-op on an empty pool, so this is safe
 * headless and with no pack. */
static void phase_server_update(void)
{
    World *w = Engine_World();
    if (w != NULL)
        World_Tick(w, (float)fr.frame_time);
    Scene_SetAnimTime((float)fr.total_time);   /* drive entity animation (audit) */
}

/* VID service pair VID_FlipFrame 0x47e630 / VID_ClearPaletteCache 0x4848e0
 * (research/notes/names/hotpath.csv). */
static void phase_vid_service(void) { }

/* "Before Render": SND_Update 0x476390 (10 Hz mixer refresh, audio.csv),
 * HUD_ComposeFrame 0x48bd30, CL_PredictMove 0x416600 (renderer.md §2).
 * In this port the audio subsystem's per-frame reap runs from
 * Engine_UpdateSubsystems (the g_subsystems audio row, a few phases earlier);
 * the phase slot is kept for the remaining Before-Render work. */
static void phase_before_render(void) { }

/* DAT_006b61cc = DAT_006b61d4 = DAT_006b73bc = DAT_006bc60c = 0 in the
 * original, immediately before the render call (renderer.md §2). */
static void reset_frame_counters(void)
{
    fr.faces_visited = 0;
    fr.faces_drawn   = 0;
    fr.spans_drawn   = 0;
    fr.texture_munges = 0;
}

/* R_RenderFrame 0x486670 (zone 0). When the renderer gains behaviour, the
 * x87 control-word bracket PAL_FpuBeginRender/PAL_FpuEndRender
 * (VID_BeginFrame 0x47e360 / VID_EndFrame 0x47e380, renderer.md §3) belongs
 * inside this phase — the PAL decides whether the effect is real (pal.h §2).
 * Not called here: the renderer is a stub, so there is no span to bracket. */
static void phase_render(void) { }

/* Network frame close, NET_EndFrame / NET_IdleFrame 0x449830 / 0x449d00
 * (research/notes/names/hotpath.csv, both "1 caller (VP_Frame)"). */
static void phase_net_end(void) { }

/* --- stat line (original emits "%2.2f fps ..." behind _DAT_006914bc, renderer.md §2) --- */

static size_t fmt_append(char *buf, size_t cap, size_t pos, const char *s)
{
    while (*s && pos + 1 < cap)
        buf[pos++] = *s++;
    buf[pos] = '\0';
    return pos;
}

static size_t fmt_ulong(char *buf, size_t cap, size_t pos, unsigned long v)
{
    char tmp[24];
    int n = 0;
    if (v == 0)
        tmp[n++] = '0';
    while (v > 0) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (n > 0 && pos + 1 < cap)
        buf[pos++] = tmp[--n];
    buf[pos] = '\0';
    return pos;
}

static void report_frame_stats(void)
{
    char line[128];
    size_t p = 0;
    p = fmt_append(line, sizeof(line), p, "frame ");
    p = fmt_ulong(line, sizeof(line), p, (unsigned long)fr.frame_count);
    p = fmt_append(line, sizeof(line), p, " t_ms=");
    p = fmt_ulong(line, sizeof(line), p, (unsigned long)(fr.total_time * 1000.0));
    p = fmt_append(line, sizeof(line), p, " ft_ms=");
    p = fmt_ulong(line, sizeof(line), p, (unsigned long)(fr.frame_time * 1000.0));
    p = fmt_append(line, sizeof(line), p, " faces ");
    p = fmt_ulong(line, sizeof(line), p, fr.faces_visited);
    p = fmt_append(line, sizeof(line), p, "/");
    p = fmt_ulong(line, sizeof(line), p, fr.faces_drawn);
    p = fmt_append(line, sizeof(line), p, " spans ");
    p = fmt_ulong(line, sizeof(line), p, fr.spans_drawn);
    p = fmt_append(line, sizeof(line), p, " munge ");
    fmt_ulong(line, sizeof(line), p, fr.texture_munges);
    PAL_Log(line);
}

/* "Before Blit": animated-frame ticker ANIM_TickFrames 0x415c70
 * (research/notes/names/renderer.csv). */
static void phase_before_blit(void) { }

/* Present / page flip: thunk_FUN_004a47a0 = VID_SwapBuffers 0x47e640
 * (renderer.csv). PAL seam is PAL_Video_Update (pal.h §2); no-op until
 * PAL_Video_Init, so headless runs are safe. */
static void phase_present(void) { PAL_Video_Update(); }

/* "AfterBlit": console/overlay draw tail — OVL_DrawList 0x44d030,
 * CON_Draw 0x42f320 (renderer.md §2, menu.csv). */
static void phase_after_blit(void) { }

/* --- public ------------------------------------------------------------ */

void Engine_Frame(void)
{
    double now = PAL_Time_Seconds();

    /* demo/time bookkeeping (renderer.md §2 line 1): frametime DAT_006bc684,
     * total time DAT_006bc64c. */
    fr.frame_time = (fr.frame_count == 0) ? 0.0 : (now - fr.last_time);
    fr.last_time  = now;
    fr.total_time = now;
    fr.frame_count++;

    phase_demo_cmds();
    phase_tic_pump();
    phase_input();
    phase_client_update();
    phase_server_update();
    Engine_UpdateSubsystems();
    phase_vid_service();
    phase_before_render();
    reset_frame_counters();
    phase_render();
    phase_net_end();
    report_frame_stats();
    phase_before_blit();
    phase_present();
    phase_after_blit();

    /* Parity trace hook (trace/trace.h): one META + one ENTITY per frame when
     * TNP_TRACE names a path; a cheap no-op otherwise. */
    if (Trace_Enabled())
        Trace_Frame((int)fr.frame_count - 1, (float)fr.total_time, (float)fr.frame_time);
}

double Engine_FrameTime(void) { return fr.frame_time; }
double Engine_TotalTime(void) { return fr.total_time; }
long   Engine_FrameCount(void) { return fr.frame_count; }
