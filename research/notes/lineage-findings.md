# Lineage findings — id/Raven engine priors applied to Vampire

Purpose: record what the recovered id-Software and Raven source trees can and cannot
tell us about the Vampire engine, so that later binary work starts from informed
hypotheses instead of blind guessing.

**Standing caveat, applies to every section.** The Vampire engine is a Raven
*from-scratch* engine, not a Quake or Hexen II derivative. `research/sources/hexen2/`
is Quake-derived code and `research/sources/quaketools/` is id's own tool suite;
neither is Vampire source. Everything below is a **naming, structural, or
conceptual prior** — a place to look and a shape to expect — and is labelled
`hypothesis` unless a Vampire-side artifact independently confirms it. Per
PROJECT-SPEC §0.4, a correspondence between reference source and the Vampire binary
is a hypothesis until validated against `tnp.exe` or observed runtime behaviour.

Provenance of the reference trees (local clones under `research/sources/`):

| tree | HEAD commit |
|---|---|
| `hexen2/` | `eac5fd50832ce2509226761b3b1a387c468e7a50` |
| `quaketools/` | `c0d1b91c74eb654365ac7755bc837e497caaca73` |
| `heretic/` | `50847a3c42b0036ac8d9aadcb283cdce8ccfc0b8` |
| `hexen/` | `9164cc6e0fd1f38b49d58070f062dc18a329ddc6` |

---

## 1. Archive container: WAD → VPK

Reference: `hexen2/H2W/Client/wad.h`.

```c
/* wad.h */
typedef struct { char identification[4]; int numlumps; int infotableofs; } wadinfo_t;
typedef struct {
    int filepos; int disksize; int size;      /* uncompressed */
    char type; char compression; char pad1, pad2;
    char name[16];                            /* must be null terminated */
} lumpinfo_t;                                 /* 32 bytes */

#define CMP_NONE 0
#define CMP_LZSS 1
```

Vampire (`VPACK.CPP:37-54`, see `formats/vpack-writer.md`):

```c
typedef struct { char title[34]; char oneahex; char marker[3];
                 char versionMajor; char compression;
                 unsigned packDirPos, packDirLen; } packheader_t;   /* 48 B */
typedef struct { char name[55]; char compresstype;
                 int filepos, filelen; } packindex_t;               /* 64 B */
```

| concept | WAD | VPK | assessment |
|---|---|---|---|
| magic | `"WAD2"`/`"WAD3"` in `identification[4]` | `0x1A` + `"VPK"` | same idea, different encoding; `0x1A` is the classic DOS-EOF marker used across id/Raven containers |
| entry count | `numlumps` stored explicitly | derived: `packDirLen / 64` (`VPACK.CPP:657`) | VPK dropped the explicit count |
| table location | `infotableofs` | `packDirPos` | same |
| name field | `name[16]`, NUL-terminated | `name[55]`, NUL-terminated, uppercase, `\`-separated path | widened to carry a **directory path** — VPK is a filesystem image, WAD is a flat lump list |
| compression | per-lump `compression` ∈ {`CMP_NONE`, `CMP_LZSS`} | per-entry `compresstype` ∈ {0,1} | **same two-value flag design, different algorithm** — WAD uses LZSS, VPK uses a bespoke sentinel RLE (`VPACK.CPP:770-863`). Do not assume LZSS. |
| global compression flag | none | `header.compression` | Vampire addition |
| version field | none (magic implies it) | `header.versionMajor` | Vampire addition |
| padding | none | none (proven: `packDirPos == 48 + Σ filelen`) | identical |

**Assessment.** The VPK index is a recognisable re-design of the WAD lump directory:
name + compression flag + offset + length, table at end of file, magic at start.
Confidence that this is deliberate lineage: **probable** (structural correspondence
is strong; no Vampire-side document states it). Confidence in the *specifics* of
VPK: **confirmed** independently from `VPACK.CPP` — the lineage adds nothing
necessary.

**Practical value:** low for format work (VPK is already closed), moderate for
*naming conventions* — e.g. WAD's `W_CleanupName` lowercases and strips
non-alphanumerics, and Vampire's `strupr` of index names (`VPACK.CPP:408`) is the
same instinct. Expect case-insensitive name lookup in the engine.

---

## 2. BSP and map compilation: QBSP → BSP / FACIFY / BSPBIN

Reference: `quaketools/qutils/QBSP/QBSP.C`, `QBSP/BSP5.H`, `QBSP/SURFACES.C`,
`COMMON/BSPFILE.H`.

### 2.1 Pipeline shape

Quake's `qbsp` performs the whole conversion in **one process**
(`QBSP/QBSP.C:560-671`):

```
Brush_LoadEntity → CSGFaces → SolidBSP → PortalizeWorld → FillOutside
   → GatherNodeFaces → MergeAll → SolidBSP (again) → PortalizeWorld
   → WritePortalfile → tjunc → WriteNodePlanes → MakeFaceEdges → WriteDrawNodes
   → WriteBSPFile
