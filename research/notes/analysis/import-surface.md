# Import surface — tnp.exe

**Source:** `decomp/imports.txt` (202 imports, 12 DLLs). **Date:** 2026-11-29.
Each DLL mapped to the engine subsystem it implies. WSOCK32 names resolved via recomp `import_args.tsv` (same binary).

## Summary by DLL

| DLL | # | Engine subsystem implied |
|---|---|---|
| `KERNEL32.DLL` | 106 | OS core: file I/O, memory, modules, CRT support |
| `USER32.DLL` | 37 | Win32 windowing / message loop |
| `WINMM.DLL` | 22 | audio + input: MIDI streaming, joystick, timers, MCI |
| `WSOCK32.DLL` | 13 | network (DirectPlay/IPX-era multiplayer, UDP-style) |
| `AVIFIL32.DLL` | 8 | AVI cutscene playback |
| `MSVFW32.DLL` | 4 | Video for Windows IC decompressor (AVI codecs) |
| `DPLAYX.DLL` | 3 | DirectPlayX session/lobby (by ordinal) |
| `ADVAPI32.DLL` | 3 | registry (DirectPlay app key) |
| `GDI32.DLL` | 2 | GDI palette/stock objects |
| `DDRAW.DLL` | 2 | DirectDraw (rendering) |
| `DSOUND.DLL` | 1 | DirectSound (audio) |
| `DINPUT.DLL` | 1 | DirectInput (input) |

## Subsystem detail

### Rendering — DDRAW + GDI32
`DirectDrawCreate`, `DirectDrawEnumerateA` (DDRAW); `GetStockObject`, `GetSystemPaletteEntries` (GDI32). Only the two DDRAW *creation* entry points are imported — all real DirectDraw use is via COM vtable calls after `DirectDrawCreate` (retrokit types these). The video-mode chooser (`VID_EnumModes` 0x443fc0, seed-validation.md §2) is the DirectDraw mode enumerator. **Confidence: confirmed.**

### Audio — DSOUND + WINMM
`DirectSoundCreate` (DSOUND) for SFX/3D sound; WINMM for **MIDI music** (`midiStreamOpen/Out/Stop/Pause/Restart/Close/Position/Property`, `midiOutShortMsg/PrepareHeader/UnprepareHeader/Reset`) and **aux volume** (`auxGetNumDevs/GetVolume/SetVolume/GetDevCapsA`). Matches the disc layout (21 MIDI songs, `MUSIC/*.MDS`). `DS_LoadSound`/`DS_Play` (module-map.md) are the DirectSound wrappers. **Confidence: confirmed.**

### Input — DINPUT + WINMM joystick
`DirectInputCreateA` (DINPUT) plus WINMM `joyGetNumDevs/GetDevCapsA/GetPosEx` (legacy joystick/gamepad). **Confidence: confirmed.**

### Cutscenes — AVIFIL32 + MSVFW32
`AVIFileInit/Exit`, `AVIStreamOpenFromFileA`, `AVIStreamRead`, `AVIStreamReadFormat`, `AVIStreamInfoA`, `AVIStreamLength`, `AVIStreamRelease` (AVIFIL32) + `ICLocate`, `ICDecompress`, `ICSendMessage`, `ICClose` (MSVFW32). This is the AVI cutscene player (matches `AVIS/*.AVI` on disc). **Confidence: confirmed.**

### Network / multiplayer — WSOCK32 + DPLAYX + ADVAPI32
WSOCK32 (Winsock 1.1, imported **by ordinal**). Resolved set (recomp `import_args.tsv`, 13 names): `WSAStartup`, `WSACleanup`, `socket`, `closesocket`, `bind`, `getsockname`, `gethostname`, `gethostbyname`, `inet_addr`, `inet_ntoa`, `htonl`, `htons`, `sendto`. UDP-style (`sendto`, no `connect`/`recv` by name) — consistent with Quake-lineage IPX/UDP netcode. Ordinals `115`/`116` = `WSAStartup`/`WSACleanup` (standard Winsock 1.1); remaining ordinal↔name pairs probable. DPLAYX `Ordinal_1/2/4` = DirectPlay `DirectPlayCreate`/`DirectPlayEnumerateA`/`LobbyCreateA` (recomp lists these as DirectPlay). ADVAPI32 `RegOpenKeyExA`/`RegQueryValueExA`/`RegCloseKey` = reads `HKLM\...\DirectPlay\Applications\Take No Prisoners\PakDirs` (recomp `WinApi-game-impl.c:60-65`). **Confidence: probable** (ordinal resolution); subsystem confirmed.

### Windowing / message loop — USER32
`RegisterClassA`, `CreateWindowExA`, `DefWindowProcA`, `DispatchMessageA`, `PeekMessageA`, `TranslateMessage`, `ShowWindow`, `BeginPaint/EndPaint`, `GetDC/ReleaseDC`, `SetTimer/KillTimer`, `MessageBoxA`, `ShowCursor`, `AdjustWindowRectEx`, `SystemParametersInfoA`. Standard Win32 GUI host (640×480 client per recomp). `timeGetTime` (WINMM) is the frame clock. **Confidence: confirmed.**

### OS core — KERNEL32 (106)
File I/O (`CreateFileA`, `ReadFile`, `WriteFile`, `SetFilePointer`, `GetFileAttributesA`, `GetFileInformationByHandle`, `MapViewOfFile`/`OpenFileMappingA`/`UnmapViewOfFile`, `SetEndOfFile`, `FlushFileBuffers`, `MoveFileA`), memory (`VirtualAlloc/Free`, `HeapCreate/Destroy/Size`, `GlobalAlloc/Free/Size`, `LocalFree`, `GlobalMemoryStatus`), modules (`LoadLibraryA`, `GetModuleHandleA`, `GetModuleFileNameA`), locale/time (`GetLocaleInfoA/W`, `IsValidCodePage`, `FileTimeToLocalFileTime`), plus CRT support (`GetVersion`, `GetCommandLineA`, `GetStartupInfoA`, `Sleep`, `SetStdHandle`, `PeekNamedPipe`, `IsBadReadPtr/WritePtr`). `DISK_Load`/`DISK_AllocLoad` (0x433660/0x433720) are the file-load wrappers over these. **Confidence: confirmed.**

## Notes
- Only `DirectDrawCreate`/`DirectSoundCreate`/`DirectInputCreateA` appear as imports; every subsequent DirectX call is an indirect COM vtable call (retrokit `PropagateComTypes` typed 17 vtable calls / 1922 methods as `__stdcall`).
- No `WINHTTP`/`WININET` — networking is LAN/UDP + DirectPlay only, matching a 1997 title.
