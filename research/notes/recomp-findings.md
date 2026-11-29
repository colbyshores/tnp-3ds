# recomp findings — take_no_prisoners-recomp (SR static recompilation)

**Artifact:** `research/sources/take_no_prisoners-recomp/` (cloned; MIT, © mxvisor). Recompiles `tnp.exe` with SR/SRW → llasm → LLVM (README.md:32-45).
**Binary match:** `game/recomp/Game-main/default/sha256` = `1b67aba5c321bef66dbc28b0d52025da2951c55dd727c70a5f029a83b04af92b` — **identical to the canonical `research/bin/tnp_z_extract/tnp.exe`** (verified). This makes the recomp's address-level metadata directly applicable to our analysis target.

## Confirmed addresses / facts about `tnp.exe`

| Fact | Value | Source |
|---|---|---|
| ImageBase | `0x400000`, PE32 GUI | `recomp/Game-main/default/SR.cfg:1` |
| `main()` | `0x4B0920` | `llasm/global_aliases.sci:1` (`loc_4B0920,main_`) |
| Segments | `seg01` (code+data), `seg02`, `seg03` (data); `.idata/.rsrc/.reloc` = seg04..06 resolved by loader | `recomp/Game-main/default/outputs` |
| Video-mode selection | comparisons at `0x444021..0x44405F`, `test cl,2` at `0x44405F` | `WinApi-game-impl.c:77-92`, `instruction_replacements.sci:9` |
| CRT `acos` loader | `0x4AE780` | `instruction_flags.sci:4` |
| CRT `asin` loader | `0x4AED8D` | `instruction_flags.sci:4` |
| caller reading ZF (bots' sight test) | `0x4AF60C`/`0x4AF611` | `instruction_flags.sci:5-6,12-13` |

The `instruction_flags.sci` comment (lines 1-6) notes a NaN-angle bug where "the bots' sight test looped forever" — direct evidence of AI bot sight code near `0x4AF60C`.

## Code map (`fixup_interpret_as_code.sci`, 1295 lines)

Each line is `loc_<addr> ; <first-bytes-hex> [prev=<byte>]` — a recovered set of code-region entry points with their leading machine bytes. This is a ready-made **function-start candidate list** for `tnp.exe` (e.g. `loc_401DB0 ; 51a0a4e66800 prev=90`). Use as seeds for retrokit function discovery; `prev=90` marks regions preceded by padding (`int3`/`nop` fill).

## Hand-fixed jump tables (`instruction_replacements.sci`)

Nine switch dispatches SRW could not decode, rewritten as llasm `cmoveq`/`tcall` sequences (e.g. `loc_4ADAAD`, `loc_4B13ED`, `loc_4B1562`). These identify indirect-jump sites (virtual dispatch / switch) worth naming during decompilation.

## External API surface (`import_args.tsv`, 166 entries)

Complete import list with arg counts + calling conventions. Subsystems the game touches:
- **DirectDraw/DirectInput/DirectPlay:** `DirectDrawEnumerateA`, `DirectInputCreateA`, `DirectPlayCreate/EnumerateA/LobbyCreateA` (DirectPlay args unknown `?`).
- **AVI/movies:** `AVIFIL32` (`AVIStreamOpenFromFileA`, `AVIStreamRead`, …) + `MSVFW32` IC decompressor (`ICDecompress` cdecl, `ICLocate`, `ICSendMessage`, `ICClose`).
- **MIDI/music:** `winmm` `midiStream*`, `midiOut*`, `mciSendCommandA`, `joy*`, `aux*`.
- **Network:** `ws2_32` (`socket`, `sendto`, `bind`, `gethostbyname`, `inet_*`, `WSAStartup` …) — UDP-style (`sendto`).
- **Registry:** `RegOpenKeyExA`/`RegQueryValueExA` — the game reads its DirectPlay app key.
- **Console/debug:** `AllocConsole`, `OutputDebugStringA` (dev builds).

`WinApi-game.h` (generated 2026-10-08 from the import table) lists the game-specific shims; DirectSound is handled by the SDK base runtime, not this list.

## Runtime behavior recovered

- **Registry:** game reads `HKLM\SOFTWARE\Microsoft\DirectPlay\Applications\Take No Prisoners\PakDirs` (space-separated pak dirs); also auto-registers `TNP.VPK` and `maps.vpk` (`WinApi-game-impl.c:60-65`).
- **CD volume:** label `"TNP"`, serial `0x07B20100` (`Game_hooks.h:52-53`).
- **Data markers:** `TNP.VPK`, `tnp.cfg` identify the game dir (`Game_hooks.h:56`).
- **Window:** 640×480 client (`Game_hooks.h:84-85`); Direct3D v1 modes drawn via OpenGL (`Game_hooks.h:34-39`, README.md:43).
- **Env prefix:** `TNP_` (`Game_hooks.h:46`).

## Disc / install layout (`game/distrib.cfg`)

`PROGRAM/tnp.z` (InstallShield archive → `tnp.exe`, `TNP.VPK`, `tnp.cfg`, demos), `CDDATA/MAPS.VPK`, `AVIS/AVIS/*.AVI`, `MUSIC/*.MDS` (21 MIDI songs), `AUDIO/` redbook tracks. GM soundfont preset list at `distrib.cfg` bottom (the instruments the MIDI music uses).

## Open questions

- Map the 1295 code-start addresses to named subsystems using rtsource format anchors (e.g. find the VPK reader by its `"VPK"`/`0x1A` magic checks).
- The recomp treats DirectPlay as unsupported; network code paths are unexplored.