```

Vampire splits the same conceptual work across **three executables** driven by a
batch file (`mtools/FASTNC.BAT`, `mtools/FINAL.BAT`, quoted in
`mtools-findings.md` §2.4):

| stage | Quake | Vampire |
|---|---|---|
| authoring export | `.map` text (q3map-style) | 3ds Max → `.ra1` via `VMDEXP.DLE` |
| BSP build | `qbsp` (`CSGFaces`/`SolidBSP`) | `BSP.EXE` `.ra1`→`.ra2` |
| lighting | separate `light` tool | `FACIFY.EXE` `.ra2`→`.ra3`+`.rb3` |
| face merging | `MergeAll` in `QBSP/SURFACES.C` | `FACIFY` (name = "face identify/ify") |
| final binary | `WriteBSPFile` | `BSPBIN.EXE` `.ra3`+`.rb3`→`.VBM` |
| visibility | separate `vis` tool + portal file | **no surviving vis tool** — open question |

The **separation of lighting into its own tool** is the same design Quake uses
(`light` is a separate binary), and `FACIFY`'s `-l/-L` light-sample options are the
analogue of `light`'s sampling controls. Confidence: **probable** as a design
lineage; the Vampire stage boundaries themselves are **confirmed** from the batch
scripts and recovered sources.

**Notable gap:** Quake's `WritePortalfile` + `vis` step has no recovered Vampire
counterpart. Either Vampire has no PVS (uses a different visibility scheme) or the
tool is missing. This is a **high-value open question** — it determines whether
`.VBM` must contain a visleaf/bitstring structure. `research/notes/unresolved.md`
should carry it.

### 2.2 Face record comparison

Quake `dface_t` (`COMMON/BSPFILE.H:155-167`):

```c
#define MAXLIGHTMAPS 4
typedef struct {
    short planenum; short side;
    int   firstedge; short numedges; short texinfo;
    byte  styles[MAXLIGHTMAPS];
    int   lightofs;   /* start of [numstyles*surfsize] samples */
} dface_t;
```

Vampire face record, from the writer at `bspbin/bspbin.c:1076-1122`
(size `42 + 5·nV + 3·nV·nD`, validated on two samples):

plane index · flags · lightmap texture-system · `nVertices` · `nV` × RGB vertex
colours · `-nDimmers` · `nV·nD` × RGB dim colours · lightmap `samplesV` ·
`surfaceOrigin.z` …

| concept | Quake | Vampire |
|---|---|---|
| plane reference | `planenum` | plane index written as short (`bspbin.c:1081`) |
| vertex reference | indirect via `firstedge`/`numedges` (edge table) | **direct vertex count + per-vertex data** — no edge table in the face |
| texture reference | `texinfo` index | texture / texture-system index |
| lighting | `styles[4]` + `lightofs` → lightmap samples | lightmap **plus per-vertex RGB colours** plus **dimmer** colour arrays |
| side | explicit `side` field | folded into flags |

**Key divergence, and it is informative.** Quake models lighting as up to four
*light styles* per face (normal, flicker A/B/C) with a lightmap per style. Vampire
instead carries **per-vertex RGB colour** and a variable number of **dimmers**
(`nDimmers`, written negated at `bspbin.c:1108`). That is a different lighting
model — vertex colour + per-dimmer attenuation rather than style-indexed lightmaps.
Confidence: **confirmed** for the Vampire layout (writer + two binary samples);
**confirmed** for the Quake layout (id source). The *interpretation* of dimmers as
light-blockers is **hypothesis** pending engine validation.

Practical consequence: a `.VBM` renderer must implement **vertex colour modulation
and dimmer blending**, not just a lightmap multiply. `LIGHT_SPACING (16)` /
`LIGHT_SPACING_SHIFT (4)` (`bspbin/vr_defs.h:27-28`) gives the lightmap sample
pitch, directly analogous to Quake's lightmap texel-per-16-units convention.

### 2.3 BSP node structures

`QBSP/BSP5.H:52-107` (`face_t`, `surface_t`, `node_t`) is the classic
winding-based BSP builder: `MAXEDGES 32`, `MAXPOINTS 28`, `PLANENUM_LEAF -1`,
`visleafnum`, `markfaces`. Vampire's `.ra2`/`.ra3` writer emits a `BspNodes` table
(`bsp/model.cpp:2425-2620`, `facify/facify.cpp`), i.e. the same "node table with
plane + children + faces" concept. Confidence: **probable** (concept matches; exact
Vampire node record layout not yet pinned).

`hexen2/H2W/Server/world.h` shows Raven's runtime side of the same lineage:
`plane_t {vec3_t normal; float dist;}` (:1-6), `trace_t` with `allsolid`/
`startsolid`/`inopen`/`inwater`/`fraction`/`plane`/`ent` (:8-18), and an
**area** spatial index for entities (`areanode_t`, `AREA_DEPTH 4`, `AREA_NODES 32`,
:26-35) layered on top of the BSP. Hypothesis worth testing in `tnp.exe`: Vampire
likely also separates *world BSP* (rendering/trace) from a *coarse entity index*
(area/leaf grid), because that is the Raven idiom. Confidence: **hypothesis**.

---

## 3. Textures: WAD miptex → per-file `.TEX`

Reference: `quaketools/qutils/COMMON/BSPFILE.H:74-86`.

```c
#define MIPLEVELS 4
typedef struct miptex_s { char name[16]; unsigned width, height;
                          unsigned offsets[MIPLEVELS]; } miptex_t;
