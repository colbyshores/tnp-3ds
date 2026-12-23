# Verification: authoring tools (adversarial)

Reviewer model: **litellm/deepseek-v4.1-flash**, variant **high**.
Date: 2026-12-23
Scope: `tools/assets/src/{assettool,common,image,mipgen,sprclip,seqman,mid2strm,level,bsp,facify,tri}.c`, `vpktool.c` `pack`/`extract`, `tools/assets/README.md`, `research/notes/formats/authoring-tools.md`, `research/notes/formats/ra1.md`.
Method: source review plus ASan/UBSan builds and synthetic hostile inputs. No source files were edited; only this note was written. Shipped packs were not available (not verified against retail data).

Build used for the sanitizer reproductions:

```
gcc -std=c11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -I../../src -o build/assettool_asan src/assettool.c src/*.c ../../src/asset/libasset.a -lm
```

## Findings

### F1 — HIGH — `seq_validate` reads outside the buffer on negative table offsets
**File:** `tools/assets/src/formats.c:416-452` (esp. 435-441), reachable from `seq2txt`, `vpktool validate`, `vpktool validate-dir`.
**Evidence:** `seq_validate` checks `pcOff + pcCount*24 != animOff` and only the *upper* bound `pcOff + pcCount*24 > n` (`:435-438`); it never requires `pcOff >= 0` (nor `sndOff`/`sfdOff >= 0`). With `pcCount > 0` and `pcOff < 0`, `animOff = pcOff + 24*pcCount` can still equal `n`, so the checks pass and the loop at `:440-452` computes `rec = (size_t)pcOff + 24*i`, a huge `size_t`, then calls `rd32s(d + rec + ...)`. On x86-64 the pointer wraps to a negative offset before `d`.
**Concrete failing scenario (verified under ASan):** a 60-byte `.SEQ` with magic `.seq`, version 4, `sndOff=sfdOff=pcOff=-180`, `sndCount=sfdCount=0`, `pcCount=10`, `animOff=60`, `animCount=0`, `animSize=0`:
```
$ ./build/assettool_asan seq2txt crash.SEQ o.txt
==ERROR: AddressSanitizer: heap-buffer-overflow ... READ of size 1
  #2 seq_validate src/formats.c:442   (rd32u formats.c:47)
  0x... is located 180 bytes before 131072-byte region  (file_read buffer)
```
Without ASan the same input silently reads heap memory before the file buffer and reports `precache 0 sfdIndex 0 is outside -1..-1`.
**Fix:** require `sndOff`, `sfdOff`, `pcOff`, `animOff` in `[0, n]` before use; use checked `size_t`/`int64_t` arithmetic (`pcCount > (n - pcOff)/24` etc.) and compare signed offsets, not casts. Also validate `sndOff == 52` (or at least that no table starts before the header) and `pcCount`/`animCount` against the file size before allocating `visited`.

