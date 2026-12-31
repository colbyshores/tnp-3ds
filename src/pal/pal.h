/*
 * pal.h — Take No Prisoners (Vampire engine) Platform Abstraction Layer
 *
 * Phase 3 slice 1 (docs/PROJECT-SPEC.md §3.2 item 1). This header is the
 * complete platform surface the engine core is allowed to touch. The exit
 * criterion this design is judged against (PROJECT-SPEC §3.4): "No platform API
 * outside the PAL; the engine core compiles unmodified for a non-Windows
 * target."
 *
 * Scope discipline (§3.2.1): the original's real platform dependencies are
 * DirectDraw (framebuffer only), DirectSound (2-D only — 3-D audio is vestigial
 * and is NOT modelled), WinMM MIDI, MCI cdaudio, Winsock/DirectPlay, and AVI
 * playback for cutscenes. This header exposes exactly those seams and nothing
 * the engine does not actually need.
 *
 * Every declaration below cites (a) the original API it replaces and (b) the
 * Phase 2 subsystem note section that justifies it. Where a Phase 2 fact is
 * uncertain the comment says so and src/pal/README.md records the open question
 * rather than inventing behaviour.
 *
 * Licensing posture: GPL v2 derivative (PROJECT-SPEC §3.1.1). Naming of the
 * seams that mirror Raven's own engine (Sys_*, VID_*, S_*, CDAudio_*, NET_*) is
 * GPL-derived from research/sources/hexen2/H2W (Raven's 1997 Quake engine,
 * GPL v2); the file:line provenance is recorded in src/pal/README.md. The
 * decompiled tnp.exe bodies remain specification only (PROJECT-SPEC §3.1.1) —
 * nothing here is copied from the binary.
 *
 * Portable C11. No platform headers leak through this file.
 *
 * Provenance: GPL-derived names and roles (hexen2, see src/pal/README.md); the behaviour is
 * spec-derived from the notes cited per section.
 */
#ifndef TNP_PAL_H
#define TNP_PAL_H

#include <stddef.h>
#include <stdint.h>

/* ------------------------------------------------------------------------
 * Memory — the raw heap the engine's zone allocator is built on.
 *
 * The original's zone allocator gets backing memory from the OS
 * (MM_CreateMainZone 0x43fdc0). Under the PAL-only rule the engine core may
 * not call malloc/VirtualAlloc directly, so it asks the PAL for raw storage
 * here. Allocations are zero-filled. PAL_Mem_Free(NULL) is a no-op.
 * ---------------------------------------------------------------------- */
void *PAL_Mem_Alloc(size_t bytes);
void *PAL_Mem_Realloc(void *p, size_t bytes);
void  PAL_Mem_Free(void *p);

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Common result / handle types                                        */
/* ------------------------------------------------------------------ */

/*
 * Uniform result code. The original had no unified code: DirectSound returned
 * HRESULTs (DSERR_BUFFERLOST etc., audio-subsystem.md §5), WinMM returned
 * MMRESULTs (audio-subsystem.md §9), MCI returned MCI errors (audio §10), and
 * the resource layer used fatal/non-fatal conventions (resource-layer.md §7).
 * The PAL collapses those into one enum so the engine core has no per-API
 * error vocabulary.
 */
typedef enum pal_result {
    PAL_OK = 0,
    PAL_ERROR = -1,          /* generic failure                          */
    PAL_NOTAVAILABLE = -2,   /* subsystem absent on this platform (e.g. CD) */
    PAL_NOTREADY = -3,       /* subsystem present but not initialised    */
    PAL_BUFFERLOST = -4,     /* DirectSound DSERR_BUFFERLOST analogue (audio §5) */
    PAL_NOTFOUND = -5,       /* file / resource absent                   */
    PAL_TRUNCATED = -6       /* short read/write (resource-layer.md §7)  */
} pal_result;

/* Opaque file handle. The original mixed raw file descriptors (_open, DISK_Open
 * resource-layer.md §1.1) with stdio FILE* (DISK_AllocLoad §4.6); the PAL hides
 * both behind one handle so the engine core never names either. */
typedef int pal_file;
#define PAL_FILE_NONE ((pal_file)-1)

/* Directory-scan handle (replaces _findfirst/_findnext used by the loose
 * directory mount scan, resource-layer.md §4.1 step 3). */
typedef int pal_find;
#define PAL_FIND_NONE ((pal_find)-1)

/* ------------------------------------------------------------------ */
/* 0. Lifecycle and system services                                    */
/* ------------------------------------------------------------------ */

/*
 * PAL_Init / PAL_Shutdown — process-wide bring-up/teardown of the platform
 * layer (SDL_Init on the desktop backend). Replaces the scattered Win32
 * entry-point init the original did in WinMain (renderer.md §2 frame loop is
 * driven from WinMain FUN_0047f7a0). Must be called before any other PAL call.
 */
pal_result PAL_Init(void);
void       PAL_Shutdown(void);

/*
 * PAL_QuitRequested — 1 once the platform has asked the program to end (window closed,
 * console HOME menu). It stays set; the engine leaves its loop and shuts down in order.
 */
int PAL_QuitRequested(void);

/*
 * PAL_FatalError — the platform half of Sys_Error (resource-layer.md §1.4:
 * vsnprintf, flush, MessageBoxA("Fatal Error...Shutting down"), exit(1)). The
 * engine formats the message; the PAL shows the platform dialog and aborts.
 * Never returns.
 */
void PAL_FatalError(const char *msg);

/*
 * PAL_Log — the platform half of Sys_Log (resource-layer.md §1.4: routes to
 * WriteConsoleA / OutputDebugStringA / a log file per DAT_0068ece0). Non-fatal
 * reporting. The engine owns formatting and the sink-selection cvar; the PAL
 * provides the platform write.
 */
void PAL_Log(const char *msg);

/* ------------------------------------------------------------------ */
/* 1. Timing and deterministic RNG                                     */
/* ------------------------------------------------------------------ */

/*
 * PAL_Time_Seconds — monotonic seconds since init. Replaces Sys_DoubleTime
 * (hexen2 sys.h:38) and the engine's global clock DAT_006bc64c (renderer.md §2
 * "total time", animation.md §1 "global clock in seconds"). The frame loop and
 * the animation deadline model both read this.
 */
double PAL_Time_Seconds(void);

/* PAL_Time_Milliseconds — integer millisecond clock, for pacing/console. */
int PAL_Time_Milliseconds(void);

/*
 * PAL_Time_Sleep — yield the CPU for the given milliseconds. Replaces the
 * host sleep the original did around the timed main loop (renderer.md §2). Used
 * to hold a frame rate without busy-spinning.
 */
void PAL_Time_Sleep(unsigned int milliseconds);

/*
 * PAL_Rand / PAL_Srand — deterministic PRNG replacing the MSVC CRT rand() the
 * original linked (renderer.md §13.8 "MSVC LCG FUN_004aed40", animation.md §6.2
 * jitter). The original depends on the exact MSVC sequence (seed*0x343fd +
 * 0x269ec3, return (seed>>16)&0x7fff) for view jitter, light flicker, surface
 * colour jitter and animation desynchronisation. glibc rand() differs, so the
 * engine core must NOT call libc rand(); it calls PAL_Rand() to stay
 * bit-identical across platforms. Returns 0..32767 like MSVC rand().
 */
int  PAL_Rand(void);
void PAL_Srand(unsigned int seed);

/* ------------------------------------------------------------------ */
/* 2. Framebuffer (DirectDraw: framebuffer only)                       */
/* ------------------------------------------------------------------ */

/*
 * A display mode. The original enumerated 320/640/800 x 200/400/480/600
 * (PROJECT-SPEC §4.1 resolution row) via VID_EnumModes @ 0x443fc0 (renderer.md
 * §4). Colour is 8-bit indexed throughout (PROJECT-SPEC §4.1 colour model).
 */
typedef struct pal_mode {
    int width;
    int height;
    int bpp;                 /* always 8 for the original's indexed model */
} pal_mode;

/*
 * PAL_Video_Init — create the window + primary surface. Replaces DirectDraw
 * Create + SetCooperativeLevel + primary surface acquisition (renderer.md §4).
 * The engine is a software rasteriser that writes palette indices straight into
 * the surface, so the PAL exposes the surface pointer rather than a draw API.
 */
pal_result PAL_Video_Init(int width, int height, int fullscreen);
void       PAL_Video_Shutdown(void);

