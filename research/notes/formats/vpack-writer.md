# VPACK writer behaviour — `VPACK.CPP` v2.2

Source under analysis: `research/sources/vpacksrc/VPACK.CPP` (1085 lines).
`research/sources/rtsource/vpack/vpack.cpp` is **byte-identical** (verified by
comparison), so line numbers below apply to both.

Binary confirmation: `research/sources/mtools/VPACK.EXE` contains the banner
`Version 2.2 (c) 1997 Raven Software Corp.`, the help text verbatim from
`VPACK.CPP:932-953`, the default-title literal `Pack File` (`VPACK.CPP:1047`), the
codec type names `Stored ` / `Deflate` (`VPACK.CPP:111`), and PDB
`D:\projects\ravtools\vpack\Release\vpack.pdb`. **`VPACK.EXE` is this source.**
Confidence: confirmed.

This note documents **writer behaviour**. For the on-disk format table see
`vpk.md`; for byte-level validation against the shipped archives see
`validation.md`. Where this note contradicts an earlier note, the contradiction is
called out explicitly.

---

## 1. Structures as compiled

```c
#define MAXNAME 55                     /* VPACK.CPP:24 */
#define VPK_VERSION 1                  /* VPACK.CPP:33 */

typedef struct {                       /* VPACK.CPP:37-46 — sizeof == 48 */
    char         title[34];            /* off  0 */
    char         oneahex;              /* off 34 — 0x1A */
    char         marker[3];            /* off 35 — "VPK" */
    char         versionMajor;         /* off 38 */
    char         compression;          /* off 39 */
    unsigned int packDirPos;           /* off 40 — 4-byte aligned */
    unsigned int packDirLen;           /* off 44 */
} packheader_t;

typedef struct {                       /* VPACK.CPP:48-54 — sizeof == 64 */
    char name[MAXNAME];                /* off  0 — 55 B */
    char compresstype;                 /* off 55 */
    int  filepos;                      /* off 56 — 4-byte aligned */
    int  filelen;                      /* off 60 */
} packindex_t;
```

**`sizeof(packheader_t)` is 48, not 44.** The two `unsigned int` members force
4-byte alignment, inserting 2 implicit pad bytes between `compression` (off 39) and
`packDirPos` (off 40). Likewise `packindex_t` inserts 0 pad bytes only because
`55 + 1 = 56` is already aligned.

Empirical proof from the shipped archives (writer formula is
`packDirPos = totalBytes + sizeof(packheader_t)`, `VPACK.CPP:568`):

| archive | entries | `packDirPos` | `Σ filelen` | `packDirPos − Σ filelen` |
|---|---|---|---|---|
| `TNP.VPK` | 2169 | 31 133 998 | 31 133 950 | **48** |
| `MAPS.VPK` | 23 | 48 110 878 | 48 110 830 | **48** |

Confidence: **confirmed**. A reader that assumes 44 will mis-locate the index by
4 bytes and read garbage.

---

## 2. Write sequence

`CPackManager::Archive` (`VPACK.CPP:511-572`):

1. `strcat(packName,".VPK"); strupr(packName);` — output name is the **uppercased**
   last path component of the game path plus `.VPK` (`VPACK.CPP:517-518`, name
   derived by `GetGameName`, `VPACK.CPP:956-967`).
2. If `-v`: a dry-run `ArcScan(..., packIt=false, ...)` computes the projected size
   and prompts `Do you wish to continue? (Y/n):` (`VPACK.CPP:522-539`).
3. `remove(packName)` — silently deletes a pre-existing pack (`VPACK.CPP:544`).
4. Fill a **stack** `packheader_t header` (`VPACK.CPP:514`) with title/`0x1A`/`"VPK"`/
   `versionMajor = 1`/`compression` (`VPACK.CPP:546-555`).
5. `fopen(packName,"wb")` then `M_SafeWrite(&header, sizeof(packheader_t), 1, pfile)`
   — a **stub header** whose `packDirPos`/`packDirLen` are still uninitialised
   (`VPACK.CPP:557-559`).
6. `InitFile()` then `ArcScan(gamePath, true, subPath, mask)` streams every payload
   back-to-back (`VPACK.CPP:562-564`).