### F2 — HIGH — `vpktool extract` writes outside the output directory (zip-slip), reachable through `pack` itself
**File:** `tools/assets/src/vpktool.c:281-297` (`cmd_extract`), `:632-634` (`collect`), `src/asset/vpk.c:56-70` (`vpk_normalize_name`).
**Evidence:** `cmd_extract` builds `dest = outdir + "/" + e->name`, rewrites every `\` in the entry name to `/`, creates parent directories with `mkdir_p`, and calls `write_out` with no check for `..`, absolute paths, drive prefixes, duplicate names, or symlink traversal. Entry names are arbitrary 55-byte strings in a pack; `pack` also emits them from filesystem names on POSIX, where `\` is an ordinary filename byte (`collect` stores `d_name` verbatim; `vpk_normalize_name` only maps `/`→`\` and uppercases).
**Concrete failing scenario (verified):**
```
$ mkdir -p W/src/a W/out
$ echo evil > 'W/src/a\..\..\pwned.txt'
$ echo real > W/src/a/b.txt; echo hi > W/src/DUP; echo HI > W/src/dup
$ ./build/vpktool pack W/src W/p.vpk
packed 5 file(s) ...
entries include: A\B.TXT, A\..\..\PWNED.TXT, DUP, DUP
$ ./build/vpktool extract W/p.vpk W/out
extracted 5 entries ... 0 failed
$ ls W/          -> PWNED.TXT   (written outside W/out)
```
A hand-crafted pack with `..\..\target` works identically, and `DUP` appears twice (second overwrites first during extraction because both resolve to the same path). Entry names longer than ~1390 bytes are silently truncated by `snprintf(dest, 1400, ...)` (`:281`), possibly writing a different existing file.
**Fix:** reject or sanitize entry names in `extract` (no `..` components, no leading `/` or `\`, no drive prefix, no NUL/control bytes; bound length; reject duplicates), canonicalize/verify the resolved path stays under `outdir`, and open with `openat` + `O_NOFOLLOW` (or `O_CREAT|O_EXCL` for new files) so pre-existing symlinks cannot redirect writes. Apply the same name validation to `pack` and `vpk_writer_add`.

### F3 — HIGH/MEDIUM — `pack` follows symlinks, includes outside files, loops on symlink cycles, and emits colliding names
**File:** `tools/assets/src/vpktool.c:610-635` (`collect` uses `stat`, not `lstat`), `:659` (`qsort` by raw relative path), `:674` (`vpk_writer_add`).
**Evidence / failing scenarios (verified):**
* `ln -s /etc/hostname W/src/link.txt; vpktool pack W/src p.vpk` packs the symlink target as `LINK.TXT` (12 bytes of `/etc/hostname`). `README.md:28-30` says "stores every file below a directory" without saying symlinks are followed, so content outside the tree is silently shipped.
* A directory containing a symlink to its parent (`a/up -> ..`, `a/t.tex`) is walked repeatedly; `pack` recurses until the OS returns `ELOOP` ("Too many levels of symbolic links") and **aborts the whole pack** (exit 1) with a very long path. `validate-dir` (`vpktool.c:473-501`, `stat` + `walk_dir`) visits the same `t.tex` 41 times before failing; with more entries this is exponential work on a small tree.
* Two source names that normalize to the same VPK name (`DUP`/`dup` on a case-sensitive FS, or `a/b.txt` and a literal file named `a\b.txt`) are both written: the pack contains duplicate `DUP` records; `vpk_find` returns the first, extraction writes both to the same path (last wins), and the engine sees ambiguous lookup. `pack` never checks for duplicates after `vpk_normalize_name`.
* `qsort` sorts the *raw* relative path bytes, while stored names are uppercased and slash-converted; e.g. `a0` vs `A_` gives raw order `A_` `<` `a0` but normalized order `A0` `<` `A_`. `README.md:28` says "in name order" without the normalization caveat.
**Fix:** use `lstat` and skip symlinks by default (or require an explicit `--follow-symlinks` with cycle detection via dev/ino set), refuse or warn on cycles; normalize and reject duplicates before writing; sort by normalized entry name; state the symlink/duplicate policy in README.

### F4 — MEDIUM — `-k` is silently ignored when the picture palette equals the game palette
**File:** `tools/assets/src/image.c:310-321` (`image_to_palette`), README:44-47 and `assettool.c:35-50`.
**Evidence:** for an indexed image, `if (keep || memcmp(im->pal, pal, PAL_BYTES) == 0) return 0;` returns before the loop that maps `rgb == key` to index 0. The normal authoring case (an indexed BMP/PCX already using `VAMPIRE.PAL`, with a key colour to make transparent) therefore ignores `-k` entirely. With `--keep` + foreign palette the function also returns without updating `im->pal` to the supplied game palette, so `mipgen` later averages indices using a different palette than their colours.
**Concrete failing scenario (verified):** 8×8 8-bit BMP whose palette is `game.pal` and whose pixels are index 1 (colour `000000`); `assettool mipgen -p game.pal -k 000000 key.bmp key.tex` leaves mip 0 bytes `[1,1,1,1]` (index 1) instead of 0. With a foreign palette the same colour is mapped to 0.
**Fix:** apply the key mapping even when palettes are equal (e.g. only skip the nearest-colour loop when equal, but still zero indices whose palette entry matches the key), and when `--keep` is used with a supplied `-p` decide/document whether the palette is left foreign; update `im->pal` consistently.

### F5 — MEDIUM — The SFD round-trip evidence does not exercise the clip-description parser or trimming
**File:** `tools/assets/src/assettool.c:435-471` (`verify_sfd`), README:68, 62-75.
**Evidence:** `verify_sfd` calls `sfd_decode` → `sfd_to_script` → `image_encode_bmp` → `image_decode` → `sfd_add(..., trim=0)` by manually scanning the generated text for `frame` lines (`:449-463`). It never calls `sfd_from_script` (so the tokenizer, `image "name"` resolution/relative path joining, `notrim` handling, error paths and `marked` are untested), ignores the generated `image` line, and always passes `trim=0`. The "trimmed as SPRCLIP would" counter only calls `sfd_add(trim=1)` and checks whether the resulting w/h equals the input box — it does not verify the trimmed pixels/origin, and frames that *would* be trimmed are not round-tripped. README:68 "SFD through sheet + clip description 650/650 identical" therefore overstates what was run.
**Fix:** run the actual `sfd_from_script` path on the generated script (with palette and directory argument), and test the `trim=1` path by re-encoding trimmed frames and comparing the expected SFD; report the `trim=0` and clip-parser results separately.

### F6 — MEDIUM — Same-author inverse round-trips cannot prove semantic correctness; several claims are only parse-level
**File:** `tools/assets/src/assettool.c:473-554` (`cmd_verify`), `tests/engine_check.c:60-110`, README:62-75, 172-218.
**Evidence / which checks can pass if a tool is wrong:**
* **TEX** (`verify` `V_TEXC`): `tex_open`/`tex_build` only prove the 20-byte container offsets are self-consistent and mip payloads copy verbatim; `mipgen`'s averaging is not round-tripped; `V_TEXM` only prints a texel-equality percentage (94.06 %), and the README itself calls the palette explanation a guess. Any wrong offset ownership or wrong mip dimensions shared by writer and reader would still be byte-identical if the input file uses the same convention; non-square mip ordering is not separately tested.
* **SFD through BMP** (see F5): both sides of the BMP encode/decode and `sfd_add`/`sfd_encode` are the same author. `image_to_palette(&back, pal, 0, -1)` short-circuits on equal palettes (`image.c:313`), so palette remapping is not exercised at all here. A consistently wrong channel order/orientation in `image_encode_bmp`/`image_decode` would cancel. No engine *render* or SPRCLIP `marked`/trim comparison is done.
* **VBM through `.ra3`+`.rb3`**: `vbm_decode` → `ra3_encode` → `ra3_decode` → `vbm_encode` byte compare proves the text model is a bijection over the fields, but a shared misreading of a field (e.g. which flag bit means FLOOR/DISAGREE, box units, sign/orientation of UV/lightmap axes, `nDimmers` sign, name padding byte) cancels out and still compares equal. The engine check only calls `Map_Load`/`Map_Validate`, which is structural.
* **SEQ**: the only shipped file is `ANIMS.SEQ` (1/1); text round-trip exercises names/refs/chain shape but not gameplay fields beyond preserving bytes; see F7 for a class of valid files the text form rejects.
* **MDS**: `mds_to_midi` discards event stream ids, block boundaries, `blockmax`, and regenerates the third byte of one-byte messages (`mid2strm.c:249-260`); it cannot round-trip arbitrary MDS. The 21/21 result only shows the shipped files conform to the model; the note admits the later-tempo stream-id is an assumption.
* **Engine loads** (`engine_check.c`): TEX checks `Tex_GetMips`; SFD checks frames load; SEQ only counts animations/frames/sounds; MDS `Mds_Scan` counts notes/bad events; VBM `Map_Validate` is structural. None validates visual output, UV/lightmap correctness, animation ordering, or audio timing. The README's "the same packs through the engine's readers" is therefore a parse/load check, not proof the content looks or plays right.
**Fix:** add independent oracles where available (original tool output for `DEMO1`, a hand-checked small level, external decoders, rendered/pixel comparisons), and rewrite README:62-75 to name exactly what each check proves and which are inverse-pair-only.

### F7 — MEDIUM — `seq2txt` rejects a valid one-shot chain ending in `next == 0`; validator and README explicitly allow it
**File:** `tools/assets/src/formats.c:487-503` (`if (next < 1) one_shots++`), `tools/assets/src/seqman.c:106-114`, README:244-257.
**Evidence:** `seq_validate` treats `next < 1` (both `-1` and `0`) as terminating a one-shot chain, matching the README ("the engine's own test is `if (next < 1) break;`"). `seq_text` instead only accepts `at == -1 || at == start`; for an animation starting at frame > 0 whose last frame has `next == 0`, `at=0 != -1` and `!= start`, so `seq2txt` fails "continues at frame 0; the text form holds only 'once' and 'loop'". For `start == 0`, `next == 0` is instead labelled `loop` (`at == start`) and re-encoded as a ring, even though the runtime/validator classify it as one-shot.
**Concrete failing scenario (verified):** 2-frame synthetic v4 `.SEQ`, anim "a" start 0 `next=-1`, anim "b" start 1 `next=0` (partition valid): `vpktool validate-dir` prints `PASS ... 2 animations (2 one-shot, 0 looping), partition 2/2 frames visited exactly once`; `assettool seq2txt` exits 1 with `animation "b" continues at frame 0`.
**Fix:** in `seq_text`, treat `at == 0` (or any `at < 1`) that is not a loop-back to a start > 0 as `once`; only emit `loop` when `start > 0 && at == start`. If the text form cannot represent some valid chain shape (e.g. a tail merging into another chain — validator rejects that anyway), document it and make the validator and converter agree.

### F8 — MEDIUM — Writer accepts silent 32-bit size overflow and emits zero-length entries despite README's "empty input is refused"
**File:** `tools/assets/src/vpk.c:363-395` (`vpk_writer_add`), README:231-232, 28; `vpktool.c:646-692`.
**Evidence:** `e.filepos = (int32_t)(VPK_HEADER_SIZE + w->total_bytes)` and `e.filelen = (int32_t)stored` (`vpk.c:384-385`) truncate with no check; `w->total_bytes` is `uint32_t` and wraps. Packing files whose total exceeds 2 GiB (or one file >2 GiB) succeeds and writes a header/index that `vpk_open` will reject or misread (`filepos`/`filelen` negative or pointing into the wrong region). Also, `vpk_writer_add` only attempts compression when `len > 0`, then stores any length; `pack` happily packed an empty `EMPTY.TXT` as `len=0 ulen=0` (`list` verified). README:231 says "An empty input is refused rather than emitted: the original codec cannot round-trip a zero-length stream", which is not what the writer/pack does (the zero-length entry is emitted; only the RLE compressor is bypassed).
**Fix:** reject total/entry sizes above `INT32_MAX` (or implement a large-pack format with explicit limits and an error), and either refuse zero-length files in `pack`/`vpk_writer_add` or document that they are stored (and verify the engine accepts them).

### F9 — LOW/MEDIUM — Text injection into `.ra3` from unvalidated VBM names
**File:** `tools/assets/src/level.c:35-40, 53-55` (`bad_name` checks only NUL/non-empty), `:380`, `:446-450`, `:488-490`; `vpktool` validators.
**Evidence:** `level_check` does not reject quotes, newlines or control characters in texture names; dimmer names are not checked at all (`bad_name` only runs for `lv->tex`). `ra3_encode` writes texture names and dimmer names inside `"..."` with `%s` (`:380`, `:449`) without the quote/newline check it applies to actor key/value at `:488`. A VBM with a 31-byte texture name containing a newline or a quote produces a `.ra3` whose text parses as different tables/rows (or arbitrary injected records). `vbm_validate` accepts such names. This is not memory-unsafe in the tool, but it breaks the round-trip and can alter the generated level text.
**Fix:** validate names before encoding (reject characters `"`/`\r`/`\n`/control, enforce the documented character set for textures/dimmers/actors) both in `vbm_validate` and in `level_check`/`ra3_encode`.