typedef struct { int nummiptex; int dataofs[4]; } dmiptexlump_t;   /* WAD lump 1 */
```

Vampire (`MIPGEN.POC:32-37`, validated on 1033/1033 shipped files):

```c
typedef struct { short width, height; int textureOffsets[4]; } miptex_t;
```

| concept | Quake | Vampire |
|---|---|---|
| mip count | `MIPLEVELS 4` | `MAX_MIPS (4)` (`bspbin/vr_defs.h:24`), 4 offsets |
| header | `name[16]` + `width`,`height` as `unsigned` + `offsets[4]` | `width`,`height` as `short` + `textureOffsets[4]` |
| name location | inside the miptex | **removed** — the name is the filename / VPK index entry |
| bulk index | one WAD lump holding all textures (`dmiptexlump_t`) | **one file per texture** in the archive tree |
| canonical size | arbitrary per texture | `STANDARD_WIDTH (64)` (`bspbin/vr_defs.h:25`); `DEFAULT.TEX` is 64×64 |

**Assessment.** Same four-mip-offset scheme, with the name hoisted out into the
filesystem/archive layer. The `MIPLEVELS 4` → `MAX_MIPS 4` correspondence is exact
and is the strongest single lineage signal in the texture path.
Confidence: **probable** lineage; **confirmed** Vampire layout.

**Practical value:** Quake's `dmiptexlump_t`/`miptex_t` naming gives plausible names
for Vampire fields when writing the `.TEX` reader's struct definitions, and the
"mip offsets are absolute from the start of pixel data" convention is shared.
`vpk.md`/`validation.md` already pin the Vampire layout, so this is naming only.

**Texture animation.** `unpacked/TNP/TEXTURES/X` lists `.PCX` and `.TEX` members in
a named set (`mtools-findings.md` §6). Quake has no equivalent (textures are static
WAD lumps, animated only by `info_texchange`-style tricks). Vampire's texture-set
INI plus `.PCX` source implies an **authoring-time** animation/variation mechanism
rather than a runtime one. Confidence: **hypothesis**.

---

## 4. Sprites: Quake/Hexen II `.spr` → Vampire `.SFD`

Reference: `hexen2/H2W/Client/model.h:208-241`, `quaketools/qutils/SPRGEN/SPRITEGN.H`.

```c
/* hexen2 model.h */
typedef struct mspriteframe_s {
    short width; short height;
    float up, down, left, right;      /* bounding rect */
    byte  pixels[4];                  /* variably sized */
} mspriteframe_t;
typedef struct { short type; short maxwidth; short maxheight; short numframes;
                 float beamlength; mspriteframedesc_t frames[1]; } msprite_t;