/*
 * PAL_Video_Show — make the window visible/hidden. Init creates it hidden so
 * automated runs never pop a window; the engine calls Show(1) for --window.
 * A headless/offscreen video state (no window) is a no-op.
 */
void       PAL_Video_Show(int visible);

/*
 * PAL_Video_ListModes — fill `out` (capacity `max`) with available modes and
 * return the count. Replaces VID_EnumModes @ 0x443fc0 (renderer.md §4), which
 * filtered the mode list and emitted "VID_SETMODE %d".
 */
int PAL_Video_ListModes(pal_mode *out, int max);

/*
 * PAL_Video_SetMode — switch to mode index `modeIndex` (from ListModes).
 * Replaces VID_SetMode @ 0x47e660 (renderer.md §4), which on success reported
 * back stride and height so the engine could rebuild its row-offset table
 * (DAT_006bc5f8 / DAT_006bc600). The engine rebuilds its own row-pointer and
 * letterbox tables; the PAL only changes the surface and reports geometry.
 */
pal_result PAL_Video_SetMode(int modeIndex);

/*
 * PAL_Video_GetFramebuffer — hand the engine the raw surface pointer, byte
 * stride and row count so the software rasteriser can write indexed pixels
 * directly (renderer.md §4: the render target is a letterboxed sub-rectangle
 * the engine centres itself). `pixels` is 8-bit indexed. The engine owns the
 * Z-buffer (DAT_006b8448) and the 64x256 colormap table — see README
 * "deliberately not abstracted".
 */
pal_result PAL_Video_GetFramebuffer(uint8_t **pixels, int *stride, int *height);

/*
 * PAL_Video_SetPalette — upload the shared 256-entry palette (VAMPIRE.PAL).
 * Replaces DirectDraw IDirectDrawPalette SetEntries. `rgb` is 768 bytes of
 * R,G,B triples. The colormap (light translation) is a separate engine table
 * and is NOT the palette (renderer.md §8, PROJECT-SPEC §4.1).
 */
pal_result PAL_Video_SetPalette(const uint8_t *rgb /* 256*3 */);

/*
 * PAL_Video_Update — present the framebuffer (page flip / blit). Replaces the
 * present thunk thunk_FUN_004a47a0 -> FUN_00403d80 (renderer.md §4 "Page
 * flipping"). The original's D3D back-buffer index path is replaced wholesale
 * (renderer.md §13.2); the software path is a plain flip/blit.
 */
void PAL_Video_Update(void);

/*
 * PAL_Video_SecondScreen — 1 and the size when the machine has a second display the game
 * can use (Nintendo 3DS: 320x240), else 0. The original had one screen; with two, the
 * PDD lives on the second and never covers the game.
 */
int PAL_Video_SecondScreen(int *width, int *height);

/* PAL_Video_PresentSecond — show rows from..to-1 of a w*h INDEX8 picture there, in the current palette, with the
 * next picture of the first screen. The size must be the one reported above; src must stay as it is until
 * PAL_Video_SecondWait. PAL_NOTAVAILABLE without a second display. */
pal_result PAL_Video_PresentSecond(const uint8_t *src, int w, int h, int from, int to);
void PAL_Video_SecondWait(void);          /* until src may be written to again */

/*
 * PAL_Video_ReadPixels — read back the current indexed framebuffer for the
 * screenshot path (M_ScreenShot @ 0x43e280, renderer.md §4: the only place the
 * framebuffer is read back in full). `dst` receives `height` rows of `stride`
 * bytes. Returns PAL_OK or PAL_ERROR.
 */
pal_result PAL_Video_ReadPixels(uint8_t *dst, int dstStride);

/*
 * PAL_Present_SetBlitGate / PAL_Present_GetBlitGate — the presentation
 * flip/blit gate (the retail DAT_0051b830 analogue).
 *
 * Retail evidence. The Video-menu "Blit Overlays" sink (force_on DAT_0069920c,
 * force_off DAT_006991cc) resolves to DAT_0051b830 through the pinned rule
 *   force_off <= 0.5 ? (force_on > 0.5) : auto_detect(DAT_00692724)
 * (FUN_004a4310 :134383-134388, FUN_004a4680 :134560). DAT_0051b830 is then
 * read ONLY on the presentation side: FUN_00403d30 (device lock, :2485) locks
 * the surface only when it is nonzero; FUN_00403d80 (the flip, :2502) calls the
 * renderer present vtable slot only when it is nonzero; FUN_00403da0 (:2522/
 * :2528) branches flip-vs-unlock on it and passes `(DAT_0051b830 != 0)` to the
 * renderer object DAT_00524620. FUN_004a4680 (:134571) also reads it on the
 * presentation side. The present thunk thunk_FUN_004a47a0
 * (VID_SwapBuffers 0x47e640, :109777-109783) copies it to the "next target"
 * index DAT_0051b834 before the flip. The frame/overlay function FUN_00486670
 * does NOT read it. So DAT_0051b830 selects a PRESENTATION path — flip the
 * DirectDraw/D3D overlay surface (1) vs a plain blit (0); the polarity is a
 * G-confidence inference from the lock/present branches, not a named mode
 * constant. It is NOT the in-frame
 * player overlay. Confidence G (renderer.md §4).
 *
 * Value semantics (pinned). 1 = flip path (retail locks the surface, flips via
 * the renderer vtable, unlocks); 0 = plain blit path. Retail reads it as
 * `!= 0`, so the setter normalizes any nonzero to 1. Retail init sets it to 1
 * (FUN_004a4200 :134282, and the software fallback of FUN_004a4310 :134371);
 * only the accelerated branch derives it from the menu/auto state. The PAL
 * default is therefore 1, matching retail init.
 *
 * SDL backend behaviour. SDL's window-surface present (SDL_BlitSurface +
 * SDL_UpdateWindowSurface in PAL_Video_Update) is ALWAYS a blit — there is no
 * page-flip to select — so both gate values present identically. The gate is
 * stored for a flip-capable backend and read by PAL_Video_Update to keep the
 * seam traced; it is a documented no-op on SDL, NOT an invented visual. The
 * render lane owns the decision (Ren_BlitOverlaysEnabled); the coordinator
 * pushes it here from the present step (engine_frame phase_present).
 */
void PAL_Present_SetBlitGate(int gate);
int  PAL_Present_GetBlitGate(void);

/*
 * PAL_Video_SupportsOverlayBlits — the video layer's answer to "does this mode
 * support overlay blits", the retail DAT_00692724 auto-detect value the Blit
 * Overlays AUTO branch defers to (video_sink.h / render.h).
 *
 * Retail evidence. DAT_00692724 is written by the video-mode init FUN_004a4310:
 *   - software branch (Direct3D device creation failed, :134372) and the
 *     software init FUN_004a4200 (:134283): DAT_00692724 = 1.
 *   - accelerated branch (:134378-134382): defaults 1, then FUN_00403f30 queries
 *     the D3D device caps and clears it to 0 only when the caps byte has BOTH
 *     bit3 (0x08) and bit7 (0x80) set.
 * The AUTO rule (FUN_004a4310 :134388, FUN_004a4680 :134566) then reads it as
 * DAT_0051b830 = DAT_00692724.
 *
 * Port value (pinned for this backend). The SDL desktop backend is the software
 * path — there is no Direct3D device and no overlay surface, so the device-caps
 * query (FUN_00403f30) has no SDL equivalent and the software-mode value 1
 * applies. This is the pinned software value, not a guess; the hardware caps
 * branch is the unpinned path and is not reachable here. The coordinator feeds
 * this to Ren_Present_PushBlitGate(decision, auto_detect) at the Blit Overlays
 * decision site (engine_frame phase_input).
 */
int PAL_Video_SupportsOverlayBlits(void);

/*
 * PAL_Video_PresentSubRect — the pinned Screen Size letterbox present.
 *
 * The engine rasterises the world at the centred sub-rect size (render_w x
 * render_h, FUN_00486670 :116321-116330) into `src` (packed srcW x srcH, one
 * byte per index) and this places it 1:1 into the framebuffer at (x,y), clearing
 * the surrounding border to `bg`. There is NO resampling: the source is copied
 * pixel-for-pixel, exactly as the retail /2 centring implies (the sub-rect is a
 * 1:1 window of the surface). At scale 1.0 the caller passes the full surface
 * (x==y==0, srcW==stride, srcH==height), which clears then fully overwrites the
 * surface — byte-identical to a plain full present.
 *
 * The centring offset (x,y) is the caller's (the render lane's
 * Ren_ScreenSubRect computes it from the surface stride/height); PAL only does
 * the clear + 1:1 blit. Out-of-range sources are clamped to the framebuffer.
 * Returns PAL_NOTREADY before PAL_Video_Init or with a NULL src, else PAL_OK.
 */