7. `M_SafeWrite(index, sizeof(packindex_t), totalFiles, pfile)` appends the index
   (`VPACK.CPP:566`).
8. `packDirPos = totalBytes + sizeof(packheader_t)`;
   `packDirLen = totalFiles * sizeof(packindex_t)`;
   `fseek(pfile,0,SEEK_SET)`; rewrite the header (`VPACK.CPP:568-571`).

Consequences:
- **No alignment or padding of any kind.** Payloads are contiguous `fwrite` calls
  (`VPACK.CPP:428`, `438`, `453`) and `filepos = ftell(pfile)` (`VPACK.CPP:409`).
  Proven: `max(filepos + filelen) == packDirPos` exactly for both archives
  (31 133 998 and 48 110 878). Confidence: confirmed.
- `packDirPos` is **recomputed from a running sum**, not read back with `ftell`
  (`VPACK.CPP:568`). It happens to be correct because nothing pads, but it is a
  fragile formulation — any future padding silently corrupts the archive.
- The stub header at step 5 means a VPACK run that **crashes mid-archive leaves a
  file with a valid 48-byte header containing uninitialised `packDirPos`/
  `packDirLen`**. A reader should sanity-check `packDirPos + packDirLen == filesize`
  before trusting the index. Both shipped archives satisfy this
  (31 272 814 and 48 112 350 bytes respectively). Confidence: confirmed for the
  shipped files; the crash behaviour is **probable** (static reading).

---

## 3. Directory traversal and index names

`CPackManager::ArcScan` (`VPACK.CPP:352-485`):

- **Files first, then subdirectories.** The current directory's non-directory
  entries are emitted in one pass (`VPACK.CPP:366-462`); only afterwards is the
  directory re-scanned with mask `*.*` and each subdirectory recursed
  (`VPACK.CPP:464-484`), skipping `.` and `..`.
- Subdirectory paths are accumulated with a **backslash** separator:
  `strcat(dupSubPath, sFile.name); strcat(dupSubPath, "\\");`
  (`VPACK.CPP:476-478`), and the index name is `subPath + filename`
  (`VPACK.CPP:404-405`).
- Names are **uppercased** by `strupr(index[currentFile].name)` (`VPACK.CPP:408`).
- Overflow guards: `assert(strlen(...) < MAXNAME)` (`VPACK.CPP:406`) and
  `name[MAXNAME-1] = 0` (`VPACK.CPP:407`, "insurance"). In a release build the
  `assert` is compiled out, so a path of ≥55 characters would `strcat` past the
  55-byte `name` field before the truncation line runs — a **latent buffer overflow**
  in the index entry. Confidence: probable (static reading). Not reachable with the
  shipped data: the longest index name in `TNP.VPK` is **25 characters**
  (`STATBAR\MAPS\CATHEDRL.SFD`), well under 55. Note that name contains **two**
  `\` separators, confirming multi-level recursion works and is exercised.
- Because the mask is applied per-directory and defaults to `*.*`
  (`VPACK.CPP:1076-1081`), `-o Mask` filters **file names only**, never directories.
- **Index order is therefore depth-last per directory**: shallow files, then each
  subtree in `findfirst`/`findnext` (DOS-directory, effectively creation) order.
  This ordering is load-bearing for extraction: `ExtractFile` creates only **one**
  directory level with `_mkdir(path)` (`VPACK.CPP:607-626`), so parents must already
  exist. The writer's shallow-before-deep order guarantees that. A re-implementing
  packer that sorts the index alphabetically would break `VPACK -x`.
  Confidence: probable (mechanism confirmed in source; ordering consequence is
  static reasoning).

---

## 4. Compression policy

### 4.1 Which files are compressed

Hardcoded extension allowlist — **only `.SFD` and `.TEX`**:

```c
if ((compressing) &&
    ((M_IsFileExtension(sFile.name, "SFD")) ||
     (M_IsFileExtension(sFile.name, "TEX"))))      /* VPACK.CPP:410-412 */