```

Vampire (`SPRCLIP.POC:22-33`, validated on 650/650 shipped files):

```c
typedef struct { int filePos; } spriteofs_t;
typedef struct { short width, height, originX, originY; } spritedef_t;
/* file = [int count][int offsets[count]][frame records + indexed pixels] */
```

| concept | Quake/Hexen II | Vampire |
|---|---|---|
| frame header | `width`, `height` as `short` | `width`, `height` as `short` — **identical** |
| per-frame offset | `float up, down, left, right` (bounding rect, 4 floats) | `short originX, originY` (2 shorts) |
| frame index | nested `msprite_t` → `mspriteframedesc_t` → per-type union (single / group / random) | **flat absolute offset table** (`spriteofs_t`) |
| container | one `.spr` lump per sprite, self-describing tree | one `.SFD` per sprite, flat offset array |
| animation semantics | encoded in the file (H2 adds `mspritegroup_t` with `intervals`) | **not in the file** — lives in the sprite/anim actor layer |
| authoring | `sprgen` from Quake `.mdl`/TGA | `SPRCLIP.POC` slicing Autodesk Animator `.FLC`/`.CEL` animations |

**Assessment.** The `short width, height` frame header is a direct conceptual match,
and both engines carry a per-frame offset so sprites can be drawn at a hot-spot
rather than a corner. The encoding diverges sharply: Hexen II embeds animation
*inside* the sprite file; Vampire keeps `.SFD` a dumb frame array and puts
animation in the actor/service layer.

This matches the confirmed Vampire finding that **1955 of 6730 frames carry a
negative origin** (`formats/sfd.md`) — negative origins are exactly what you get
slicing an animation where the character's bounding box extends left/above its
anchor. Hexen II's `up/down/left/right` floats would encode the same information
differently. Confidence: **probable** lineage, **confirmed** Vampire layout.

**Practical value:** the still-open question in `formats/sfd.md` — *frame →
animation/view/action indexing* — is answered in Hexen II by `mspritegroup_t`
(`numframes`, `float *intervals`, `frames[1]`, `model.h:217-222`). Expect Vampire's
equivalent in the sprite actor / `.RPC` service data, **not** in the `.SFD`.
That is a concrete place to search in `tnp.exe`. Confidence: **hypothesis**.

---

## 5. Hexen / Spectre legacy in the exporter — the strongest lineage artifact

`research/sources/mtools/VMDEXP.DLE` is a 3ds Max export plugin whose string table
contains, alongside the `.ra1` grammar:

```
SPC · Exporting SPC file · Raven SPC Data File
HTR · %03d.htr · Hexen Triangle Data File · Hexen Triangles
Spectre
maxexport · numpoly · xDelta · yDelta · zDelta · "world" · "polyentity" · "actortype"
vertices · vertices %u · smoothing_group · emmisive
unknownactor
```

This is a **direct artifact** of the lineage, not an inference: the same exporter
that produced the Vampire `.ra1` format also exports **Hexen `.HTR`/`.SPC`**
triangle containers and references **Spectre** (Raven's pre-Hexen engine).
Confidence: **confirmed** that the strings are present and that this plugin wrote
`DEMO1.RA1` (the misspelled `emmisive` key appears in both the plugin's strings and
`DEMO1.RA1`'s face table — see `mtools-findings.md` §2.1).

Consequences worth testing:
- `research/sources/hexen/` and `research/sources/heretic/` become **relevant**
  references for the `.HTR`/`.SPC` triangle container, which may be an ancestor of
  the `.ra` geometry tables. Confidence: **hypothesis**.
- `unknownactor` as a literal fallback string suggests the exporter maps 3ds Max
  object classes to actor types and has a defined unknown case — useful when
  reconstructing VampEd's actor-type enumeration. Confidence: **hypothesis**.

---

## 6. Sound: Hexen II WAV path → Vampire `.WAV` in VPK

Reference: `hexen2/H2W/Client/snd_mem.c:235-275`, `sound.h:20-28`.

Hexen II parses WAV by scanning RIFF chunks (`FindChunk("RIFF")` → verify
`"WAVE"` at +8 → `FindChunk("fmt ")` → require `format == 1` (PCM) → read
`channels`, `rate`, `width = bits/8`), then caches as
`sfxcache_t { int length; int loopstart; int speed; int width; int stereo;
byte data[1]; }`.

Vampire ships 427 `.WAV` entries, all plain RIFF PCM 11025 Hz / 8-bit / mono,
stored **uncompressed and unframed** in the VPK (`validation.md` §5.2), and the
existing extractor locates them by scanning for `WAVEfmt` and back-tracking 7
bytes.

**Assessment.** The RIFF-scan approach is the obvious and shared one; the Hexen II
code is a reasonable model for what `tnp.exe` does. Confidence: **hypothesis** —
no Vampire-side evidence yet. Low value for format work: WAV is already
characterised.

### 6.1 Loop points — hypothesis **refuted**

I tested the prediction that shipped WAVs carry `cue` chunks for loop points.
Result over all 427 shipped files:

- **43/427 contain a `cue ` chunk.** Chunk order is
  `fmt , data, LIST, cue , LIST` (42 files) or
  `fmt , data, smpl, LIST, cue , LIST` (1 file).
- The cue points are **stray editor markers, not loop points**: `fccType` is the
  constant `0x61766177` (not a sample/loop marker), and points are duplicated or
  zero — e.g. `BACKUP.WAV` has two identical points at sample 21715, `BEEP7.WAV`
  has three identical points at 0.
- The 43 `cue ` chunks are paired with **`adtl` LIST chunks** (43/43) containing
  `ltxt`/`rgn`/`labl` sub-chunks — literal text `"Record Take 002"`. That is
  **Sound Forge region/labelling data**.
- Only **1/427** file has a `smpl` chunk at all (`FLAMTHRO.WAV`), and its fields are
  `cuePoint=0, samplePeriod=0, samplerData=90702, midiUnityNote=60,`
  `midiPitchFraction=0, smpteFormat=0, smpteOffset=0,` **`numSampleLoops=0`** —
  i.e. **no loop defined**.

**Conclusion: shipped Vampire WAVs contain no loop metadata.** Confidence:
**confirmed (negative)**. Any looping is done by the engine over the raw PCM
buffer, not read from the file. Do **not** implement `cue`/`smpl` loop parsing as a
Vampire feature; Hexen II's `cue`-reading path in `snd_mem.c` is not a model for
Vampire here.

### 6.2 Embedded authoring provenance — **new, high-value**

419/427 shipped WAVs carry an `INFO` LIST chunk. Parsed across the whole set:

| field | values (count) |
|---|---|
| `IENG` (engineer/author) | **Kevin Schilder** 295 · **Chia Chin Lee** 110 · Jack Sayre 1 |
| `ISFT` (authoring tool) | Sound Forge 4.0 — 365 · `Sound Forge;Sound Forge 4.0` 31 · `Sound Forge` 10 · `Sound Forge 2.0;Sound Forge 4.0` 9 · `Sound Forge 2.0` 1 · `Cool Edit v.1.51 by David Johnston;Sound Forge 4.0` 1 · `Cool Edit v.1.51 by Syntrillium Software Corporation;Sound Forge 4.0` 2 |
| `ICRD` (creation date) | 419 dated files, range **1994-08-03 → 1997-08-25**; by year: 1994 → 10, 1995 → 32, 1996 → 13, **1997 → 364** |

Evidence: `INFO`/`IENG`/`ISFT`/`ICRD` sub-chunks of the RIFF `LIST` chunk in
`unpacked/TNP/**/*.WAV` (e.g. `ANDBHIND.WAV` → `ICRD 1997-06-27`,
`IENG Kevin Schilder`, `ISFT Sound Forge 4.0`). Confidence: **confirmed**.

Why this matters to the project:

1. **Named Raven audio staff** for TNP, with a workload split — Kevin Schilder
   (295) and Chia Chin Lee (110). Useful for credits, and for cross-checking other
   Raven titles' asset provenance.
2. **The 1994–1996 tail (55 files) is strong evidence of asset reuse from earlier
   Raven titles** — the 1994/1995 dates predate TNP's development and coincide with
   *Hexen* (1995) and *Shadow Rider* (1996) era work. This is the clearest
   quantitative lineage signal found so far, and it is independent of the code
   lineage in §5. Confidence: **probable** (dates are self-reported by the authoring
   tool and could in principle be stale metadata, but the volume and clustering
   argue for genuine reuse).
3. **Authoring toolchain is documented**: Adobe/SysDyne **Sound Forge** (2.0 and 4.0)
   plus **Cool Edit 1.51**. Combined with `MIPGEN.POC`/`SPRCLIP.POC` (Autodesk
   Animator Pro) and `VMDEXP.DLE` (3ds Max), the full TNP content pipeline is now
   named.
4. The `ICRD` max of **1997-08-25** is a **terminus post quem for the audio asset
   set**, consistent with the tool build dates (BSP/FACIFY/BSPBIN 1997-08-11/12) and
   before the VPK pack date (VPACK.EXE built 1997-09-25).

**Follow-up worth doing:** cross-match the 55 pre-1997 WAVs by content hash against
`research/sources/heretic/` and `research/sources/hexen/` asset sets if any are
available, to confirm reuse concretely.

---

## 7. Music: WinMM MIDI streaming

Three independent pieces line up:

1. **`tnp.exe`** imports WinMM `midiStreamOpen`, `midiStreamOut`, `midiStreamPause`,
   `midiStreamRestart`, `midiStreamStop`, `midiStreamClose`, and does **not** import
   any DirectMusic DLL. Confidence: **confirmed** (import table).
2. **`MID2STRM.EXE`** is Microsoft's "Midi to Stream Conversion Utility" (1996
   build), converting a Standard MIDI File into **RIFF/MIDS** — matching all 21
   shipped `.MDS` files, none of which contain `MThd`/`MTrk`
   (`mtools-findings.md` §8).
3. **`hexen2/H2W/Client/midi.c`** is Raven's own WinMM MIDI streamer:
   `midiStreamOpen(..., CALLBACK_FUNCTION)` at `midi.c:109`, `midiStreamRestart`
   (:162, :184), `midiStreamPause` (:189), `midiStreamStop` (:219),
   `midiStreamClose` (:249, :275). Its header `midi.h:1-14` defines
   `TRACK_BUFFER_SIZE 2048`, `OUT_BUFFER_SIZE 2048`, `NUM_STREAM_BUFFERS 5` —
   and `MID2STRM.EXE`'s own strings contain the **same** buffer constants.

**Interpretation.** All three descend from Microsoft's canonical `MSTREAM` WinMM
sample — `hexen2/H2W/Client/midi.h:2` literally guards on `__MSTREAM_INCLUDED__`.
So the correspondence is explained by a **shared Microsoft sample**, not by Vampire
deriving from Hexen II (whose `midi.c` carries an RCS tag dated 1998-02-19, *after*
TNP shipped). Confidence: **probable** for "Vampire's music path is a WinMM MIDI
streamer of the MSTREAM family fed by MID2STRM output"; **confirmed** for each of
the three individual observations.

**Do not** infer DirectMusic from the GUID-shaped 16-byte header at the start of
every `.MDS` `data` chunk (`{n, 0, 0, {0xFC, 0x0F, 0…}}`), despite its resemblance
to a `DMUS_IOID` record — `tnp.exe` has no DirectMusic import. That resemblance is
a **hypothesis with negative counter-evidence** and should not be built on.
See `mtools-findings.md` §8 for the open `.MDS` record-layout question.

---

## 8. Entities and scripting: Quake `.def` keyvalues → `.ra1` keyvalues → RCC services

Reference: `hexen2/H2W/Server/pr_edict.c:768` (`ED_ParseEpair`), `:870` (the
hardcoded `angles` special case), `:930`.

Quake/Hexen II parse entity keyvalues from map text into a **fixed C struct** via a
`ddef_t` table generated from a `.def` file; `ED_ParseEpair` coerces each string
value to the field's declared type. The set of valid keys is fixed at compile time.

Vampire's `.ra1` carries the same *text keyvalue* idiom — `classname`,
`actortype`, `thingtype`, plus per-entity tables — and `BSPBIN` dispatches on
`classname` values `"bsp-faces-light"`, `"polyentity"`, `"actor"`
(`bspbin.c:789-799`). But the actor behaviour is named by `actortype`, and those
names are **RCC service names** (`mtools-findings.md` §3.1: `DEMO1.RA1`'s
`actortype` values match entries in the shipped `.RPC` service tables — 3/29 exact
matches, the misses being MageSlayer content rather than TNP content).

| concept | Quake/Hexen II | Vampire |
|---|---|---|
| entity keyvalues in map text | yes (`ED_ParseEpair`) | yes (`.ra1` keyvalues, `TR_EntityGetKeyValue`) |
| behaviour dispatch | fixed `ddef_t` struct + `think` function pointers | **named services** in `.RPC`, dispatched by name |
| scripting VM | QuakeC → HexenC (`.hc`, `pr_edict.c`) | **RCC** (`.RPC` pcode, see `formats/rcc-pcode.md`) |
| editor | external map editor | 3ds Max + `VAMPED.DLU` (`services.txt`, `MAPMOD`) |

**Assessment.** The *text keyvalue* convention is genuine shared lineage and is
**confirmed** on the Vampire side from `rtsource`. The *dispatch model* is a real
divergence: Quake's entities are structurally typed at compile time, Vampire's are
name-resolved against a runtime script VM. Confidence: **probable**.

**Practical value:** high. It predicts that `tnp.exe` contains an entity-keyvalue
string table and a service-name → pcode-entry lookup, and that the `.RPC` service
table (already parsed: 402 services across `DEFAULT.RPC` + `SCRIPTS.RPC`) is the
authoritative actor-type list for reconstructing VampEd's actor enumeration.
`VAMPED.DLU`'s `services.txt` reference is the editor side of the same table.

---

## 9. Alias models and `.SEQ`

Reference: `hexen2/H2W/Client/model.h:295-301` (`aliashdr_t`), `:281-287`
(`model_t` with `numskins`), `:289-293` (`mtriangle_t`).

Vampire ships exactly **one** `.SEQ` file (`SEQ` 1 entry in the archive census) and
**no** `.MDL`/`.ACT`/`.SND` (`validation.md` corrections). `.SEQ` carries a `.seq`
magic with version 4.

With a single sample and no recovered producer, the alias-model analogy
(vertex/frame/st triangle animation) is a **weak hypothesis only**. Recorded so it is
not mistaken for established knowledge. Priority: low — one file.

---

## 10. What the lineage does *not* buy us

Stated plainly to stop wasted effort:

1. **No Vampire code is present in any reference tree.** Nothing here substitutes for
   `tnp.exe` analysis.
2. **VPK, VBM, `.TEX`, `.SFD`, RCC/pcode are already closed or nearly closed** from
   Vampire-side evidence (`validation.md`, `formats/*`). The lineage adds naming,
   not facts.
3. **Hexen II is not an ancestor of Vampire.** It is a Quake-derived Raven engine of
   roughly the same era. Similarities are shared idiom and shared Microsoft sample
   code, not descent.
4. **The lighting model genuinely differs** (§2.2): per-vertex colour + dimmers vs
   Quake's four light styles. Do not port Quake lightmap logic wholesale.
5. **Sprite animation indexing is not in the sprite file** (§4) — searching `.SFD`
   for animation structure is the wrong place; look in the actor/service layer.

---

## 11. Prioritised hypotheses to test against `tnp.exe`

Ordered by expected value:

| # | Hypothesis | Prior | How to test |
|---|---|---|---|
| 1 | Vampire has **no PVS/visleaf** structure, or a non-Quake visibility scheme | hypothesis | xref `.VBM` loader for a bitstring/cluster read; look for a missing vis stage |
| 2 | Face rendering applies **per-vertex RGB + dimmer blending**, not style-indexed lightmaps | probable (layout confirmed) | trace the face draw routine from the `.VBM` loader |
| 3 | Entity dispatch is **`actortype` string → RCC service entry** | probable | find the service-name lookup; xref `.RPC` service table base |
| 4 | Sprite frame → animation/view selection lives in the **actor/service layer**, keyed off `.SFD` frame index | hypothesis | start from the confirmed `FUN_00438f10` frame lookup and walk callers |
| 5 | Music is a **WinMM MSTREAM-family streamer** fed by `.MDS` RIFF/MIDS | probable | xref `midiStreamOpen` callers; find the RIFF/MIDS parse |
| 6 | ~~Shipped `.WAV` may carry a `cue` chunk for loop points~~ | **refuted** — see §6.1: 43 `cue` chunks are Sound Forge editor markers, `numSampleLoops=0`; no loop metadata ships | done |
| 7 | A coarse **entity area/leaf grid** separate from the world BSP | hypothesis | look for an `areanode_t`-shaped structure in the world load path |
| 8 | `.HTR`/`.SPC` (Hexen/Spectre) is an ancestor of the `.ra` geometry tables | hypothesis | compare `research/sources/hexen/` triangle layout to `.ra1` tables |
| 9 | The 55 WAVs with 1994–1996 `ICRD` dates are **reused assets from earlier Raven titles** | probable | content-hash match against *Hexen*/*Shadow Rider* audio if obtainable |

Item 1 is the cheapest to settle and should be done before deeper binary work.