pal_result PAL_Video_PresentSubRect(const uint8_t *src, int srcW, int srcH,
                                    int x, int y, uint8_t bg);

/*
 * PAL_FpuBeginRender / PAL_FpuEndRender — the x87 control-word bracket the
 * software rasteriser depends on. Replaces VID_BeginFrame @ 0x47e360 (set
 * 24-bit precision + round-chop) and VID_EndFrame @ 0x47e380 (restore
 * 64-bit/nearest) (renderer.md §3, §13.1). Scope is exactly the BSP->entity->
 * sprite->translucent->overlay span, not the whole pass (renderer.md §0.4).
 *
 * Target control words (16-bit x87 fields: PC bits 8-9 mask 0x0300, RC bits
 * 10-11 mask 0x0C00). From the renderer's entry word 0x037F (64-bit/nearest):
 *   Begin -> 0x0C7F  (PC=00 24-bit, RC=11 chop)
 *   End   -> 0x037F  (PC=11 64-bit, RC=00 nearest)
 * Raw 0x27F is 53-bit (PC=10), NOT 64-bit; the 64-bit word is 0x37F.
 *
 * This is the single largest port risk in the renderer (renderer.md §13.1). On
 * an x86 backend the desktop implementation sets the control word; on a
 * non-x86 target (SSE/NEON have no 24-bit precision mode) it is a documented
 * no-op and the rasteriser's float->int error budget must be re-derived in
 * integer arithmetic instead. The engine calls these around the span; the PAL
 * decides whether the effect is real. See README.
 */
void PAL_FpuBeginRender(void);
void PAL_FpuEndRender(void);

/* ------------------------------------------------------------------ */
/* 3. PCM audio (DirectSound, 2-D only)                                */
/* ------------------------------------------------------------------ */

/*
 * The PAL PCM layer is the DirectSound seam (the DS_* layer, audio-subsystem.md
 * §5), NOT the mixer policy. The mixer (SND_* §3/§4/§6: priority preemption,
 * per-(actor,sound) dedup, per-emitter concurrency cap, Manhattan attenuation,
 * 10 Hz refresh) is engine policy that reads CLACTORS/cvars and drives these
 * primitives. The PAL provides the mechanism DirectSound gave the original:
 * a fixed set of voice slots, per-instance volume in DirectSound centibels,
 * per-instance pan, multiple playback instances over one clip (the
 * DuplicateSoundBuffer idiom, audio §5), and a free-instance query.
 *
 * Format is fixed 8-bit unsigned mono at the rate passed to PAL_Audio_Init
 * (the original hardcodes 11025 Hz, audio §5 / §12.7). The engine scans the
 * WAV `data` chunk itself (DS_LoadSound was the engine's only WAV parser,
 * audio §5) and hands the PAL already-extracted PCM.
 */

/*
 * PAL_Audio_Init — open the output device and allocate the voice pool.
 * Replaces DirectSoundCreate + SetCooperativeLevel + primary buffer
 * (DS_Init @ 0x4a5700, audio §5). `rate` is the mix rate (11025 for the
 * original); `maxVoices` is the voice cap (the original had 31 usable voices,
 * channel 0 reserved, audio §2/§12.2 — the cap is engine policy, the PAL just
 * honours whatever number it is given).
 */
pal_result PAL_Audio_Init(int rate, int maxVoices);
void       PAL_Audio_Shutdown(void);
/* How many effects this machine can play at once; the original had 31. The engine has to know, so that its rule which one
 * gives way decides, not chance. */
int        PAL_Audio_Voices(void);

/*
 * PAL_Audio_LoadSound — register a PCM clip in slot `slot` with `instances`
 * playback cursors. Replaces DS_LoadSound @ 0x4a67a0 (audio §5), which created
 * a static secondary buffer and `instanceCount` DuplicateSoundBuffer copies.
 * `pcm` is 8-bit unsigned mono at the init rate. `instances` must be <= 10 to
 * match the original's instances[10] array; the original logged but then
 * overran past 10 (audio §5 latent overrun) — the PAL rejects >10 with
 * PAL_ERROR instead of reproducing the overrun (documented deviation).
 */
pal_result PAL_Audio_LoadSound(int slot, const uint8_t *pcm, size_t len, int instances);

/* PAL_Audio_FreeSound — release a slot's buffers (DS_Shutdown's per-slot release). */
void PAL_Audio_FreeSound(int slot);

/*
 * PAL_Audio_Play — start a free instance of `slot`, rewinding it first. On
 * success writes the chosen instance index to `*outInstance` and returns
 * PAL_OK; if every instance is busy returns PAL_ERROR with *outInstance = -1.
 * Replaces DS_Play @ 0x4a5af0 (audio §5): GetStatus each instance, skip while
 * playing, SetCurrentPosition(0) then Play(loop). The original's third
 * parameter was dead (audio §3) and is not carried.
 */
pal_result PAL_Audio_Play(int slot, int *outInstance, int loop);

/* PAL_Audio_Stop — stop one instance (DS_StopInstance @ 0x4a5f00, audio §5). */
void PAL_Audio_Stop(int slot, int instance);

/*
 * PAL_Audio_SetVolume — set one instance's volume in DirectSound centibels
 * (0 = full scale, -10000 = silence). Replaces DS_SetVolume @ 0x4a7190, which
 * clamped at -10000 before SetVolume (audio §5). The engine computes the dB
 * value from the Manhattan attenuation law (audio §6) and passes it through.
 */
void PAL_Audio_SetVolume(int slot, int instance, int centibels);

/*
 * PAL_Audio_SetPan — set one instance's pan, -1000 (left) .. 1000 (right).
 * Replaces DS_SetPan @ 0x4a7350 (audio §5). The engine computes pan only beyond
 * 48 world units and passes 0 (centred) inside that radius (audio §6).
 */
void PAL_Audio_SetPan(int slot, int instance, int pan);

/*
 * PAL_Audio_IsPlaying — 1 if the instance's buffer is still playing, else 0.
 * Replaces DS_IsPlaying @ 0x4a78d0 (GetStatus + DSBSTATUS_PLAYING, audio §5).
 * This is the only path the mixer uses to reclaim finished non-looping voices
 * (audio §6 "Completion detection").
 */
int PAL_Audio_IsPlaying(int slot, int instance);

/*
 * PAL_Audio_SetMasterVolume — master output level, 0.0..1.0. Replaces
 * DS_SetPrimaryVolume @ 0x4a7040 (the snd_volume cvar callback, audio §5/§11).
 */
void PAL_Audio_SetMasterVolume(float scalar);

/* ------------------------------------------------------------------ */
/* 4. MIDI music (WinMM MIDI streaming)                                */
/* ------------------------------------------------------------------ */

/*
 * The original streamed .MDS files (a Microsoft mid2strm RIFF/MIDS container,
 * 384 PPQ) through WinMM midiStream* (MID_* layer, audio-subsystem.md §9). The
 * PAL seam takes the .MDS blob and drives a software/hardware MIDI synth. The
 * song-number -> filename table (TEXT\MUSIC.TXT) and the midi_active/midi_volume
 * cvars are engine-side (audio §9/§11).
 *
 * NOTE (uncertain): whether the .MDS RIFF/MIDS container is parsed here or
 * engine-side is a Phase 2 open item (PROJECT-SPEC "Status / Queued": the .MDS
 * repeating record is not a flat struct). This PAL takes the whole .MDS blob
 * and documents that the backend extracts the MIDI byte stream from the RIFF
 * `data` chunk (audio §9). See README open questions.
 */

/* PAL_MIDI_Init — open a MIDI stream device (MID_Init @ 0x4a7b30, audio §9). */
pal_result PAL_MIDI_Init(void);
void       PAL_MIDI_Shutdown(void);

/*
 * PAL_MIDI_Play — play a .MDS blob, replacing MID_PlayFile @ 0x4a98f0
 * (audio §9): parse container, build the block chain, set time division, queue
 * and restart. Looping is the backend's responsibility (the original re-queued
 * the chain on MOM_STREAMDONE, audio §9).
 */