### F10 — LOW/MEDIUM — FACIFY degenerate/sliver faces and inconsistent tolerances; T-junction closure is only same-plane
**File:** `tools/assets/src/facify.c:221-266` (`emit_face`), `:212-217` (`tidy`), `:626-668` (`close_edges`), `:87-110` (`weld`), `src/geom.h:6` (`EPS_WORLD 1.0`); `src/bsp.c:440-475` (`clip`).
**Evidence:**
* `emit_face` stores the polygon if `n >= 3`; it never calls an area/edge-length test (unlike `bsp`'s `is_bad`). `tidy` removes only consecutive equal welded vertices. A light-grid cut (`q` from clipping at `GRID` intervals, `depth` up to 24) can produce collinear or near-zero-area slivers; they are written to the VBM as faces without any `level_check` geometry check.
* In `bsp.c:466-474`, `clip` returns `good ? n-2 : 0` with `good |= !is_bad(out[i].c)`: if one of the two triangle parts is degenerate and the other is good, **both** are returned and inserted into the tree (`split_node:556-566`). The degenerate part is never re-filtered.
* `close_edges` groups candidate vertices by `(plane, ent)` and only inserts a vertex if it is within `EDGE_TOL = 0.01` of the edge; welding (`weld`) merges points within `EPS_WORLD = 1.0`, and plane classification uses a 1.0-unit slab. Vertices from an adjacent face on a different plane are never considered, so non-coplanar T-junctions remain; and a vertex 0.5 units off an edge (inside weld tolerance) is not inserted. `clip` retains vertices with `|d| <= EPS_WORLD` on *both* sides (`bsp.c:447`), so the two clipped pieces overlap in a 1-unit slab around every cut.
**Fix:** reject clipped parts individually by area/min-edge/perimeter; drop/de-collinearise corners in `tidy`; either widen/close edges globally (including across planes) or document the crack/T-junction limitation; use a consistent epsilon pair (weld vs edge-test) and check for overlapping clipped polygons.

### F11 — LOW — Quadratic CPU and signed-overflow UB in path/validator edge cases
**File:** `tools/assets/src/bsp.c:299-326` (`smooth_normals`), `:125` (`read_faces` index subtraction); `formats.c:139` (`4 + 4 * count`), `:310` (`42 + 5*nV + 3*nV*nD`); `src/vpktool.c`/`src/level.c` other casts.
**Evidence:** `smooth_normals` sorts 3·ntri corners by x and, for each corner, scans outward while `|r[j].x - r[i].x| <= 1.0`. A hostile `.ra1` with many coplanar vertical triangles (all corner x equal, up to `TRI_MAX = 1,000,000`) makes this O(n²) ≈ 10^12 distance checks → practical hang. `read_faces:125` computes `v[j] - first` in `int` after only checking `v[j] < first`; extreme table values (`first = INT32_MIN`, `v[j] = INT32_MAX`) signed-overflow (UBSan), although the subsequent row bounds check still limits memory reads. `sfd_validate:139` `4 + 4 * count` and `vbm_validate:310` `3 * nV * nD` overflow signed `int` for files above ~2 GiB (theoretical on 64-bit, UB under UBSan if such files are supplied).
**Fix:** cap/bucket the smoothing-group neighbour scan (hash on quantized x or limit group size), do index subtraction in `int64_t`/`size_t`, and cast size arithmetic to `size_t`/`int64_t` before multiplying.

### F12 — LOW — MIDI/MDS losses, loose parsers, and undisclosed original options
**File:** `tools/assets/src/mid2strm.c:119-125`, `:153-154`, `:249-260`; `src/facify.c:720`, `:746`; `src/level.c:595`; README:122-125, 143-153; `research/notes/mtools-findings.md:75-99`.
**Evidence:**
* MIDI format 2 and SMPTE division are rejected (`fmt > 1`, `div & 0x8000`), which is consistent with README's "format 0 and 1 ... ticks-per-quarter" though the error text is the only place saying format 2 is unsupported; task point (5) is therefore a documented limitation, not a silent failure.
* Meta events other than tempo (0x51) and end-of-track (0x2f) are dropped silently and **not counted** (`mid2strm.c:107-125` only increments `dropped_sysex` when `type < 0`, i.e. SysEx; text/time-signature/key-signature/track-name events are `type >= 0` and fall through). README only says "SysEx is left out ... and counted".
* `mds_to_midi` never preserves event stream ids, block boundaries/`blockmax`, and for one-byte messages emits only two bytes (`:257-260`), regenerating the third byte through `mid2strm`'s `stale` rule; arbitrary MDS (nonzero id, nonzero stale byte, different block split) does not round-trip. `stale` in `convert` is also shared across tracks (`:74`, `:101`), so format-1 merging can carry a third byte from another track — consistent with the comment's claim about the original but unverified against a second oracle.
* `read_vec`/`read_light`/`level_actors` use `sscanf("%f %f %f", ...)`/`sscanf("%f %f", ...)` without checking trailing characters (`facify.c:720,746`, `level.c:595`); `"1 2 3 junk"` is accepted. `read_light`'s attenuation parser likewise accepts extras.
* Original FACIFY options (from `mtools-findings.md` §2.3: `-i -c -l -L -s -o -m -x`) — README:150 lists `-o`, `-s`, `-m`, `-c` as absent and `-i`/`-l`/`-L` as present, but does not mention `-x` ("light multiplier"). If `-f` is intended as its replacement (README:135 calls it brightness), that mapping is undocumented; otherwise an original option is missing without disclosure.
* `research/notes/formats/ra1.md:42-43` says "A level needs an actor whose `actortype` is `startspot`"; neither `bsp` nor `facify` checks for one (grep shows no `startspot` in `src/`), so a level without a start is accepted. `ra1.md:16` says keys/values hold at most 31 characters; `bsp` does not enforce that on world/polyentity keys (only face texture length is checked at `bsp.c:137`), relying on `facify`'s 31-char check later.
* `assettool verify` accepts `-p` and `-v` but the usage line (`assettool.c:48`) only shows `[-v]` and README never mentions the subcommand/`-p`.
**Fix:** count and report all dropped meta events; document format-2/SMPTE rejection and the exact MDS round-trip limits; tighten `sscanf` with `%n`/full-consumption checks; add `-x` (or document `-f` equivalence); enforce `startspot` only if intended as an error (or soften ra1.md); list verify options.

### F13 — LOW — Other documentation/edge mismatches
**File:** `tools/assets/src/image.c`, `src/sprclip.c`, `src/assettool.c`, README.
**Evidence:**
* `sfd2img` refuses a valid SFD containing a 0×0 frame: `sfd_validate` allows `w==0 || h==0` (`formats.c:155-164`), `sfd_decode` allocates a 1-byte buffer and copies 0 bytes, then `sfd_to_script` errors "frame %d is empty ... has no place on a sheet" (`sprclip.c:247-248`). A validator-PASS file is not convertible.
* `sfd_from_script` silently truncates the image name to 1000/190 chars via `snprintf` (`sprclip.c:183`) and joins relative paths with the clip directory without rejecting `..` or absolute paths (`:182-184`); unlike F2 this is input supplied by the level author, but it can load an unintended file or read outside the clip's directory.
* `sfd_add_marked` returns after the first box (`sprclip.c:114-117`); a sheet image with several marked boxes yields only one frame (unless the original `marked` contract is one box per image — not stated in README:101-103).
* README:152-153 says texture vectors are written at unit length and marked `bad`, and `.ra3` carries only what BSPBIN reads; verified in code (`level.c:395-401`) but note `ra3_decode` accepts a `texture_systems` table with `bad=0` requiring unit vectors (`level.c:671-672`) while the encoder always writes `bad=1`, so the decode path for non-bad normalisation is never exercised by round-trips.
* PCX writer writes `w` and `h` into the hdpi/vdpi header slots (`image.c:402-403`), not the standard DPI values; its own decoder ignores them, but another PCX reader may display odd DPI metadata. Low.
**Fix:** align `sfd_validate` with `sfd_to_script` (either reject 0-size frames in validator or make the sheet layout handle them), reject/limit path components and truncation in clip scripts, document/implement multi-box `marked` if required, and write sane PCX DPI fields.

## Verdict
**Not sound for hostile/untrusted input or as a security boundary.** Confirmed: a heap out-of-bounds read in the `.SEQ` validator on a 60-byte crafted file (F1); path traversal in `extract` that `pack` itself can produce from a POSIX filename, plus symlink following and duplicate names (F2/F3); a real functional bug where `-k` is ignored for game-palette images (F4); a validator/converter disagreement on valid `next==0` chains (F7). The retail round-trip evidence is real but narrower than README states: same-author inverse checks, parse-level engine checks, and an SFD check that never runs the clip-description parser or trim (F5/F6). For trusted authoring inputs (fresh `.ra1`/BMP/PCX within limits) the code is mostly careful (bounds-checked image decoders, arena allocation checks, explicit arithmetic in most faces), but the findings above should be fixed and documented before the "done"/"verified" claims are relied upon.

## What I did NOT verify
* No shipped `TNP.VPK`/`MAPS.VPK` or `DEMO1.RA1`/`DEMO1.VBM` were available; all reproductions used synthetic files. I did not run `make verify`, `make assets`, `make demo`, or `make author` against retail data or the engine binary.
* The 196 `test_author` checks (and the ASan unit run) pass; my additional ASan test covered the `.SEQ` crash and targeted smoke tests for images/PCX, `-k`, pack/extract, symlink loops, `zero.SEQ`. I did not exhaustively fuzz every parser with independent random/mutation inputs (the in-tree `test_author` fuzz uses single-source generated files; a random byte mutator on all entry points could find more).
* I did not inspect or audit `src/asset/vpk.c` RLE codec/writer in depth beyond the calls made from `vpk.c`, nor compress/decompress adversarial streams (only `vpk.c` range checks/`vpk_read_blob` paths by reading). I did not test the engine readers beyond `tests/engine_check.c` reading, and did not render/play anything.
* I did not test 32-bit builds/Windows (`SIZE_MAX`/`long` overflow paths), files >2 GiB (F8/F11 are reasoned from code), or the `--mip1..3`/`tex2img`/`sfd2img` image round trips under ASan beyond the smoke test.
* I did not verify original binary behavior for BSP/FACIFY/SPRCLIP/MID2STRM beyond what the checked-in notes claim; the `-x` option and `marked` multi-box question are flagged from notes/code, not re-derived by disassembly or by running the originals.
* I did not verify performance of large maps (`smooth_normals` quadratic case) with a real generator; the claim is based on reading the loop bounds.

## Resolution (2026-12-23, by the author of the tools)

Every finding was checked against the code first; F1 to F4 and F7 were also
reproduced with the committed build. "Test" names what now fails if the fix is taken
out: A = `tests/test_author.c`, P = `tests/run_pack_tests.sh`. Both run in
`make test` and, with the sanitizers, in `make asan`. For the entries marked (m)
the fix was removed from a copy and the test did fail.

| # | Holds? | Outcome | Test |
| --- | --- | --- | --- |
| F1 | Yes | `seq_validate` requires all four table offsets between 52 and the file size before use. Same pattern in the others: `sfd_validate` and `vbm_validate` had `int` size arithmetic that only a file over 2 GB could overflow, now 64-bit, and `vbm_validate` accepted a negative light-map texture index, now refused. `tex_validate` and `rpc_validate` need no change. The engine's reader has a related fault, see below. | A, five sets of offsets that add up (m, under ASan) |
| F2 | Yes | New `src/safepath.c`. Entry names are checked, equal names after case folding are refused, and each directory is opened without following links. An existing file is replaced, so a hard link is not written through either. The remark on silent truncation of long names does not apply: the reader stops names at 55 bytes, so only a very long output directory could have reached the limit; that buffer is gone. | P, 15 entries of which 11 are refused (m); A, 25 names |
| F3 | Yes | `pack` and `validate-dir` use `lstat` and skip links with a message. `pack` refuses backslashes, equal names, and a file named like a directory, and sorts by stored name. | P (m) |
| F4 | Yes, first part | The key colour now counts with equal palettes and with `--keep`. The second part does not hold: `mipgen` averages with the palette given by `-p` (`cmd_mipgen` passes `pal`, not `im->pal`, to `tex_build`), which is the one the indices will be shown with. | A, three cases (m) |
| F5 | Yes | `verify` now runs `sfd_from_script` on the generated description, image line included: 650/650. It then removes `notrim` and checks the trimmed frames on their pixels: 6730/6730. | `make verify` |
| F6 | Yes, as to the claims | README has a table of what each check shows and does not show. One point does not hold: "TEX, mip 0 alone" compares with the original tool's output and is no inverse pair. BMP, PCX and TGA were checked once against Pillow, 378 of 378 equal. | - |
| F7 | Yes | Text form `once 0`. The shipped `-NIL-` now reads `once 0` instead of `loop`, and `loop` on the first animation is an error, because the engine would play it once. | A (m) |
| F8 | Yes, except the README line | `vpk_writer_add` refuses what would pass 2 GB, index included. `pack` refuses empty files. The README sentence was about the compressor, which does refuse them; it now says so. `repack` keeps an empty entry. | A (m), P (m) |
| F9 | Yes | `level_check` refuses quotes and control characters in texture, dimmer, key and value strings, so decoder and both writers do. `bsp` had the same hole towards `.ra2`, with a tab in a texture name or a quote in a key; closed too. | A (m) |
| F10 | Partly | *Overlap of clipped pieces*: does not hold. A corner within 1 unit of the plane becomes a corner of both parts, so they share an edge. 30 random triangles cut more than 100 times keep their total area within 0.01 %, now a test, and `DEMO1` comes out at 121,504,093 square units against the original's 121,504,697. *Thin clipped part kept*: intended, since dropping it opens a hole. *Finished slivers*: `DEMO1` gives no face under 1 square unit (the original's file has one of area 0), but faces under 0.1 are now dropped. *Edge gaps between planes and the 0.01 unit limit*: true, taken from the original, now disclosed. | A |
| F11 | Yes | The corner search uses a hash of one-unit cells; the index subtraction is 64-bit. Other searches (planes, nodes) stay quadratic, as in the original; disclosed. | A for the subtraction (UBSan); none for the speed |
| F12 | Mostly | Dropped text and signature events are counted. Vectors must be exactly as many numbers as needed. Format 2, SMPTE and the `strm2mid` losses are in the README, `-p` is in the usage text, and `ra1.md` no longer calls the start spot a rule of the compiler. *`-x`*: does not hold. FACIFY's option is `-f` (`facify.cpp`, `main`, `argv[i][1]=='f'`); `mtools-findings.md` section 2.3 is wrong. *Leftover byte across tracks*: open, now stated in the note. | A (m for the count) |
| F13 | Mostly | Empty frames go through `sfd2img` and back. A long image path is an error. "One box per picture" is documented. The path for vectors not marked `bad` is tested with scaled vectors. *Paths with `..` in a clip description*: left alone, it is the user's own file. *PCX resolution fields*: left alone, MIPGEN writes width and height there too (`MIPGEN.POC`, `WritePCXfile`). | A (m for the empty rectangle and the vectors) |