```

(the same test appears in the `-v` dry run at `VPACK.CPP:373-375`).
`M_IsFileExtension` is a case-insensitive `strrchr('.')` compare
(`VPACK.CPP:193-199`).

Empirical confirmation against `TNP.VPK` (2169 entries), census of
`compresstype` by extension:

| ext | stored (`ct=0`) | RLE (`ct=1`) |
|---|---|---|
| `TEX` | 443 | **590** |
| `SFD` | 56 | **594** |
| `WAV` | 427 | 0 |
| `MDS` | 21 | 0 |
| `TXT` | 14 | 0 |
| `TBL` | 13 | 0 |
| `LMP` | 3 | 0 |
| `RPC` | 2 | 0 |
| `AVI`, `CFG`, `PAL`, `SEQ`, `ME`, (none) | 1 each | 0 |

`590 + 594 = 1184` compressed entries, and **no other extension is ever
compressed**. The two archives are disjoint by type: `TNP.VPK` holds the 2169
entries above, `MAPS.VPK` holds **23 entries, all `.VBM`**, and therefore has
`0/23` compressed — the allowlist never matches. Confidence: **confirmed**.

### 4.2 The >25 % acceptance gate

Each allowlisted file is **trial-compressed with `output == NULL`** to measure the
result, and only then really compressed:

```c
compSize = compMan.Compress(ibuffer, NULL, sFile.size, false);
if ((100-(compSize*100/(int)sFile.size)) > 25)   /* VPACK.CPP:420-421 */
    … Deflating …  compresstype = 1, filelen = compSize   /* :423-432 */
else
    … Storing …    compresstype = 0, filelen = sFile.size /* :436-441 */