pal_result PAL_MIDI_Play(const uint8_t *mds, size_t len);

/* PAL_MIDI_Stop — stop playback (MID_Stop @ 0x4a7e80, audio §9). */
void PAL_MIDI_Stop(void);

/* PAL_MIDI_Pause — pause/resume (midi_pause @ 0x4aa580, audio §9). */
void PAL_MIDI_Pause(int on);

/*
 * PAL_MIDI_SetVolume — music volume 0.0..1.0 (MID_SetChannelVolumes @ 0x4a8470,
 * the midi_volume cvar callback, audio §9). The original applied CC#7 to
 * channels 0..blockCount-1 (a bug: block count used as channel count, audio
 * §9/§12.11); the PAL applies volume to the whole stream instead — documented
 * deviation.
 */
void PAL_MIDI_SetVolume(float scalar);

/* PAL_MIDI_IsPlaying — 1 if music is playing (MID_Status fields, audio §9). */
int PAL_MIDI_IsPlaying(void);

/* ------------------------------------------------------------------ */
/* 5. CD audio (MCI cdaudio)                                           */
/* ------------------------------------------------------------------ */

/*
 * Red-Book CD music via WinMM MCI "cdaudio" + auxSetVolume (CD_* layer,
 * audio-subsystem.md §10). This is an alternative music path to MIDI; the two
 * are two realisations of one song-number concept (audio §0). Where there
 * are no tracks PAL_CD_Init returns PAL_NOTAVAILABLE and the engine falls through
 * to MIDI — matching the original's hard-drive-install behaviour (audio §10).
 *
 * The disc's tracks are played from files, NN being the number on the disc (track 1 is the data track):
 * TrackNN.ogg, as rips name them, on the desktop, TrackNN.dsp on the 3DS (tools/assets/cdmusic.sh).
 */

/* PAL_CD_SetSource — the directory that holds the track files; before PAL_CD_Init. The
 * original's source was the drive, so its interface has no place for this. */
void PAL_CD_SetSource(const char *dir);

/* PAL_CD_Init — open the cdaudio device (CD_Init @ 0x4a19a0, audio §10). */
pal_result PAL_CD_Init(void);
void       PAL_CD_Shutdown(void);

/* PAL_CD_TrackCount — number of the last track, 0 if none (MCI_STATUS MMS_NUMBER, audio §10). */
int PAL_CD_TrackCount(void);

/*
 * PAL_CD_Play — play one track (CD_Play @ 0x4a1ef0, audio §10). The original
 * fell back to track 1 if `track` exceeded the count; as that is data, the first track
 * there is plays here. It plays once. Returns PAL_NOTAVAILABLE without a disc.
 */
pal_result PAL_CD_Play(int track);

/* PAL_CD_Track — the track PAL_CD_Play took last, which is not always the one asked for. */
int PAL_CD_Track(void);

/* PAL_CD_Stop — stop the CD (CD_Stop @ 0x4a2af0, audio §10). */
void PAL_CD_Stop(void);

/* PAL_CD_Pause — pause/resume (cd_pause @ 0x4a3a90, audio §10). */
void PAL_CD_Pause(int on);

/* PAL_CD_Next — advance to the next track (cd_next @ 0x4a3490, audio §10). */
void PAL_CD_Next(void);

/* PAL_CD_SetVolume — CD volume 0.0..1.0 via auxSetVolume (CD_SetVolume @ 0x4a2e90, audio §10). */
void PAL_CD_SetVolume(float scalar);

/* PAL_CD_IsPlaying — 1 if a track is playing (MCI_STATUS MMS_MODE, audio §10). */
int PAL_CD_IsPlaying(void);

/* ------------------------------------------------------------------ */
/* 6. File I/O (asset access from a user-supplied copy)                */
/* ------------------------------------------------------------------ */

/*
 * Raw byte access to files the user supplies. The VPK container parse, the
 * sentinel-RLE and texel-run codecs, name normalisation (uppercase), the
 * DEFAULT.<ext> fallback and mount precedence are all engine asset-format logic
 * (resource-layer.md §4/§6), NOT platform — the PAL only gives byte access to a
 * file. No game content is ever bundled (PROJECT-SPEC §0.3).
 *
 * These mirror the DISK_* primitives (resource-layer.md §1.1) and hexen2's
 * Sys_File* (sys.h:10-17, GPL-derived).
 */

/*
 * PAL_FS_Open — open a file read-only, return its size in *outSize. Replaces
 * DISK_Open @ 0x433550 (_open + _fstat, resource-layer.md §1.1).
 */
pal_result PAL_FS_Open(const char *path, pal_file *out, size_t *outSize);

/*
 * Open-mode flags for PAL_FS_OpenMode. PAL_FS_READ is the read-only behaviour of
 * PAL_FS_Open; PAL_FS_WRITE opens for writing, creating the file if absent and
 * truncating it if present (O_WRONLY|O_CREAT|O_TRUNC, mode 0644) — the entry
 * point that makes PAL_FS_Write reachable (config/savegame writes,
 * PHASE2-FINDINGS §4).
 */
#define PAL_FS_READ  0
#define PAL_FS_WRITE 1

/*
 * PAL_FS_OpenMode — open `path` with an explicit read/write mode. In read mode
 * this is identical to PAL_FS_Open (size reported in *outSize). In write mode
 * the file is created/truncated and *outSize is 0; bytes are written with
 * PAL_FS_Write. This is the writable counterpart the original's raw fopen("w")
 * config/save writes needed; PAL_FS_Open is kept read-only for clarity.
 */
pal_result PAL_FS_OpenMode(const char *path, pal_file *out, size_t *outSize, int mode);

/* PAL_FS_Close — close a handle (DISK_Close @ 0x4335f0). */
void PAL_FS_Close(pal_file f);

/* PAL_FS_Flush — PAL_OK when everything written to `f` so far is on the disk. A write may
 * have gone to a buffer only, so ask before the file replaces another one (PAL_FS_Rename). */
pal_result PAL_FS_Flush(pal_file f);

/* PAL_FS_Seek — absolute seek from start (DISK_Seek @ 0x433600, SEEK_SET). */
pal_result PAL_FS_Seek(pal_file f, long offset);

/* PAL_FS_Read — read up to `count` bytes, return bytes read (DISK_Read @ 0x433620). */
size_t PAL_FS_Read(pal_file f, void *dst, size_t count);

/*
 * PAL_FS_Write — write bytes, return bytes written. Reachable via a handle from
 * PAL_FS_OpenMode(..., PAL_FS_WRITE). The original wrote configs and savegames
 * as literal-path disk files (PHASE2-FINDINGS §4 "Console config": userdef.cfg
 * is raw fopen; savegames are fread/fwrite'd).
 */
size_t PAL_FS_Write(pal_file f, const void *src, size_t count);

/*
 * PAL_FS_LoadFile — read a whole file into a PAL-allocated buffer. Replaces
 * DISK_AllocLoad @ 0x433720 with flag==0 (raw filesystem path, bypasses VPK,
 * resource-layer.md §4.6). On a short read returns PAL_TRUNCATED and frees.
 * Caller releases with PAL_FS_FreeFile.
 */
pal_result PAL_FS_LoadFile(const char *path, void **out, size_t *outSize);

/* PAL_FS_FreeFile — free a buffer from PAL_FS_LoadFile. */
void PAL_FS_FreeFile(void *p);

/*
 * PAL_FS_Rename — give a closed file a new name, replacing any file of that name. After
 * a crash or power loss `to` is either the old file or the complete new one, so a
 * saved game is written under a temporary name first. Both paths are on one volume.
 */
pal_result PAL_FS_Rename(const char *from, const char *to);

/* PAL_FS_MakeDir — make a folder in one that is there. PAL_OK also when it exists already. */
pal_result PAL_FS_MakeDir(const char *path);

/* PAL_FS_Remove — delete a file, for what a failed write left behind. */
pal_result PAL_FS_Remove(const char *path);

/* PAL_FS_Exists — 1 if the path exists (the _findfirst existence test, resource §4.1). */
int PAL_FS_Exists(const char *path);

/*
 * PAL_FS_FindFirst / FindNext / FindClose — directory enumeration for the
 * loose-directory mount scan (RES_MountDirectory's _findfirst/_findnext,
 * resource-layer.md §4.1 step 3). `pattern` may end in a wildcard; on the first
 * match the name is copied to `outName` and a handle returned (PAL_FIND_NONE on
 * no match). FindNext returns 1 while more entries exist, else 0.
 */
