/*
 * engine.h — Take No Prisoners engine core, public entry (Phase 3 slice 2).
 *
 * The engine core is the portable C11 reimplementation that sits above the PAL
 * and below the game content. Its exit criterion is PROJECT-SPEC §3.4: "No
 * platform API outside the PAL; the engine core compiles unmodified for a
 * non-Windows target." Every platform effect in this directory is reached
 * through src/pal/pal.h and nothing else.
 *
 * Lifecycle mirror of the original (addresses are the retail tnp.exe,
 * sha256 1b67aba5..., per docs/PHASE2-FINDINGS.md §1):
 *
 *   original                                        skeleton
 *   ----------------------------------------------  ---------------------------------
 *   PE entry 0x4B0920 (WinMainCRTStartup)          main()
 *   WinMain        FUN_0047f7a0                    Engine_Main()
 *   Sys_InitCommandLine 0x4812c0                   argument parse in Engine_Main
 *   VP_Init        0x4812e0                        Engine_InitSubsystems()
 *   timed main loop (WinMain body)                 bounded frame loop in Engine_Main
 *   VP_Frame       0x480a10                        Engine_Frame()
 *   Sys_Shutdown   0x481be0                        Engine_ShutdownSubsystems()
 *
 * Evidence: WinMain = FUN_0047f7a0 is confirmed in
 * research/notes/analysis/coverage.md / VAMPIRE-ENGINE-RESEARCH-REPORT.md
 * ("main() 0x4B0920 is WinMainCRTStartup; the real entry is WinMain =
 * FUN_0047f7a0"); VP_Frame 0x480a10 is anchored by the embedded "Vampire.c"
 * string at 0x519f04 (research/notes/analysis/renderer.md §1, §2); VP_Init
 * 0x4812e0 and Sys_Shutdown 0x481be0 are anchored in
 * research/notes/names/console.csv and research/notes/names/hotpath.csv.
 *
 * Licensing: GPL v2 derivative posture (PROJECT-SPEC §3.1.1). Decompiled
 * tnp.exe bodies are specification only — nothing here is copied from the
 * binary; the addresses above cite behaviour, not code.
 */
#ifndef TNP_ENGINE_H
#define TNP_ENGINE_H

/* Engine-local result. Distinct from pal_result on purpose: the PAL's error
 * vocabulary is the platform's (pal.h "Common result / handle types"); the
 * engine adds nothing to it yet. */
typedef enum engine_result {
    ENGINE_OK = 0,
    ENGINE_ERROR = -1
} engine_result;

/*
 * Engine_Main — the whole engine lifecycle: PAL_Init -> subsystem init -> frame
 * loop -> subsystem shutdown -> PAL_Shutdown. Mirrors WinMain FUN_0047f7a0,
 * which does Sys_InitCommandLine (0x4812c0), VP_Init (0x4812e0), the timed
 * frame loop calling VP_Frame (0x480a10), and Sys_Shutdown (0x481be0) on exit.
 *
 * Returns a process exit code: 0 clean, 1 init failure, 2 usage error.
 */
int Engine_Main(int argc, char **argv);

#endif /* TNP_ENGINE_H */