```

Strictly greater than 25 %, integer arithmetic. Everything else in the tree takes
the unconditional store path (`VPACK.CPP:444-457`). This explains the 443 stored
`.TEX` and 56 stored `.SFD` entries: they are not special types, they simply failed
the gate. Confidence: **confirmed** (writer + census agree).

Note the whole file is read into memory three times over in the compressed path
(`M_SafeRead` at `:417`, again implicitly at `:425` reusing `ibuffer`); there is no
streaming. Large assets are bounded only by available RAM.

### 4.3 Header flag vs per-entry flag

`header.compression` is a **global switch** set from `-n`
(`VPACK.CPP:552-555`, `1032-1035`): `1` = compression enabled, `0` = disabled.
`packindex_t.compresstype` is the **per-file** flag and is the only one that matters
when reading (`VPACK.CPP:431`, `440`, `455`; consumed at `VPACK.CPP:587`, `714`).
A reader must branch on `compresstype`, using `header.compression` only to know
whether compression was *permitted*. Both shipped archives have
`header.compression == 1`. Confidence: confirmed.

---

## 5. The codec — a sentinel RLE, **not** DEFLATE

`CCompressor::Compress` (`VPACK.CPP:770-863`) / `Decompress` (`VPACK.CPP:865-912`).
The display name `"Deflate"` in `CTypeNames[]` (`VPACK.CPP:111`) is a **misnomer** —
this is run-length encoding with a chosen escape byte, unrelated to zlib/DEFLATE.
Confidence: confirmed (algorithm is fully readable).

### 5.1 Container

| off | size | field |
|---|---|---|
| 0 | 1 | `sentinel` — escape value, always `0..7` |
| 1 | 1 | format marker, always `1` |
| 2 | 4 | `dword` **uncompressed** size |
| 6 | … | tokens |
| last | 1 | terminator `0x97` |

Written at `VPACK.CPP:782-790`; terminator at `VPACK.CPP:858`; validated at
`VPACK.CPP:873-877` and `907`.

### 5.2 Sentinel selection

`ChooseSentinel` (`VPACK.CPP:736-765`) histograms all input bytes into 8 buckets by
top 3 bits (`(*ptr)>>5`) and returns the **least-populated bucket index**. The
escape token is then `(sentinel << 5) | count`, so the sentinel bucket is the value
range least likely to appear as a literal.

### 5.3 Tokens

- **Run**: `(sentinel<<5) | count` followed by the repeated byte, `count` 1..31.
  Runs longer than 31 are split (`VPACK.CPP:798-807`).
- **Literal**: the raw byte.
- A run of length 1 is emitted as a literal **unless** the value's top 3 bits equal
  the sentinel, in which case it must be escaped (`VPACK.CPP:812-813`, `836-837`).
  This is what makes the stream unambiguous.

### 5.4 Decoder contract

`Decompress` with `writeOutput == false` returns the stored uncompressed size
(`VPACK.CPP:878-881`) — this is how `List` reports ratios (`VPACK.CPP:716-726`) and
how `ExtractFile` sizes its output buffer (`VPACK.CPP:593-597`). With
`writeOutput == true` it decodes until exactly `oSize` bytes are produced, then
requires `input[n] == 0x97` and `ptr == sptr+oSize`, else returns 0
(`VPACK.CPP:884-911`). Rejects `sentinel > 7` or `input[1] != 1`
(`VPACK.CPP:873-876`).

A re-implementation of this decoder already decompressed all **1184** compressed
shipped entries with zero failures (`validation.md` §VPK). Confidence: confirmed.

### 5.5 Latent ambiguity at `sentinel == 4` — **hypothesis (latent, not observed)**

The terminator `0x97` is itself a syntactically valid run token when
`sentinel == 4`, because `(4<<5) | 23 == 0x97`. `ChooseSentinel` can return 4.

Measured sentinel distribution across the **1184** compressed entries in
`TNP.VPK` (byte at `filepos + 0`):

| sentinel | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---|---|---|---|---|---|---|---|
| entries | 2 | 248 | 69 | 191 | **76** | 328 | 54 | 216 |

So `sentinel == 4` occurs in **76 shipped files** and all of them decode cleanly
(1184/1184 with a re-implemented decoder, `validation.md`). The ambiguity therefore
requires a final run of exactly 23 bytes and evidently never occurs in practice.

Flagged as a **latent defect**, not an observed failure. Do **not** "fix" a reader to
reject `sentinel == 4` — the shipped data uses it and decodes fine. Confidence:
**confirmed** that sentinel 4 is present and decodes; **hypothesis** that the
ambiguity is reachable at all.

---

## 6. The `title` field — NUL-terminated, **padding is uninitialised**

```c
CPackManager::CPackManager(char *newTitle, …)   /* VPACK.CPP:487-501 */
{
    title[33] = 0;
    strncpy(title, newTitle, 33);
    …
}
…
strcpy(header.title, title);                   /* VPACK.CPP:546 */
```

`title` is `char title[34]` (`VPACK.CPP:116`); `header` is an uninitialised stack
local (`VPACK.CPP:514`).

Behaviour:
- `title[33] = 0` runs **before** `strncpy`, so it only guarantees termination at
  index 33 if `strncpy` copied a full 33 characters. For any `newTitle` shorter than
  33, `strncpy` NUL-pads up to 33 bytes — so `title[0..33]` is terminated.
  No overflow occurs: `strcpy(header.title, title)` writes at most 34 bytes into a
  34-byte field.
- **But `header.title` is only 34 bytes and `strcpy` stops at the NUL, so bytes
  after the NUL are never written.** They remain whatever was on the stack.
- Therefore the `title` field is **NUL-terminated, not zero-padded**. This matches
  `validation.md`'s correction and **contradicts** the wording in `vpk.md:20`
  ("pack title, NUL-padded"). Recommended wording: *"NUL-terminated; trailing bytes
  are uninitialised and must be ignored."* Confidence: **confirmed** by source and
  by the shipped bytes below.

Shipped evidence — `title[0:34]` of both archives is **identical**:

```
50 61 63 6b 20 46 69 6c 65 00 64 00 d8 f8 64 00 00 01 00 00
b3 7a f7 bf 00 00 00 00 00 00 00 00 2c 5f
"Pack File" NUL | 24 bytes of stack residue
```

Two independent conclusions:

1. **Both packs were built without `-t`.** `"Pack File"` is exactly the default
   literal at `VPACK.CPP:1047`. So `TNP.VPK` and `MAPS.VPK` carry the stock title —
   the title field is *not* a title discriminator for these archives.
   Confidence: confirmed.
2. **Both packs were produced by the same process invocation** (or at least the same
   binary in the same stack state): 24 bytes of *uninitialised* stack garbage match
   byte-for-byte across two different archives. Uninitialised memory does not
   reproduce by chance. This is a useful provenance fingerprint linking the two
   archives to one build run. Confidence: **probable** (the alternative — two runs
   with coincidentally identical stack contents — is possible but unlikely given the
   12-byte non-trivial prefix `64 00 d8 f8 64 00 00 01 00 00 b3 7a f7 bf`).

Reader rule: **treat `title` as `strnlen(title, 34)` and discard the remainder.**
Never hash, compare, or display the raw 34 bytes.

---

## 7. CLI surface

`VPACK (gamepath) (function) [options]` (`VPACK.CPP:932-953`):

| option | effect | source |
|---|---|---|
| `-a` | archive (create pack) | `VPACK.CPP:1074`, `1082` |
| `-x` | extract — help text says *"NOT CURRENTLY SUPPORTED"* | `VPACK.CPP:944`, `1063-1066` |
| `-l` | list pack contents | `VPACK.CPP:1068-1071` |
| `-n` | disable SFD/TEX compression | `VPACK.CPP:1032-1035` |
| `-v` | verify/prompt projected size first | `VPACK.CPP:1037-1040` |
| `-t Title` | set pack title — **"MUST be last option"** | `VPACK.CPP:1048-1059` |
| `-o Mask` | file mask, default `*.*` | `VPACK.CPP:1076-1081` |
| `-q` | quiet | `VPACK.CPP:1042-1045` |

- Pack name comes from `_fullpath(argv[1])` then `GetGameName`, which walks back to
  the last `:` or `\` and takes the remainder (`VPACK.CPP:1001`, `956-967`). So
  `vpack c:\mageslay\mage -a` produces `MAGE.VPK`.
- `-t` consumes **every remaining argv element**, space-joined (`VPACK.CPP:1050-1058`)
  — hence "MUST be last option". Title is silently truncated to 33 chars by the
  constructor (§6).
- With no recognised function it prints `"Unknown function. Assumimng Add."`
  (sic) and archives anyway (`VPACK.CPP:1074-1075`).
- `-x` is implemented (`Extract`, `VPACK.CPP:640-685`) despite the help text; it
  enforces `header.versionMajor == VPK_VERSION` (`VPACK.CPP:654-655`). The
  "not supported" note is stale documentation, not missing code. Confidence: confirmed.

### 7.1 Defect: the Y/n prompt is broken

```c
if ( ch = toupper(getchar()) == 'N')     /* VPACK.CPP:534, and again at :668 */
```

C precedence makes this `ch = (toupper(getchar()) == 'N')`, so `ch` receives `0` or
`1`, never the character. The branch still aborts only on `N` — the intended
behaviour — but by accident, and `ch` is useless afterwards. Cosmetic, but it means
**any key other than `N`/`n` proceeds**, including Enter. Confidence: confirmed
(static reading, unambiguous).

### 7.2 Version gate

`Extract` and `List` both reject `header.versionMajor != VPK_VERSION`
(`VPACK.CPP:654-655`, `699-700`), with `VPK_VERSION == 1` (`VPACK.CPP:33`).
`Archive` **always writes `versionMajor = 1`** literally
(`VPACK.CPP:551`) rather than the `VPK_VERSION` macro — so bumping the macro would
not change what is written. Latent inconsistency. Confidence: confirmed.

---

## 8. Reader checklist derived from the writer

1. Header is **48 bytes**; `packDirPos` at 40, `packDirLen` at 44.
2. Entry count = `packDirLen / 64` (matches `VPACK.CPP:657`, `702`).
3. Validate `packDirPos + packDirLen == filesize` and
   `packDirPos == 48 + Σ filelen` before trusting anything.
4. Per entry: `name[55]` NUL-terminated uppercase path with `\` separators;
   `compresstype` at 55; `filepos` int at 56; `filelen` int at 60.
5. Branch on `compresstype`, not `header.compression`.
6. If `compresstype == 1`: sentinel RLE, 6-byte prefix, `0x97` terminator,
   uncompressed size at offset 2.
7. Ignore `title` bytes past the first NUL.
8. Expect **no alignment padding** between blobs.
9. Expect **unsorted** index order (shallow files, then subtrees).