pal_find PAL_FS_FindFirst(const char *pattern, char *outName, size_t cap);
int      PAL_FS_FindNext(pal_find h, char *outName, size_t cap);
void     PAL_FS_FindClose(pal_find h);

/* ------------------------------------------------------------------ */
/* 7. Input (keyboard / mouse / gamepad)                               */
/* ------------------------------------------------------------------ */

/*
 * Portable key codes the PAL delivers. The engine keeps its own Quake-derived
 * key enum (ASCII for printable keys, K_* >= 0x70 for specials — the console/
 * chat key grab is documented in menu-ui.md) and maps these to it. The split
 * between a key-code event (down/up) and a text event (a typed character)
 * mirrors Quake's Key_Event / Key_Text and hexen2 in_win.c (GPL-derived).
 */
typedef enum pal_key {
    PAL_KEY_NONE = 0,
    PAL_KEY_ESCAPE, PAL_KEY_ENTER, PAL_KEY_SPACE, PAL_KEY_TAB, PAL_KEY_BACKSPACE,
    PAL_KEY_INSERT, PAL_KEY_DELETE, PAL_KEY_HOME, PAL_KEY_END,
    PAL_KEY_PAGEUP, PAL_KEY_PAGEDOWN,
    PAL_KEY_UP, PAL_KEY_DOWN, PAL_KEY_LEFT, PAL_KEY_RIGHT,
    PAL_KEY_F1, PAL_KEY_F2, PAL_KEY_F3, PAL_KEY_F4, PAL_KEY_F5, PAL_KEY_F6,
    PAL_KEY_F7, PAL_KEY_F8, PAL_KEY_F9, PAL_KEY_F10, PAL_KEY_F11, PAL_KEY_F12,
    PAL_KEY_LSHIFT, PAL_KEY_RSHIFT, PAL_KEY_LCTRL, PAL_KEY_RCTRL,
    PAL_KEY_LALT, PAL_KEY_RALT,
    PAL_KEY_MOUSE1, PAL_KEY_MOUSE2, PAL_KEY_MOUSE3,
    PAL_KEY_A, PAL_KEY_B, PAL_KEY_C, PAL_KEY_D, PAL_KEY_E, PAL_KEY_F, PAL_KEY_G,
    PAL_KEY_H, PAL_KEY_I, PAL_KEY_J, PAL_KEY_K, PAL_KEY_L, PAL_KEY_M, PAL_KEY_N,
    PAL_KEY_O, PAL_KEY_P, PAL_KEY_Q, PAL_KEY_R, PAL_KEY_S, PAL_KEY_T, PAL_KEY_U,
    PAL_KEY_V, PAL_KEY_W, PAL_KEY_X, PAL_KEY_Y, PAL_KEY_Z,
    PAL_KEY_0, PAL_KEY_1, PAL_KEY_2, PAL_KEY_3, PAL_KEY_4, PAL_KEY_5,
    PAL_KEY_6, PAL_KEY_7, PAL_KEY_8, PAL_KEY_9,
    PAL_KEY_MINUS, PAL_KEY_EQUALS, PAL_KEY_LBRACKET, PAL_KEY_RBRACKET,
    PAL_KEY_SEMICOLON, PAL_KEY_APOSTROPHE, PAL_KEY_BACKQUOTE, PAL_KEY_COMMA,
    PAL_KEY_PERIOD, PAL_KEY_SLASH, PAL_KEY_BACKSLASH,
    PAL_KEY_MAX
} pal_key;

/* Callbacks the engine registers. All are called from PAL_Input_Pump. */
typedef void (*pal_key_fn)(pal_key key, int down);
typedef void (*pal_char_fn)(int codepoint);                 /* console/chat text */
typedef void (*pal_mouse_fn)(int dx, int dy, int buttons);  /* relative motion   */

/*
 * PAL_Input_Init — open keyboard/mouse/gamepad. Replaces DirectInput + the
 * Win32 message pump (PROJECT-SPEC §4.1 input row; hexen2 in_win.c IN_Init,
 * GPL-derived).
 */
pal_result PAL_Input_Init(void);
void       PAL_Input_Shutdown(void);

/* Register the engine's handlers (any may be NULL). */
void PAL_Input_SetKeyHandler(pal_key_fn fn);
void PAL_Input_SetCharHandler(pal_char_fn fn);
void PAL_Input_SetMouseHandler(pal_mouse_fn fn);

/*
 * PAL_Input_Pump — drain platform input events and dispatch to the registered
 * handlers. Called once per frame from the input phase of the frame loop
 * (renderer.md §2 "Input" marker).
 */
void PAL_Input_Pump(void);

/*
 * PAL_Input_SetGrab — capture the mouse (relative mode) when on, release when
 * off. Replaces the in_grab / VID_HandlePause mouse capture (hexen2 vid.h
 * VID_HandlePause; menu-ui.md console/chat key grab releases the grab).
 */
void PAL_Input_SetGrab(int on);

/*
 * PAL_Input_Keyboard — let the player write a line with the machine's own keyboard, on a machine that has one of its own to
 * show (the 3DS). It has the screens until it is done: nothing else goes on. `text` holds what is there already and gets
 * what was written, up to cap - 1 letters; `digits`: only numbers and dots. 1 = written, 0 = given up, -1 = there is no
 * such keyboard: the characters come to the handler of PAL_Input_SetCharHandler. Not while a picture is being made.
 */
int PAL_Input_Keyboard(const char *hint, char *text, size_t cap, int digits);

/*
 * The same beside a game that goes on: a network game cannot wait until somebody has written something. Open comes back at once:
 * 1 = the keyboard is coming up, 0 = not now, -1 = there is no such keyboard. `most`: letters it takes. From then on until
 * Done has said something else than 0, PAL_Video_Away is 1 and there are no buttons and no touch: the simulation, the network,
 * the sound and files go on, but nothing may be drawn, nor given to PAL_Gpu_*. PAL_Video_Update may be called and only keeps
 * the pace. Done, once a frame, between two pictures: 1 = `text` has what was written (UTF-8), -1 = given up, 0 = still
 * writing, or nothing was open. Whoever leaves the program meanwhile waits for the player to close the keyboard.
 */
int PAL_Input_KeyboardOpen(const char *hint, size_t most);
int PAL_Input_KeyboardDone(char *text, size_t cap);
int PAL_Video_Away(void);

/*
 * PAL_Input_SetText — somebody writes a line while the game goes on, with the mouse held as it is: characters are wanted (1),
 * or no more (0). Only in between, and while the mouse is free, do they come to PAL_Input_SetCharHandler's handler for sure.
 */
void PAL_Input_SetText(int on);

/* PAL_Input_Touch — 1 while the second screen is touched, with the position in its
 * pixels; 0 otherwise and on machines without one. */
int PAL_Input_Touch(int *x, int *y);

/*
 * PAL_Input_Gamepad — poll a gamepad. `axes` receives up to 6 floats (lx, ly,
 * rx, ry, triggerL, triggerR) in [-1,1] (triggers [0,1]); `*buttons` is a bitmask
 * of the standard face/shoulder buttons. Returns 1 if the pad is connected, 0 if not, and
 * 2 on a machine whose own buttons and stick already arrive as keys: the axes are then for
 * steering menus only, `*buttons` is 0, and there is nothing to switch on. The original had
 * no gamepad (keyboard+mouse only, PROJECT-SPEC §4.1);
 * this slot exists so the port can satisfy the gamepad requirement without the
 * engine core changing.
 */
int PAL_Input_Gamepad(int index, float axes[6], unsigned int *buttons);

/* ------------------------------------------------------------------ */
/* 8. Network transport (Winsock / DirectPlay seam)                    */
/* ------------------------------------------------------------------ */

/*
 * The transport abstraction is an 18-slot vtable with three interchangeable
 * drivers in the original (DirectPlay, VCR/demo, loopback) — netcode.md §4.
 * This is the port seam: a new platform implements the same 18 slots and nothing
 * above it changes (netcode.md §9 "Clean seams"). The Huffman coder, the
 * reliable layer, the entity delta and the message taxonomy are all engine-side
 * (netcode §3/§5/§6/§7) and are NOT here.
 *
 * The slot order and semantics are copied from netcode.md §4 verbatim so a
 * faithful port can drop in a driver. `player` ids are the engine's 0..32
 * (33-slot player table, netcode §5).
 */
