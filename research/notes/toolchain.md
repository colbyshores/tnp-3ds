# Toolchain — Take No Prisoners RE setup

**Date:** 2026-11-29
**Host:** linux (Ubuntu), user `coleshores`, no sudo used, all software under `~/tools`.
**Scope:** toolchain install + validation only. No binary analysis performed; `tnp.exe` was NOT imported into Ghidra.

---

## 1. Installed versions and paths

| Component | Version | Path |
|---|---|---|
| Ghidra | **12.1.4 PUBLIC** (build 2026-Sep-21 1613 UTC) | `~/tools/ghidra-12.1.4` (= `GHIDRA_INSTALL_DIR`) |
| JDK | OpenJDK 21.0.12.1 (system) | `/usr/lib/jvm/java-21-openjdk-amd64` (= `JAVA_HOME`) |
| Python | 3.13.2 (miniconda) | `/home/coleshores/miniconda3/bin/python3` |
| retrokit | 0.2.1 @ commit `7625c6b6a1f29d4793bc528c31621cd9ef784b1d` ("Release 0.2.1", 2026-10-27) | checkout `~/tools/retrokit`, venv `~/tools/retrokit/.venv`, CLI `~/tools/retrokit/.venv/bin/retrokit` |
| capstone | 5.0.9 (pip; `retrokit doctor` reports its own import check as 5.0.7) | venv |
| Pillow | 13.0.0 (optional, fixes doctor warn) | venv |
| pefile | 2024.8.26 (added for read-only PE inspection) | venv |
| ffmpeg | /usr/bin/ffmpeg | system |

### Ghidra version choice (important)
- Newest 12.x on GitHub is **12.2** (`Ghidra_12.2_PUBLIC_20261016.zip`, sha256 `2c2cd776db3c1f6a097ba418922378ac3649cadd5e844a6f5f088ae628a7be67`). It was downloaded and verified, but its `application.properties` has `application.java.min=25` — **Ghidra 12.2 requires JDK 25** and refuses to start with JDK 21 (`ERROR: Unable to prompt user for JDK path` after `WARNING: JAVA_HOME environment specifies unsupported java version`). It was removed.
- Probed `application.java.min` per release: **12.1.4, 12.1.3, 12.1.2, 12.1, 12.0.4 all require java.min=21**.
- **Pinned: Ghidra 12.1.4** — newest 12.x compatible with the existing JDK 21.
  - Zip: `ghidra_12.1.4_PUBLIC_20260921.zip`, 569,649,598 bytes, sha256 `ddac49f903da9d5bac833e5cc79395098b9c33cfd3279be5f31bd00387d2d4db`, `file` = valid Zip archive, `unzip -t` clean.
  - Alternative if JDK 25 is ever installed: Ghidra 12.2 (hash above).

Headless launch verified: `~/tools/ghidra-12.1.4/support/analyzeHeadless` (no args) prints the full "Headless Analyzer Usage" banner with JDK 21.

---

## 2. Commands run, in order