After the changes, `TC/TNP.VPK` and `TC/MAPS.VPK` give the previous results: 1033/1033
TEX (213 from mip 0 alone), 650/650 SFD, 1/1 SEQ, 21/21 MDS, 23/23 VBM. Both extract
completely (2169 and 23 entries, none refused) and repack byte for byte.

### Open: the engine's own `.SEQ` reader

`src/engine/seq/seq.c`, `Seq_Init`, was not changed. It refuses table offsets below
the header but never compares them with the file size:

- `sndOff`, `sfdOff`, `frameOff`: the name loops run to `base + sfdOff` and
  `base + frameOff`, both unchecked. A one-sound file with offsets of 1 MB crashes in
  `Seq_Init`.
- `frameOff + 24 * frameCount`: only `24 * frameCount` is compared with the size. The
  comment "Bounds already checked above" at the frame table is not true. The file
  loads, and `Seq_FrameAt(0)` then reads outside it.

`make repro-engine-seq` in `tools/assets` builds both files and runs the reader under
AddressSanitizer; both end in a report. A check that every offset is at most `size`,
and that `frameCount <= (size - frameOff) / 24`, closes both. The shipped file is not
affected. It takes a crafted pack to trigger.

Coordinator, 2026-12-23: the engine's own `.SEQ` loader had the F1 fault as well (reported by the
drafter). `Seq_Init` now requires every table to lie inside the file and in order; both files made by
`make repro-engine-seq` are refused, and the shipped one loads. The folder escape of F2 was repeated
by hand after the fix, through `pack` and with a patched pack: both refused, nothing written.