typedef struct pal_transport {
    const char *name;

    /* slot 0  (+0x00) Init: tear down previous session, lazy setup. */
    int   (*Init)(void);
    /* slot 1  (+0x04) Close: destroy the session/endpoint. */
    void  (*Close)(void);
    /* slot 2  (+0x08) Send(from,to,data,len,reliable) -> bool. */
    int   (*Send)(int from, int to, const uint8_t *data, int len, int reliable);
    /* slot 3  (+0x0c) Receive(&from,&data,&len) -> 0 empty, 1 message, 2 system msg consumed. */
    int   (*Receive)(int *from, const uint8_t **data, int *len);
    /* slot 4  (+0x10) CanSend(). */
    int   (*CanSend)(void);
    /* slot 5  (+0x14) IsConnected(). */
    int   (*IsConnected)(void);
    /* slot 6  (+0x18) GetMaxMessageSize(): DP clamps [256,1024]; VCR 2048. */
    int   (*GetMaxMessageSize)(void);
    /* slot 7  (+0x1c) GetTimeoutMs(): DP clamp(cvar,10,5000)+50; VCR 1000. */
    int   (*GetTimeoutMs)(void);
    /* slot 8  (+0x20) GetProtocolCount(). */
    int   (*GetProtocolCount)(void);
    /* slot 9  (+0x24) OpenProtocol(index) -> bool. */
    int   (*OpenProtocol)(int index);
    /* slot 10 (+0x28) CloseProtocol(). */
    void  (*CloseProtocol)(void);
    /* slot 11 (+0x2c) GetSessionName() -> const char*. */
    const char *(*GetSessionName)(void);
    /* slot 12 (+0x30) CreateSession() (host). */
    int   (*CreateSession)(void);
    /* slot 13 (+0x34) JoinSession(name) -> bool. */
    int   (*JoinSession)(const char *name);
    /* slot 14 (+0x38) LeaveSession(). */
    void  (*LeaveSession)(void);
    /* slot 15 (+0x3c) AddPlayer(event,isServer). */
    void  (*AddPlayer)(void *event, int isServer);
    /* slot 16 (+0x40) FlushOutgoing(). */
    void  (*FlushOutgoing)(void);
    /* slot 17 (+0x44) ResetPlayers(). */
    void  (*ResetPlayers)(void);
} pal_transport_t;

/*
 * PAL_Net_Init — bring up the network stack (Winsock WSAStartup analogue).
 * `port` is the UDP port for the desktop transport (netcode.md §4: the original
 * used DirectPlay service providers, of which IPX/TCP were just enumerated
 * entries; there is no separate IPX path to port, netcode §4.2).
 */
pal_result PAL_Net_Init(int port);
void       PAL_Net_Shutdown(void);

/*
 * PAL_Net_Transport — return the active transport vtable (the desktop backend
 * returns a BSD-socket UDP driver). The engine drives everything through these
 * 18 slots; the reliable layer above reserves 10 bytes and the wire payload is
 * capped at GetMaxMessageSize() (netcode §5, §9.2: usable game payload <= 1014
 * bytes).
 */
const pal_transport_t *PAL_Net_Transport(void);

/* ------------------------------------------------------------------ */
/* 8b. Raw UDP datagram seam (BSD sockets, POSIX/Linux desktop backend) */
/* ------------------------------------------------------------------ */

/*
 * A minimal, caller-owned UDP datagram primitive that sits BELOW the 18-slot
 * transport vtable. The vtable drivers (netcode.md §4) are built on top of these
 * calls; the engine core never names a socket, an address, or <sys/socket.h> —
 * it only ever sees pal_udp_socket / pal_udp_addr and these entry points, so the
 * PAL-only rule (PROJECT-SPEC §3.4) holds for a real socket transport too.
 *
 * This is a DISCLOSED PORT SEAM. The original reached the wire through
 * DirectPlay service providers (netcode.md §4.2: "there is no separate IPX code
 * path to port; a 3DS transport is one new vtable"); DirectPlay is unavailable
 * on the Linux target, so a plain BSD-socket UDP driver replaces it. These
 * primitives are the platform half of that driver and nothing more: no session
 * model, no player table, no reliability — those live above the seam.
 *
 * Contract (all POSIX/Linux):
 *   - caller-owned storage: the caller declares pal_udp_socket / pal_udp_addr
 *     (stack or its own heap). The PAL keeps NO global socket, so several
 *     independent endpoints can live in one process (the two-endpoint test).
 *   - non-blocking: Open sets O_NONBLOCK; Recv reports "nothing ready" as 0
 *     rather than blocking, so a single-threaded frame loop never stalls.
 *   - max datagram PAL_UDP_MAX_DATAGRAM (1024) bytes, matching the DirectPlay
 *     max-message clamp (netcode.md §4 slot 6, §9.2). Send rejects anything
 *     larger instead of fragmenting (the current code does not fragment).
 *   - no platform header leaks: pal_udp_addr is opaque fixed storage sized and
 *     aligned for the backend's sockaddr_in; pal.h includes no platform header.
 */

#define PAL_UDP_MAX_DATAGRAM 1024

/* Opaque IPv4 peer address. Fixed size + 8-byte alignment so a caller can own
 * one without <netinet/in.h>; the desktop backend reinterprets `storage` as a
 * sockaddr_in (16 bytes on POSIX). */
typedef struct pal_udp_addr {
    uint64_t storage[2];
} pal_udp_addr;

/* Caller-owned socket handle. `fd` is -1 when closed; `bound` records a
 * successful bind. The PAL never allocates or retains this struct. */
typedef struct pal_udp_socket {
    int fd;
    int bound;
} pal_udp_socket;

/*
 * PAL_UDP_Open — create a non-blocking UDP socket into caller-owned `sock`.
 * Returns PAL_OK, or PAL_ERROR if the socket could not be created (the caller
 * then skips, e.g. a sandbox with no socket permission).
 */
pal_result PAL_UDP_Open(pal_udp_socket *sock);

/*
 * PAL_UDP_Bind — bind `sock` to `port` (0 = ephemeral). On success *outPort (if
 * non-NULL) receives the actual bound port, which is how a caller learns the
 * port the OS picked for an ephemeral bind. Returns PAL_OK or PAL_ERROR.
 */
pal_result PAL_UDP_Bind(pal_udp_socket *sock, int port, int *outPort);

/* PAL_UDP_Close — close the socket and mark it closed (idempotent). */
void PAL_UDP_Close(pal_udp_socket *sock);

/*
 * PAL_UDP_Send — send one datagram of `len` bytes to `to`. Returns the number
 * of bytes handed to the kernel (>0), 0 if the socket would block, or PAL_ERROR
 * on a bad argument / len outside [1, PAL_UDP_MAX_DATAGRAM] / a real error.
 */
int PAL_UDP_Send(pal_udp_socket *sock, const void *data, int len,
                 const pal_udp_addr *to);

/*
 * PAL_UDP_Recv — receive one datagram non-blocking into `data` (capacity `cap`)
 * and record the source in `from` (if non-NULL). Returns the byte count (>0),
 * 0 when no datagram is ready (EWOULDBLOCK/EAGAIN), or PAL_ERROR on a real
 * error. A datagram larger than `cap` is truncated by the kernel (UDP is
 * atomic); callers size `cap` at PAL_UDP_MAX_DATAGRAM so this never happens.
 */
int PAL_UDP_Recv(pal_udp_socket *sock, void *data, int cap, pal_udp_addr *from);

/*
 * PAL_UDP_SetAddr — fill `addr` from a dotted-quad `host` string and `port`.
 * Returns PAL_OK, or PAL_ERROR if `host` is not a valid IPv4 literal.
 */
pal_result PAL_UDP_SetAddr(pal_udp_addr *addr, const char *host, int port);

/* PAL_UDP_AddrPort — the UDP port of `addr` (host byte order), or -1. Used to
 * key a received source address to a player id (the port->player mapping). */
int PAL_UDP_AddrPort(const pal_udp_addr *addr);

/* PAL_UDP_AddrEqual — 1 if two addresses are the same IPv4 host:port. */
int PAL_UDP_AddrEqual(const pal_udp_addr *a, const pal_udp_addr *b);

/* ------------------------------------------------------------------ */
/* 8c. The network of a network game (docs/MULTIPLAYER.md)             */
/* ------------------------------------------------------------------ */