```bash
# 0. Environment survey
python3 --version; java -version; echo $JAVA_HOME; ls ~/tools; ls ~/ghidra_scripts
curl -s -o /dev/null -w "%{http_code}" https://api.github.com   # 200

# 1. Find newest Ghidra 12.x
curl -s "https://api.github.com/repos/NationalSecurityAgency/ghidra/releases?per_page=30"   # -> Ghidra_12.2_build newest
curl -s "https://api.github.com/repos/NationalSecurityAgency/ghidra/releases/tags/Ghidra_12.2_build"  # asset URL

# 2. Ghidra 12.2 (tried, rejected: java.min=25)
curl -sSL -o /tmp/kilo/ghidra_12.2_PUBLIC_20261016.zip <asset URL>
sha256sum /tmp/kilo/ghidra_12.2_PUBLIC_20261016.zip   # 2c2cd776...a7be67
file /tmp/kilo/ghidra_12.2_PUBLIC_20261016.zip
unzip -q -t ...; mkdir -p ~/tools/ghidra-12.2 && unzip -q ... -d ~/tools/ghidra-12.2
mv ~/tools/ghidra-12.2/ghidra_12.2_PUBLIC ~/tools/ghidra-12.2   # flatten -> GHIDRA_INSTALL_DIR
JAVA_HOME=/usr/lib/jvm/java-21-openjdk-amd64 ~/tools/ghidra-12.2/support/analyzeHeadless   # FAILED: unsupported java
rm -rf ~/tools/ghidra-12.2

# 3. Probe java.min across 12.x (downloaded each zip, read Ghidra/application.properties)
#    12.1.4 / 12.1.3 / 12.1.2 / 12.1 / 12.0.4 -> java.min=21

# 4. Install Ghidra 12.1.4
curl -sSL -o /tmp/kilo/ghidra_12.1.4_PUBLIC_20260921.zip \
  https://github.com/NationalSecurityAgency/ghidra/releases/download/Ghidra_12.1.4_build/ghidra_12.1.4_PUBLIC_20260921.zip
ls -l; sha256sum; file   # ddac49f9...d2d4db, valid Zip
unzip -q -t (implicit via unzip) ; mkdir -p ~/tools/ghidra-12.1.4 && unzip -q ... -d ~/tools/ghidra-12.1.4
mv ~/tools/ghidra-12.1.4/ghidra_12.1.4_PUBLIC ~/tools/ghidra-12.1.4   # flatten
export JAVA_HOME=/usr/lib/jvm/java-21-openjdk-amd64 GHIDRA_INSTALL_DIR=~/tools/ghidra-12.1.4
~/tools/ghidra-12.1.4/support/analyzeHeadless    # prints usage -> OK

# 5. retrokit
git clone https://github.com/nautilusbits/retrokit ~/tools/retrokit
cd ~/tools/retrokit && git checkout 7625c6b6a1f29d4793bc528c31621cd9ef784b1d   # Release 0.2.1
python3 -m venv ~/tools/retrokit/.venv
~/tools/retrokit/.venv/bin/pip install ~/tools/retrokit
~/tools/retrokit/.venv/bin/retrokit --version    # retrokit 0.2.1

# 6. doctor (first run) + fixes
export JAVA_HOME=/usr/lib/jvm/java-21-openjdk-amd64 GHIDRA_INSTALL_DIR=~/tools/ghidra-12.1.4
~/tools/retrokit/.venv/bin/retrokit doctor       # 3 FAILs (see §3)
chmod +x ~/tools/ghidra-12.1.4/support/*
find ~/tools/ghidra-12.1.4 -path '*/os/*' -type f -exec chmod +x {} +
~/tools/retrokit/.venv/bin/retrokit install-loader
~/tools/retrokit/.venv/bin/pip install Pillow
~/tools/retrokit/.venv/bin/retrokit doctor       # all good

# 7. Target verification (read-only)
cd /mnt/nas/Development/Take_No_Prisoners
sha256sum research/bin/tnp_z_extract/tnp.exe      # matches spec hash
file research/bin/tnp_z_extract/tnp.exe
~/tools/retrokit/.venv/bin/pip install pefile
# pefile dump (machine/sections/Rich/debug/imports) — see §5
objdump -f -p -t research/bin/tnp_z_extract/tnp.exe
strings -a research/bin/tnp_z_extract/tnp.exe | grep -Ei "visual|msvc|\.pdb|..."
```

---

## 3. `retrokit doctor` output

### First run (3 FAILs)