/* The engine talks to the other machines through ENet (src/third_party/enet), whose sockets are the
 * backend's: ENet's own on the desktop, pal_n3ds_net.c on the 3DS. Nothing here waits. */

/* 1 = there is a network and its sockets can be used, also when it was started before. On the 3DS this lends the
 * console's socket service a megabyte until PAL_NetStop, which comes after every socket is closed. */
int  PAL_NetStart(void);
void PAL_NetStop(void);
/* This machine's address in the local network, 0 = it has none. */
int  PAL_NetAddress(uint8_t ip[4]);

/* The addresses that reach everybody in each network this machine is in; how many. (255.255.255.255 leaves a PC by one
 * of its networks only, and did not arrive at a 3DS.) */
int  PAL_NetEverybody(uint8_t ip[][4], int max);

/* Datagrams to everybody in the local network. `port`: listen there; 0 = only send. local: 127.0.0.1 only, for tests.
 * Returns a handle, -1 = not possible. Receive: bytes and the sender, 0 = nothing; what is longer than `cap` is
 * passed over. */
int  PAL_NetFindOpen(int port, int local);
void PAL_NetFindClose(int find);
void PAL_NetFindSend(int find, int port, int local, const void *data, int size);
int  PAL_NetFindReceive(int find, void *data, int cap, uint8_t ip[4]);

/* ------------------------------------------------------------------ */
/* 8d. A newer version of the game itself (the installed 3DS game)     */
/* ------------------------------------------------------------------ */

/* Elsewhere the state is always NONE and the calls do nothing. None of them waits for the network but PAL_UpdateDrop, which may
 * have to wait for a name to be looked up. */
typedef enum pal_update_state {
    PAL_UPDATE_NONE = 0,                  /* nothing to say */
    PAL_UPDATE_CHECKING,
    PAL_UPDATE_OFFERED,                   /* there is a newer one: PAL_UpdateInstall */
    PAL_UPDATE_LOADING,                   /* PAL_UpdateCancel */
    PAL_UPDATE_INSTALLING,                /* cannot be broken off by the player any more */
    PAL_UPDATE_READY,                     /* PAL_UpdateRestart, and end the program */
    PAL_UPDATE_FAILED                     /* after a PAL_UpdateInstall; a check that fails is NONE */
} pal_update_state;
typedef struct pal_update { pal_update_state state; int percent; } pal_update;       /* percent: of LOADING; -1 = not known */

pal_update PAL_Update(void);              /* how it stands; to be asked once a picture */
void PAL_UpdateCheck(void);               /* look for one; the first call only */
void PAL_UpdateInstall(void);
void PAL_UpdateCancel(void);
void PAL_UpdateRestart(void);
void PAL_UpdateDrop(void);                /* give back its memory and the network; breaks off what is going on */
/* The buttons that were pressed since the last call. They are the same in all the owner's ports, whatever is bound to them. */
#define PAL_UPDATE_Y 1u
#define PAL_UPDATE_B 2u
#define PAL_UPDATE_A 4u
unsigned PAL_UpdateButtons(void);

/* ------------------------------------------------------------------ */
/* 9. AVI cutscene playback (AVIFIL32 / MSVFW32)                       */
/* ------------------------------------------------------------------ */

/*
 * The original played shipped .AVI cutscenes through AVIFIL32/MSVFW32
 * (PROJECT-SPEC §3.2.1, §4.1 cutscenes row; the mount checked for
 * avis\raven.avi, resource-layer.md §4.1). The engine draws the decoded frames
 * through the framebuffer, so the PAL only has to hand back decoded frames.
 *
 * No codec library is involved: common/avi.c reads the two codecs the game ships
 * (uncompressed and Microsoft Video 1, both 8-bit with a palette) and common/avi_play.c
 * keeps the time; a backend adds the file access and the sound output. A movie that is
 * missing or not understood makes PAL_AVI_Open fail, and the engine goes on without it,
 * like the original (0x404c40: "Could not play video %s", then the next in the queue).
 *
 * PAL_AVI_Info, _Start, _Time and _Frame go beyond the original three calls. A plain
 * "next RGB picture" cannot say which picture is due, has no sound, and turns the 8-bit
 * picture and its palette into three times the bytes although the framebuffer is 8-bit
 * with a palette too; the original's fades are palette fades (0x414b60, 0x40a2f0).
 */

/* PAL_AVI_Init / PAL_AVI_Shutdown — bring up the movie decoder. */
pal_result PAL_AVI_Init(void);
void       PAL_AVI_Shutdown(void);

/* PAL_AVI_Open — open a movie by path (a user-supplied file), closing the one before.
 * PAL_NOTFOUND without the file, PAL_ERROR when it is not a movie this port can show. */
pal_result PAL_AVI_Open(const char *path);

typedef struct pal_avi_info {
    int    width, height;
    int    frames;                      /* as the file's header says */
    double fps;
    int    sound;                       /* it has a sound track */
} pal_avi_info;
pal_result PAL_AVI_Info(pal_avi_info *out);

/* PAL_AVI_Start — start the movie's clock and, unless `silent`, its sound. */
pal_result PAL_AVI_Start(int silent);

/* PAL_AVI_Time — seconds played, held to the sound that is heard. It also refills the sound
 * output, so it must be called several times a second. */
double PAL_AVI_Time(void);

typedef struct pal_avi_frame {
    const uint8_t *pixels;              /* top row, 8-bit; NULL: PAL_AVI_Show shows it */
    int            stride;              /* to the next row down; may be negative */
    const uint8_t *palette;             /* 256 R,G,B */
    int            index;               /* from 0 */
} pal_avi_frame;

/*
 * PAL_AVI_Frame — the picture due `seconds` after the start; pictures that are already over
 * are left out. Returns PAL_AVI_NEW with *out valid until the next PAL_AVI call,
 * PAL_AVI_SAME while the last one stays, 0 after the end, PAL_NOTAVAILABLE without a movie.
 */
#define PAL_AVI_NEW  1
#define PAL_AVI_SAME 2
int PAL_AVI_Frame(double seconds, pal_avi_frame *out);

/*
 * PAL_AVI_Native — a machine may have movies of its own kind, better for it than the game's (the 3DS: "moflex", made of them by
 * tools/moflex/make.py): what their names end in, NULL without. PAL_AVI_Open takes them as well. Such a picture has no pixels for the
 * framebuffer (pixels and palette are NULL); PAL_AVI_Show puts it on the screen, with its fades and black around it.
 */
const char *PAL_AVI_Native(void);
void        PAL_AVI_Show(void);

/*
 * PAL_AVI_DecodeFrame — decode the next frame into a 24-bit RGB buffer, without regard to
 * time. On a frame, returns 1 and sets *rgb (owned by the PAL, valid until the next call),
 * *w, *h. Returns 0 at end of stream, PAL_NOTAVAILABLE (-2) without a movie.
 */
int PAL_AVI_DecodeFrame(const uint8_t **rgb, int *w, int *h);

/* PAL_AVI_Close — close the current movie. */
void PAL_AVI_Close(void);

/* ------------------------------------------------------------------ */
/* 9. A second processor                                               */
/* ------------------------------------------------------------------ */

/*
 * Small pieces of work that do not depend on each other, for a machine whose second processor is
 * idle (the Old 3DS's system core). One row of work at a time, from one thread:
 *
 *   PAL_Jobs_Open(fn, ctx);  PAL_Jobs_Add(n) as items get ready, any number of times;
 *   PAL_Jobs_Close();        does what is left, and comes back when all is done
 *
 * fn(ctx, item) runs once for each item, 0, 1, 2..., on either processor, begun in this order. What
 * it reads must stay as it is until PAL_Jobs_Close or PAL_Jobs_Wait (the same, but the row goes on).
 * Without a second processor PAL_Jobs_Add runs the items itself. A row has 65535 items at most.
 */
typedef void (*pal_job_fn)(void *ctx, int item);
void PAL_Jobs_Open(pal_job_fn fn, void *ctx);
void PAL_Jobs_Add(int n);
void PAL_Jobs_Wait(void);
/* For a row whose later items need its first n: before the caller does any of them (PAL_Jobs_Wait, PAL_Jobs_Close),
 * it waits here until the second processor has done those. They have to be added already. */
void PAL_Jobs_Reach(int n);
void PAL_Jobs_Close(void);
int  PAL_Jobs_Helper(void);             /* 1 when there is a second processor */