```
[ok  ] Python            3.13.2
[ok  ] capstone          5.0.7
[ok  ] Ghidra            12.1.4 at /home/coleshores/tools/ghidra-12.1.4
[ok  ] Java              21 at /usr/lib/jvm/java-21-openjdk-amd64/bin/java
[ok  ] JDK (javac, jar)  /usr/lib/jvm/java-21-openjdk-amd64/bin/javac
[FAIL] LE/LX loader      not installed: retrokit install-loader --ghidra "/home/coleshores/tools/ghidra-12.1.4"
[FAIL] Watcom cspecs     missing watcom, watcomreg: retrokit install-loader
[FAIL] Ghidra native     4 files not executable (e.g. Ghidra/Features/Decompiler/os/win_x86_64/sleigh.exe): chmod +x "/home/coleshores/tools/ghidra-12.1.4"/support/* and find "/home/coleshores/tools/ghidra-12.1.4" -path '*/os/*' -type f -exec chmod +x {} +
[ok  ] Ghidra scripts    17 in /home/coleshores/tools/retrokit/.venv/lib/python3.13/site-packages/retrokit/ghidra_scripts
[ok  ] ffmpeg            /usr/bin/ffmpeg
[warn] Pillow            not installed - PNG output falls back to PPM

fix the FAIL lines first
```

Fixes applied: the two `chmod` commands above, `retrokit install-loader` (compiled the LE/LX loader with javac against Ghidra 12.1.4, installed to `Ghidra/Extensions/retrokit-le-loader`, registered `watcom`/`watcomreg` compiler specs in `Ghidra/Processors/x86/data/languages/x86.ldefs`), and `pip install Pillow`.

### Final run — all green

```
[ok  ] Python            3.13.2
[ok  ] capstone          5.0.7
[ok  ] Ghidra            12.1.4 at /home/coleshores/tools/ghidra-12.1.4
[ok  ] Java              21 at /usr/lib/jvm/java-21-openjdk-amd64/bin/java
[ok  ] JDK (javac, jar)  /usr/lib/jvm/java-21-openjdk-amd64/bin/javac
[ok  ] LE/LX loader      installed for 12.1.4
[ok  ] Watcom cspecs     watcom, watcomreg
[ok  ] Ghidra native     7 helpers executable
[ok  ] Ghidra scripts    17 in /home/coleshores/tools/retrokit/.venv/lib/python3.13/site-packages/retrokit/ghidra_scripts
[ok  ] ffmpeg            /usr/bin/ffmpeg
[ok  ] Pillow            installed

all good
```

---

## 4. retrokit command reference (from README, docs/WORKFLOW.md §7 PE pipeline, AGENTS.md, docs/MCP.md)

Environment for every command:

```bash
export JAVA_HOME=/usr/lib/jvm/java-21-openjdk-amd64
export GHIDRA_INSTALL_DIR=$HOME/tools/ghidra-12.1.4
export PATH=$HOME/tools/retrokit/.venv/bin:$PATH   # or call .venv/bin/retrokit directly
```

### Create + run an analysis on a Win32 PE (the canonical tnp.exe flow)

```bash
retrokit strings tnp.exe out_dir/strings   # optional pre-import string inventory (assert paths, file names)
retrokit info tnp.exe                      # format, compiler (Rich header), calling convention, libraries
retrokit analyze tnp.exe                   # full PE pipeline -> tnp_analysis/ next to the EXE
retrokit analyze tnp.exe -o DIR            # choose workspace dir (use this to keep Ghidra projects off the NAS if desired)
retrokit entries tnp_analysis -o missing.txt   # code addresses without a function (vtables, padded code)
retrokit reexport tnp_analysis --entries missing.txt   # add functions at those addresses, re-export
retrokit modules tnp_analysis --rules rules.tsv        # map functions -> source files via assert paths
retrokit classes tnp_analysis --names notes/names_rtti.csv  # MSVC RTTI classes/vtables -> name proposals
```

`analyze` for PE: Ghidra PE loader + auto-analysis, entry passes (`--entry-passes N`, default 3), string/parameter/prototype passes (MSVC `__cdecl`/`__stdcall`), library prototypes from `knowledge/win32/`, COM vtable propagation, exports to `decomp/`.

### List / decompile functions

```bash
retrokit show tnp_analysis FUN_00012345 main          # print decompiled C for functions
# files: tnp_analysis/decomp/tnp_decompiled.c, functions.csv (addr,name,size,callers,callees,cc,signature),
#        calls.txt, strings.txt, fixups.txt (base relocs), imports.txt, data_symbols.txt, memory_blocks.txt
```

MCP server (`retrokit mcp tnp_analysis`, stdio JSON-RPC, no extra deps) exposes: `workspace_info`, `libraries`, `list_functions` (pattern/which/sort/offset/limit), `classes`, `get_function` (up to 20), `call_graph`, `xrefs`, `search_code`, `strings`, `pointer_tables`, `disassemble`, `read_bytes` (read); `propose_names`, `write_note` (write to `notes/` only); `reexport` (confirm=true) + `reexport_status`.

### Types / names management

```bash
# proposals CSV: notes/names_<topic>.csv, header: addr,name,confidence,comment  (confidence V=verified, G=guess)
retrokit names tnp_analysis                     # apply all notes/names_*.csv in Ghidra + re-export (V wins over G)
retrokit names tnp_analysis notes/names_ui.csv  # apply one file/dir
retrokit reexport tnp_analysis --names FILE     # re-export with names, without re-import
```

Types: imported library functions are typed automatically from `retrokit/knowledge/win32/*.h`; COM/DirectX interfaces typed by `PropagateComTypes.java`; MSVC RTTI classes via `retrokit classes`; custom structs are drafted in `notes/` and applied through Ghidra (project in `tnp_analysis/ghidra_project/`, openable in the GUI).

---

## 5. Canonical target — `research/bin/tnp_z_extract/tnp.exe`

- Size **1,310,208 bytes**; SHA-256 `1b67aba5c321bef66dbc28b0d52025da2951c55dd727c70a5f029a83b04af92b` — **matches PROJECT-SPEC §1.3**.
- `file`: `PE32 executable (GUI) Intel 80386, for MS Windows, 6 sections`.

### PE header facts (read-only: pefile + objdump + strings; NOT imported into Ghidra)

| Field | Value |
|---|---|
| Machine | 0x14C Intel 80386 (i386) |
| Format | PE32 (magic 0x10b), subsystem 2 = **WINDOWS_GUI** |
| Image base | `0x00400000`; entry point RVA `0x000B0920` (VA 0x4B0920); SizeOfImage 0x300000 |
| Linker version | **5.0** (MajorLinker=5, MinorLinker=0) |
| TimeDateStamp | 0x34298982 = **1997-09-24 21:43:30 UTC** (local 14:43:30) |
| Characteristics | 0x10A: EXEC_P, HAS_RELOC, **LINE_NUMS**, **DEBUG** — and COFF symbol table empty ("symbols stripped" per objdump) |
| DllCharacteristics | 0x0 — no ASLR, no DEP flags, no packer/DRM indicators |
| BaseOfCode / BaseOfData | 0x1000 / 0xE4000; stack reserve 1 MiB, heap reserve 1 MiB |
| Debug directory | 3 entries (types 2/3/4 = COFF, CODEVIEW, FPO), stamp 0x34298982, **no PDB path in CODEVIEW record** |
| Rich header | **absent** (pre-VC6 toolchain) |
| Exports / TLS | none / none |
| Base relocations | present (.reloc 0x11cb6 bytes) |

Sections (VA includes image base):

| Name | VA | VirtSize | RawSize | RawPtr | Characteristics | Entropy |
|---|---|---|---|---|---|---|
| .text | 0x401000 | 0xE2862 | 0xE2A00 | 0x400 | CODE|EXEC|READ (0x60000020) | 6.67 |
| .rdata | 0x4E4000 | 0x6E68 | 0x7000 | 0xE2E00 | INITIALIZED_DATA|READ (0x40000040) | 4.26 |
| .data | 0x4EB000 | 0x1FF90C | 0x35800 | 0xE9E00 | DATA|READ|WRITE (0xC0000040) | 2.29 |
| .idata | 0x6EB000 | 0x150C | 0x1600 | 0x11F600 | DATA|READ|WRITE (0xC0000040) | 5.34 |
| .rsrc | 0x6ED000 | 0x734 | 0x800 | 0x120C00 | INITIALIZED_DATA|READ (0x40000040) | 3.77 |
| .reloc | 0x6EE000 | 0x11CB6 | 0x11E00 | 0x121400 | DISCARDABLE|INITIALIZED_DATA|READ (0x42000040) | 6.55 |