/*
 * PAL_Video_Update for a picture that is not finished: does the items 0..n-1 of fn, then last(ctx),
 * which leaves the framebuffer ready, and shows it. With a second processor it comes back at once,
 * and that goes on beside the next row. PAL_Jobs_Settle waits for it, and so does the next
 * PAL_Video_* call, except PAL_Video_SecondScreen. Neither fn nor last may call any of those.
 */
void PAL_Jobs_Settle(void);
void PAL_Video_UpdateAfter(pal_job_fn fn, int n, void (*last)(void *ctx), void *ctx);

/*
 * Even pictures for a machine that is too slow to show a new one at every refresh of its screen: each
 * stays for this many, or one more when the next is late. PAL_Video_Update and PAL_Video_UpdateAfter
 * then wait while the game is a whole picture ahead; the caller's clock goes on. 0, which it starts
 * with, shows them as they come and never waits, as measuring and scripted runs want it. Does nothing
 * where the window system sees to that.
 */
void PAL_Video_SetPace(int refreshes);

/* ------------------------------------------------------------------ */
/* 10. A 3D chip                                                       */
/* ------------------------------------------------------------------ */

/*
 * What the GPU renderer (src/engine/gpu, docs/GPU-RENDERER.md) needs of a graphics chip: textures of
 * 8 bit pictures, vertices, and one call for each picture that says everything about it. A machine
 * without one, or a backend without support, answers 0 to PAL_Gpu_Open and is never asked again.
 *
 * While it is open, PAL_Video_Update shows the 8 bit framebuffer as before, only by way of the chip.
 */

/* A corner. (lu, lv): a place in the light texture, 32767 = its far edge. rgba: see pal_gpu_draw. */
typedef struct pal_gpu_vertex {
    float   x, y, z, u, v;
    int16_t lu, lv;
    uint8_t rgba[4];
} pal_gpu_vertex;

/* A light that shines equally in all directions: it adds rgb * (1 - d*d / (reach*reach)). */
typedef struct pal_gpu_light {
    float at[3], reach, rgb[3];           /* 1.0 = full */
} pal_gpu_light;

enum { PAL_GPU_SOLID,                     /* every pixel */
       PAL_GPU_CUT,                       /* texels with alpha 0 are holes */
       PAL_GPU_BLEND };                   /* and the others are mixed in by their alpha */
enum { PAL_GPU_LIT,                       /* rgba is light: see below */
       PAL_GPU_PLAIN };                   /* pixel = texel * rgba */

/*
 * A run of triangles in one state. For PAL_GPU_LIT the light of a pixel is, in 0..1,
 *     L = rgba * (the light texture's grey, or 1 without one) + the lights of `lights`
 *     pixel = texel * gamma(clamp(L, ambient, 1))
 * where a backend without a table may put a straight line for gamma (pal_gpu_picture has both).
 */
typedef struct pal_gpu_draw {
    int      texture, light;              /* 0 = white, none */
    int      lasting;                     /* the corners are PAL_Gpu_Lasting's, not this picture's */
    int      first, count;                /* indices of this picture */
    uint8_t  blend, model;
    uint16_t lights;                      /* bits: which of the picture's lights */
    float    shift[2];                    /* added to (u, v) */
} pal_gpu_draw;

typedef struct pal_gpu_picture {
    /* The eye and what it sees: x = right . d / w * scale[0] in -1..1, y upwards alike, w = forward . d */
    float                eye[3], right[3], up[3], forward[3], scale[2], near, far;
    const pal_gpu_light *light;
    int                  lights;          /* 16 at most */
    const uint8_t       *gamma;           /* 256 values */
    float                line[2], ambient;    /* slope, and base in 0..1; the least light, 0..1 */
    const pal_gpu_draw  *draw;            /* in this order; depth is tested (not farther) and written */
    int                  draws;
    int                  greenOnly;       /* a remote monitor: only the green of the draws is seen */
    const uint8_t       *over;            /* an 8 bit picture over all that, 0 = clear; or NULL */
    int                  overWidth, overHeight;
    const uint8_t       *overPalette;     /* 768 bytes */
    /* In depth, a picture for each eye: half the way between the eyes, and how far in front of them things lie in the
     * screen's plane; what is farther away lies behind it. apart 0 = one flat picture. The one over everything lies in
     * that plane. A backend that has no such screen draws one. */
    float    apart, focus;
    /* The player wants twice the dots across wherever the screen can show them (pal_gpu_info.wide). The 3DS does it while its
     * slider is down; the picture keeps its shape, and width and height in pal_gpu_info stay. */
    int      wide;
} pal_gpu_picture;

typedef struct pal_gpu_info {
    int width, height;                    /* of the picture; the desktop's changes with the window */
    int lights;                           /* that one draw may have */
    int bytes;                            /* room for textures, about */
    float ms;                             /* the chip's time for the last picture it has finished; 0 = not known */
    float hand[3];                        /* ms, how the last picture came to the chip: until the second core turned to it,
                                           * until the chip had finished the one before, and what handing it over took; or 0 */
    float depth;                          /* 0..1: how deep the player wants to see it (the 3DS's slider); 0 = flat */
    int side;                             /* the longest side a texture should have on this machine */
    int spare;                            /* room for wall textures beyond what the original's take, about */
    int wide;                             /* this machine's screen can show pal_gpu_picture.wide */
} pal_gpu_info;

/* 1 = the chip shows the pictures from now on. To be called after PAL_Video_Init. */
int  PAL_Gpu_Open(void);
void PAL_Gpu_Close(void);
int  PAL_Gpu_Info(pal_gpu_info *out);     /* 0 while it is not open */
/* 1 = the processor is too slow to draw on this machine, and the game offers only the chip (3DS). */
int  PAL_Gpu_Only(void);

/* A texture of w x h, both powers of two from 8 to 1024, with that many mips, none under 8; 0 = no room. It repeats
 * unless told otherwise. PAL_Gpu_TextureLoad fills a mip; rgba says what the 256 values look like, and
 * their alpha is 0 or 255. A texture that is freed may still be used by pictures shown before. */
#define PAL_GPU_CLAMP_U 1u
#define PAL_GPU_CLAMP_V 2u
int  PAL_Gpu_Texture(int w, int h, int mips, unsigned flags);
void PAL_Gpu_TextureLoad(int texture, int mip, const uint8_t *pixels, const uint8_t rgba[256][4]);
void PAL_Gpu_TextureFree(int texture);
/* The same from a prepared picture: ETC1, or ETC1A4 when it has transparency, all its mips one behind another, the largest
 * first (src/pal/common/etc1.h). They may be fewer than down to 8. `tone`: what each value of a channel becomes, or NULL.
 * The data is written to. */
int  PAL_Gpu_TextureEtc1(int w, int h, int mips, unsigned flags, int alpha, uint8_t *data, const uint8_t *tone);
/* The same for light: one byte a texel, no mips, no repeating, all of it at once. */
int  PAL_Gpu_LightTexture(int w, int h, const uint8_t *grey);

/* Corners that stay for many pictures; replaces the last ones. At most 65536, 0 = no room. */
int  PAL_Gpu_Lasting(const pal_gpu_vertex *v, int n);
/* Room for n corners or indices of the picture that is being made, and where they begin (indices count
 * from 0 for this picture's corners). NULL = no room. */
pal_gpu_vertex *PAL_Gpu_Vertices(int n, int *first);
uint16_t       *PAL_Gpu_Indices(int n, int *first);
/* The same, for a second processor (PAL_Jobs_*) that writes corners of its own beside the first one's; on a
 * machine without one they may be the same functions. */
pal_gpu_vertex *PAL_Gpu_VerticesBack(int n, int *first);
uint16_t       *PAL_Gpu_IndicesBack(int n, int *first);

/* Show it. Like PAL_Video_Update it may wait (PAL_Video_SetPace), and another processor may go on with it
 * afterwards: what p points to has to stay as it is until PAL_Gpu_Wait. */
void PAL_Gpu_Show(const pal_gpu_picture *p);
void PAL_Gpu_Wait(void);
/* The picture shown last, 3 bytes a pixel from the top left, into room for w * h of them; 0 = cannot. */
int  PAL_Gpu_ReadPixels(uint8_t *rgb, int w, int h);

#ifdef __cplusplus
}
#endif

#endif /* TNP_PAL_H */