### Compiler / linker hints

- **Microsoft Visual C++ 5.0** (linker 5.0; no Rich header — Rich headers appeared with VC6/1998).
- Embedded strings: `Microsoft Visual C++ Runtime Library`, and PDB path **`G:\tnp\outrage\ORelease\tnp.pdb`** (build tree `G:\tnp\outrage`, "ORelease" config).
- Engine source file names visible in debug/line strings: `Vampire.c`, `Vp_main.c`, `Vp_rend.c`, `dr_draw.c`, `mnu_man.c`, `ovl_man.c`, `seq_man.c`, `Con_man.c`, `cl_event.c`, `cl_stat.c` — direct Vampire-engine module names, high value for the `retrokit modules` rules file.
- **Stripped?** COFF symbol table is empty (objdump: "symbols stripped"). **CORRECTION (2026-11-29, `analysis/coverage.md`):** despite the `F_FILE_LINE_NUMS`/`F_DEBUG` characteristic bits and the debug-directory entries, there are **no usable line-number records** — `NumberOfSymbols=0` and Ghidra's `SourceFileManager` reports 0. The source file names visible in the image come from **embedded assert/error/log strings**, not from debug records, so `retrokit modules` maps only ~80 of 3981 functions. Not packed (no UPX/SteamStub indicators; normal entropy, entry in .text).

### Imports (12 DLLs, 202 names)

`KERNEL32, USER32, GDI32, WINMM, DPLAYX, DDRAW, DINPUT, DSOUND, ADVAPI32, AVIFIL32, MSVFW32, WSOCK32` — DirectDraw/DirectSound/DirectInput/DirectPlayX + AVI playback (AVIFIL32/MSVFW32, matches the game's AVI cutscenes) + Winsock (multiplayer).

---

## 6. Remaining gaps / follow-ups

1. **Env vars are not persistent.** Every shell that runs retrokit needs:
   ```bash
   export JAVA_HOME=/usr/lib/jvm/java-21-openjdk-amd64
   export GHIDRA_INSTALL_DIR=$HOME/tools/ghidra-12.1.4
   export PATH=$HOME/tools/retrokit/.venv/bin:$PATH
   ```
   Next command (optional, user shell rc — not done automatically):
   `echo 'export JAVA_HOME=/usr/lib/jvm/java-21-openjdk-amd64 GHIDRA_INSTALL_DIR=$HOME/tools/ghidra-12.1.4 PATH=$HOME/tools/retrokit/.venv/bin:$PATH' >> ~/.bashrc`
2. **Ghidra 12.2 needs JDK 25.** Pinned to 12.1.4 (java.min=21). To use 12.2 later, install JDK 25 user-local and re-point `GHIDRA_INSTALL_DIR`; re-run `retrokit install-loader` per Ghidra install.
3. **`~/ghidra_scripts/` is stale** (DecompFuncs.java etc. from prior work, written against an older Ghidra). Not used by retrokit (retrokit ships its own 17 scripts inside the venv). Leave alone or archive; do not mix into retrokit scriptPath.
4. **capstone version note:** pip reports 5.0.9 in the venv while `retrokit doctor` prints 5.0.7; cosmetic, both satisfy `capstone>=5`. No action.
5. Nothing was missing for network/deps — all downloads and pip installs succeeded.

**Toolchain is ready.** Next step per PROJECT-SPEC §1.5 (not yet run):
`retrokit info research/bin/tnp_z_extract/tnp.exe` then `retrokit analyze research/bin/tnp_z_extract/tnp.exe -o <workspace dir>`.
