# Level tools similarity verification

- Reviewer model: litellm/deepseek-v4.1-flash
- Reasoning variant: high
- Date: 2026-12-23
- Scope: `tools/assets/src/{bsp.c,facify.c,tri.c,level.c,geom.h,sprclip.c,mipgen.c}` compared with recovered sources under `original/` (Raven BSP/FACIFY, BSPBIN, `SPRCLIP.POC`, `MIPGEN.POC`)
- Premise: the recovered originals state no licence. Target headers say the originals were read as documentation and call the code "spec-derived".
- Status: complete. Technical comparison, not legal advice and not a copyrightability/licence opinion.

## 1. Bottom line

I found **no copied function body, comment block, or message string** in the seven target files. The target is a flat-array/arena rewrite, the originals are pointer-linked C++/C with many static globals. Function decomposition, data structures, error handling, and most local names differ throughout.

The real similarities are almost all **behaviour that the formats or byte-output compatibility force**: record layouts, table/column names, option defaults, constants from observed behaviour, and geometric formulas. Where the same algorithm appears, it is re-expressed in the target's own data structures and control flow.

Two free-order echoes of the original source deserve provenance hygiene:

1. `tools/assets/src/level.c:574` reproduces the five `IgnoreKeys` literals from `original/bspbin/bspbin.c:878-886` in the **same arbitrary order** (`origin`, `classname`, `cast_shadows`, `rcv_shadows`, `polyentityindex`).
2. `tools/assets/src/bsp.c:201-203` reads six optional entity keys in the same non-format-mandated order as `original/bsp/model.cpp:1776-1790` (`cast_shadows`, `rcv_shadows`, `transparency`, `keep_down_faces`, `lightmap`, `nodraw`).

Neither is a substantial copied passage, and both lists are semantically forced, but their ordering is a free choice and is the clearest textual fingerprint of source reading. If provenance hygiene is the goal, reorder those two sites.

## 2. What the formats/behaviour force

I treated the following as constrained, not evidence of copying:

- **TRI text grammar** (`tri.c`): entity braces, `{"type" "title" rows cols ...}` table headers, quoted strings, `-1` wildcards, `!` binary tables, table and column names.
- **`.tex` layout** (`mipgen.c`): `miptex_t` 20-byte header, four little-endian offsets, 4 mip levels with sizes `(w>>i)*(h>>i)`, 2x2 box average skipping index 0, nearest palette colour, never emitting 0 for a non-empty block.
- **`.sfd` layout** (`sprclip.c`): count, four-byte absolute frame offsets, 8-byte `{w,h,ox,oy}` record, raw pixels, bbox colour 255, anchor marks below/right, trim with empty rectangle collapsing to lower-right pixel.
- **`.VBM`/`.ra3`** (`level.c`, `facify.c`, `bsp.c`): header offsets, section order, 32-byte names, short indices/boxes, 108-byte header, flag bits from `vr_defs.h`, face/actor/dimmer layouts, table titles and column names, `box=ceil` when converting floats to shorts, floor flag at `dot > 0.98`, `0xcd` byte in shipped texture/dimmer name padding.
- **Pipeline semantics**: `.ra1` -> `.ra2` BSP output order, merge triangles into faces, lightmap grid spacing 16, face split limits (floor `|nz| > 0.9`, aspect `> 20`), clamp value 240, vertex-colour reach 250, spot/attenuation math, vertex normals averaged over `EPS_WORLD` with smoothing-group compatibility and `cos ~0.49`, and edge-vertex insertion.
- **Defaults/options**: `.ra1` optional keys (`cast_shadows=1`, `rcv_shadows=1`, `transparency=0`, `keep_down_faces=0`, `lightmap=1`, `nodraw=0`), light keys, `dim_` prefix, max samples 1000, scale 512.

Free choices I noticed in the target (strong signs of independent expression): arenas and flat arrays instead of linked lists/classes; FNV/hash-grid vertex lookup instead of sorted binary search; explicit job stack for the BSP tree; corner coordinates stored per triangle instead of a merged node table; geometry split before lighting instead of lightmap splitting after lighting; ray-marched BSP shadow traversal instead of per-light face lists; different tolerances; two-hop neighbour vertex-colour averaging replaced by direct face uses; and completely rewritten error messages.

## 3. Side-by-side similarities

All target paths below are under `tools/assets/src/`; originals are under `original/`.

### S1. Mip average and clamp (`mipgen.c` vs `MIPGEN.POC`)

Target `mipgen.c:20-29`:

```c
for (k = 0; k < 4; k++) {
    if (c[k] == 0) continue;
    sum[0] += pal[3 * c[k]]; ...
    n++;
}
if (n > 0) {
    v = pal_nearest(pal, sum[0] / n, sum[1] / n, sum[2] / n);
    if (v == 0) v = 1;
}
```

Original `MIPGEN.POC:405-414`:

```c
if(count > 0)
{
    r /= count; g /= count; b /= count;
    color = ClosestColorInScreen(MainScreen, r, g, b);
    if(color == 0)
    { // Don't allow color zero to be chosen
        color = 1;
    }
}
```

The skipping, averaging, nearest-colour call and `0 -> 1` clamp are required behaviour. The target samples the four pixels in a different order (`TL,TR,BL,BR` vs original `TL,BL,TR,BR`), uses a loop and arrays, and does not use the original screen/drawing API.

The offset arithmetic is also similar but format-forced. `mipgen.c:40,49-51` computes `ofs = 20` and `ofs += (w >> i) * (h >> i)`; `MIPGEN.POC:319-325` sets `textureOffsets[0] = sizeof(miptex_t)` and adds `normalSize`, `normalSize>>2`, `normalSize>>4`.

### S2. Sprite trim and origin adjustment (`sprclip.c` vs `SPRCLIP.POC`)

Target `sprclip.c:67-70`:

```c
if (x0 == x1) {
    x0 = x1 - 1;
    y0 = y1 - 1;
}
```

Original `SPRCLIP.POC:332-335`:

```c
if(!done)
{
    *startX = *endX-2;
}
```

This is the same forced "empty frame becomes the lower-right single pixel" quirk, expressed in different coordinates. Target `sprclip.c:76-77` (`ox -= x0 - x; oy -= y0 - y;`) corresponds to `SPRCLIP.POC:300-301` (`Sprite.originX = (short)(originX-startX-1);` ...), again forced by trimming the frame after taking the anchor.

Error wording is semantically parallel but not textually copied. `sprclip.c:112-114` says `"has more than one origin mark on a side"`, `"has no x-origin mark below it"`, `"has no y-origin mark at its right"`; `SPRCLIP.POC:248,257,268,277` says `"Multiple x-origin points on frame: %d"`, `"No x-origin point located on frame: %d"`, etc.

### S3. Actor key filter (`level.c` vs `bspbin.c`)

Target `level.c:574`:

```c
static const char *const skip[] = { "origin", "classname", "cast_shadows", "rcv_shadows", "polyentityindex" };
```

Original `bspbin.c:878-886`:

```c
char *IgnoreKeys[] =
{
    "origin",
    "classname",
    "cast_shadows",
    "rcv_shadows",
    "polyentityindex",
    NULL
};
```

Same five forced key names in the **same arbitrary order**. This is the only verbatim literal data run I found where element order is not fixed by a format. The surrounding two-pass counting/filling, dedupe and output are rewritten.

The key/value dedupe itself is behaviour-forced. Target `level.c:611-618` compares key and value and appends a new pair; original `bspbin.c:949-970` compares `strcmp(temp->key,node->key) && strcmp(temp->value,node->value)` and appends. Different data storage and naming.

### S4. `.ra1` optional-key read order (`bsp.c` vs `model.cpp`)

Target `bsp.c:201-203`:

```c
if (key_int(e, "cast_shadows", 1, &t.cast, err) != 0 || key_int(e, "rcv_shadows", 1, &t.receive, err) != 0 ||
    key_int(e, "transparency", 0, &t.trans, err) != 0 || key_int(e, "keep_down_faces", 0, &keep, err) != 0 ||
    key_int(e, "lightmap", 1, &t.lit, err) != 0 || key_int(e, "nodraw", 0, &nodraw, err) != 0) return -1;
```

Original `model.cpp:1776-1790` checks, in order:

```cpp
if (!TR_EntityGetKeyValueInt(tri,"cast_shadows",&cShadow)) cShadow=1;
if (!TR_EntityGetKeyValueInt(tri,"rcv_shadows",&rShadow)) rShadow=1;
if (!TR_EntityGetKeyValueInt(tri,"transparency",&trans)) trans=0;
if (TR_EntityGetKeyValueInt(tri,"keep_down_faces",&junk)) keep=1; else keep=0;
if (!TR_EntityGetKeyValueInt(tri,"lightmap",&LightValue)) LightValue=1;
if ((TR_EntityGetKeyValueInt(tri,"nodraw",&junk)) || (trans&1024)) { ... }
```

All six keys and defaults are forced. The order is not forced; reading in another order would still produce the same valid output. Target uses a helper and returns on parse errors, unlike the original's silent defaults.

### S5. Box float-to-short and floor flag (`level.c`, `facify.c` vs `bspbin.c`)

Target `level.c:626-627` (identical helper at `facify.c:795-796`):

```c
static int box_short(float f)
{ return f > 32767.0f ? 32767 : f < -32767.0f ? -32767 : (int)ceilf(f); }
```

Original `bspbin.c:148-157`:

```c
if(data > SHRT_MAX) data = (float)SHRT_MAX;
else if(data < -SHRT_MAX) data = -(float)SHRT_MAX;
s = (short)ceil(data);
```

Same clamp/ceil because the on-disk box is a short; no original `box_short` function exists and target puts the helper in two files. This is a strong textual resemblance at the expression level, but the operation is narrowly format-mandated.

Target `level.c:28-31`:

```c
float z = lv->plane[f->plane].n[2];
if (f->flags & LV_FF_DISAGREE) z = -z;
if (z > FLOOR_DOT) f->flags |= LV_FF_FLOOR;
```

Original `bspbin.c:1083-1094`:

```cpp
if(!face->normalAgree) {
    face->flags |= FF_DISAGREE;
    if(vectDot(m->planes[face->plane].normal, negFloorPlane) > FLOOR_EPSILON)
        face->flags |= FF_ISFLOOR;
} else if(vectDot(m->planes[face->plane].normal, floorPlane) > FLOOR_EPSILON)
    face->flags |= FF_ISFLOOR;
```

Same forced rule (`0.98`, flip for disagree). Target folds it into a helper; original uses two unit vectors.

### S6. Triangle rejection thresholds (`bsp.c` vs `model.cpp`)

Target `bsp.c:240-245`:

```c
if (mn < EPS_WORLD || mn < mx / 1000.0) return 1;
...
return area < 1.0 || peri > 10.0 * area;
```

Original `model.cpp:145-155`:

```cpp
if (mn/mx<EPS_AR) return 1;
...
if (Area<EPS_AREA) return 1;
peri/=Area;
if (peri>EPS_SVR) return 1;
```

With `EPS_AR=1/1000`, `EPS_AREA=1`, `EPS_SVR=10`, these are the same predicates. Target loops over three edges and computes `peri`; original unrolls three edges. The structure and variable names are different.

### S7. BSP plane selection score (`bsp.c` vs `model.cpp`)

Target `bsp.c:440-442`:

```c
half = (1.0 + pos + neg) / 2.0;
score = 10.0 * ((double)pos * neg) / (half * half) + (b->opt->balance ? 0.0 : area);
if (cut < cut_best || score > score_best) { cut_best = cut; score_best = score; best = cand[i]; }
```

Original `model.cpp:1311-1324`:

```cpp
dt=float(1+Tpos+Tneg)/2.0; dt*=dt;
if (BalanceTree) d=(10*float(Tpos*Tneg)/dt);
else            d=(10.*float(Tpos*Tneg)/dt)+(area);
```

This is the closest algorithmic echo in `bsp.c`. The scoring formula and the `balance` switch are the same, which is expected if tree choice is to match. The target differs in candidate construction, hint-plane pass, cut-first tie-breaking, dropped near-plane count, dropped solid-state/front-back handling, and explicit stack. It is a re-expression of the heuristic, not a line-by-line paraphrase.

### S8. Texture-system repair (`bsp.c` vs `model.cpp`)

Target `bsp.c:280-289`:

```c
for (i = 1; i < 3; i++) if (fabs(t->normal[i]) > fabs(t->normal[k])) k = i;
a[k == 2 ? 1 : 2] = 1.0;
c[k == 0 ? 1 : 0] = 1.0;
v_cross(a, t->normal, m);
v_cross(c, t->normal, n);
v_unit(m); v_unit(n);
...
t->c[i].uv[0] = v_dot(t->c[i].at, m) * TEXEL;
```

Original `model.cpp:1596-1620`:

```cpp
j=norm.MaxElementIndex();
...
if (j==0) { ts.N[1]=1.; ts.M[2]=1.; }
else if (j==1) { ts.N[0]=1.; ts.M[2]=1.; }
else { ts.N[0]=1.; ts.M[1]=1.; }
ts.M.Cross(norm); ts.M.Norm(); ts.M/=TEXTURE_SIZE;
ts.N.Cross(norm); ts.N.Norm(); ts.N/=TEXTURE_SIZE;
```

Same fallback idea (pick dominant normal axis, cross a basis vector, normalize, divide by 64) and the same `0.1` dot / length degeneration criterion. Target replaces the three-branch `MaxElementIndex` with a loop and ternary basis selection, swaps the M/N assignment relative to the original, and computes UVs directly instead of merging a new node. Own expression of forced repair behaviour.

### S9. Smoothing-normal threshold (`bsp.c` vs `model.cpp`)

Target `bsp.c:336-337`:

```c
if ((t->smooth | o->smooth) != 0 && (t->smooth & o->smooth) == 0) continue;
if (v_dot(t->normal, o->normal) < 0.49) continue;
```

Original `model.cpp:58-66,92`:

```cpp
if ((SmoothingGroup||n1.SmoothingGroup)&&!(SmoothingGroup&n1.SmoothingGroup)) return 0;
...
if (acc<COS_VERTEX_NORM_TOL) return 0;
...
if (acc<COS_VERTEX_NORM_TOL-.01) return 0;
```

`COS_VERTEX_NORM_TOL` is `0.5`; `0.5-0.01 = 0.49`. Same smoothing-group predicate and angle limit, but target uses a 27-cell hash instead of sorted nodes, does not check texture/UV equality, and stores one normal per triangle corner rather than a merged normal node. Only the forced constants are shared.

### S10. Lightmap grid sizing (`facify.c` vs `facify.cpp`)

Target `facify.c:346-349`:

```c
a->s0 = GRID * floor(lo[0] / GRID) - GRID;
a->t0 = GRID * floor(lo[1] / GRID) - GRID;
a->su = 1 + (int)ceil((hi[0] - a->s0) / GRID);
a->sv = 1 + (int)ceil((hi[1] - a->t0) / GRID);
```

Original `facify.cpp:1825-1833`:

```cpp
TexSpacingU=LIGHT_SAMPLE_SPACINGW*ts->MLen;
...
OriginU=tsMin[0]-TexSpacingU;
...
SamplesU=1+(int)ceil((tsMax[0]-OriginU)/TexSpacingU);
SamplesV=1+(int)ceil((tsMax[1]-OriginV)/TexSpacingV);
```

Same 16-unit grid, one-grid-step origin and `1+ceil` count. Target projects world coordinates onto unit `mu`/`nu` directly; original works in `M`/`N` units and then solves a 3x3 system for each lixel. Original also clamps samples to at least 2 and oversamples; target does neither. Own expression.

### S11. Lightmap split limits (`facify.c` vs `facify.cpp`)

Target `facify.c:250-252`:

```c
if (a.su == 0 || depth > 24 ||
    ((long)a.su * a.sv <= limit && a.su <= ASPECT_MAX * a.sv && a.sv <= ASPECT_MAX * a.su) ||
    (a.su <= 5 && a.sv <= 5))
```

Original `facify.cpp:2811-2824` and `3142-3158`:

```cpp
if (c[i].Map.SamplesV/c[i].Map.SamplesU>20) split=1;
if (c[i].Map.SamplesU/c[i].Map.SamplesV>20) split=1;
if (fabs(Planes[f->PlaneIndex].n.z())>.9) {
    if (c[i].Map.NumSamples>MaxTextureSamplesFloor) split=1;
} else {
    if (c[i].Map.NumSamples>MaxTextureSamples) split=1;
}
```

Same forced thresholds (`20`, `0.9`, floor/non-floor sample limits) and the same semantic stop around 5x5. Target cuts polygon geometry **before** lighting along the sample grid with recursion; original lights first and then cuts the lightmap/lixel arrays. That is a different algorithm/control flow, not a paraphrase.

### S12. Attenuation, cone and vertex-light math (`facify.c` vs `facify.cpp`)

Target `facify.c:481-483,499`:

```c
if (c < l->fall) return 0.0;
if (c >= l->hot) return 1.0;
return l->hot - l->fall > 1e-3 ? (c - l->fall) / (l->hot - l->fall) : 0.0;
...
w *= cone(l, i ? c : c / l->aspect);
```

Original `facify.cpp:2267-2321`:

```cpp
ang=-(tl^l.dir)/l.Aspect;
if (ang<l.Falloff) continue;
else if (ang<l.Hotspot) {
    if (l.Hotspot-l.Falloff>EPS_DOT) {
        ang-=l.Falloff; ang/=l.Hotspot-l.Falloff; inten*=ang;
    } else continue;
}
```

Same spot-lobe interpolation, guard and aspect division, factored into `cone`/`spot`; the original duplicates the code for the rectangular and non-rectangular cases. Required lighting behaviour, different decomposition.

Target `facify.c:512-516`:

```c
if (dist > l->end) return 0;
...
w = l->intensity * slope * spot(l, to);
if (dist > l->start && l->end > l->start) w *= (l->end - dist) / (l->end - l->start);
```

Original `facify.cpp:2242-2247`:

```cpp
inten=l.Intensity;
if (lix->dist>l.AttenuationStart)
    inten*=(l.AttenuationEnd-lix->dist)/(l.AttenuationEnd-lix->AttenuationStart);
tinten=lix->toLight^lix->normal;
if (tinten>0) inten*=tinten;
```

Same falloff formula and cosine term, with target adding an `end > start` guard and factoring shadow test elsewhere.

### S13. Lightmap byte and colour conversion (`facify.c` vs `facify.cpp`)

Target `facify.c:581-582`:

```c
float v = scale * sqrtf(c[3 * i] * c[3 * i] + ...);
b[i] = v > 255.0f ? 255 : v < 1.0f ? 1 : (uint8_t)v;
```

Original `facify.cpp:2460-2466`:

```cpp
tf=Lixels[jo].Color.Len()*mul;
if (tf>255.) t=(unsigned char)255;
else if (tf<1.) t=(unsigned char)1;
else t=(unsigned char)floor(tf);
```

Same required `255/1` clamp and scale. Only a compact expression of the same byte conversion.

Target `facify.c:591-593`:

```c
for (k = 0; k < 3; k++) { c[k] = count > 0 ? sum[k] / count : 0.0; if (c[k] > top) top = c[k]; }
if (top * m > 255.0) m = 254.0 / top;
for (k = 0; k < 3; k++) out[k] = c[k] * m < 1.0 ? 1 : (uint8_t)(c[k] * m);
```

Original `facify.cpp:1098-1113`:

```cpp
tf=c.x(); if (c.y()>tf) tf=c.y(); if (c.z()>tf) tf=c.z();
if (mmul*tf>255.) mul=254./tf; else mul=mmul;
tf=c.x()*mul;
if (tf>255.) t=(unsigned char)255;
else if (tf<1.) t=(unsigned char)1;
else t=(unsigned char)floor(tf);
```

Same hue-preserving rescale (`254/top`) and floor/clamp, but target is a single loop over three components whereas original repeats the clamp three times. This is the closest **function-scale** paraphrase in `facify.c`; it is still a compact re-expression of a forced palette conversion.

### S14. Face merge kind comparison (`facify.c` vs `facify.cpp`)

Target `facify.c:158-162`:

```c
return a->sys == b->sys && a->tex == b->tex && a->agree == b->agree && a->ent == b->ent && a->cast == b->cast &&
       a->receive == b->receive && a->trans == b->trans && a->lit == b->lit && a->plane == b->plane;
```

Original `facify.cpp:977-983`:

```cpp
if (Triangles[i+first].TextureSystemIndex==f->TextureSystemIndex&&
    Triangles[i+first].EntityIndex==f->EntityIndex&&
    Triangles[i+first].CastShadows==f->CastShadows&&
    Triangles[i+first].ReceiveShadows==f->ReceiveShadows&&
    Triangles[i+first].Transparency==f->Transparency&&
    Triangles[i+first].LightMapValue==f->LightMapValue&&
    Triangles[i+first].SmoothingGroup==f->SmoothingGroup&&ntNodes<MAX_EDGES)
```

Semantically the same eligibility test for merging adjacent triangles (target adds plane, drops smoothing group, which is not a field in `ftri_t`). This is a list of forced face attributes, not copied structure; target uses a separate predicate function.

### S15. Dimmer-name prefix (`facify.c` vs `facify.cpp`)

Target `facify.c:778-779`:

```c
for (i = 0; name && i < 4; i++) if ((name[i] | 32) != (i == 3 ? '_' | 32 : dim[i])) break;
```

Original `facify.cpp:300-306`:

```cpp
if ((Dimmer[0]=='d'||Dimmer[0]=='D')&&(Dimmer[1]=='i'||Dimmer[1]=='I')&&
    (Dimmer[2]=='m'||Dimmer[2]=='M')&&Dimmer[3]=='_')
    strcpy(DimmerName,Dimmer);
```

Same forced four-character case-insensitive `dim_` test, target using a bit trick; original copies the whole name as-is too.

### S16. Transition flags and geometry constants (`level.c` vs `bspbin.c`; `geom.h`)

Target `level.c:353-356` maps transparency bits 0..10 to `0x2, 0x4, 0x80000, 0x800, 0x100000, 0x10000, 0x80, 0x2000000, 0x4000000, 0x8000000, 0x1000`. Original `bspbin.c:308-350` tests the same bits in the same order and ORs `FF_TRANSLUCENT`, `FF_TRANSLUCENT2`, `FF_COLORZERO`, `FF_NOCLIP`, `FF_NOGRAVITY`, `FF_MONSTERBLOCK`, `FF_INITSWIMMING`, `FF_DAMAGE1/2/3`, `FF_NODRAW`. The values and bit order are format-forced by `vr_defs.h`; target replaces the if-chain with an array.

`geom.h:8` defines `EPS_WORLD 1.0`, the same name/value as `original/bsp/bsptool.h:6` and `original/facify/facify.h:3`. Only the constant/name is shared; the vector helpers and `solve3` are independent (Original uses `Vect3` operators and 6x6 LU/back-substitution; target uses C arrays and Cramer's rule).

## 4. Verdicts by function group

Verdict scale: **independent** / **same algorithm in own expression** / **close paraphrase** / **copied**.

### `geom.h`

| Group | Target | Original analogue | Verdict |
|---|---|---|---|
| Dot, subtract, cross, mad, length, unit | `v_dot` etc. `geom.h:10-35` | `Vect3` operators, `Cross`, `Len`, `Norm` in `vect3.h/.cpp` | **independent**. Standard formulas; `v_cross` differs from `Vect3::Cross` in style and no in-place copy. |
| 3x3 solve | `solve3` `geom.h:37-50` | `GetTextureSystem`/LU/BackSub `geomhelp.cpp:70-242` | **independent**. Cramer's rule vs 6x6 LU; no copied expression. |
| Tolerance constant | `EPS_WORLD 1.0` | same constant in original headers | **same constant, forced**. No passage to rewrite. |

No close paraphrase or copying in `geom.h`.

### `tri.c`

| Group | Target | Original analogue | Verdict |
|---|---|---|---|
| Tokenization | `scan_line` `tri.c:17-44` | `GetStringToken`/`GetNextLine` `TR_READ.C:166-289` | **independent**. Target copies text once and cuts tokens in place; original strpbrk/strtok/strdup and global line pointers. |
| Table parsing | `parse_table` `tri.c:49-101` | `PushTable` `TR_READ.C:300-405` | **independent**. Target one pass with dynamic rows; original two passes over text and globals. Table structure is format-forced. |
| Entity parsing and lookup | `tri_parse`/`tri_value`/`tri_table`/`tri_column` `tri.c:103-208` | `PushEntity`/`TR_LoadTRIFile`/getters | **independent**. Arena/list design, different errors; column names/format semantics only. |

No real textual similarity to quote. Error strings (`"the file holds no entity"`, `"a table starts with type, title, rows, columns"`) do not match original messages (`"Entity not opened with brace"`, etc.). No rewrite needed.

### `mipgen.c`

| Group | Target | Original analogue | Verdict |
|---|---|---|---|
| 2x2 mip downsample | `mip_halve` `mipgen.c:10-34` | `Scale` `MIPGEN.POC:351-426` | **same algorithm in own expression** (S1). Forced semantics; different sampling order, loop structure and API. |
| Texture assembly/open | `tex_build`, `tex_open` `mipgen.c:36-82` | `BuildMIPMap` and `main` write path `MIPGEN.POC:225-343` | **independent / format-forced**. Header/offset arithmetic matches (S1) but target takes arrays and uses `outbuf`; original reads screen pixels and extracts filenames. |

No close paraphrase or copied body. No rewrite needed.

### `sprclip.c`

| Group | Target | Original analogue | Verdict |
|---|---|---|---|
| SFD encode/decode | `sfd_encode`/`sfd_decode` `sprclip.c:121-163` | `main`/`AddSprite` `SPRCLIP.POC:78-120,415-437` | **independent / format-forced**. Layout is mandated; target precomputes offsets, original seeks and patches. |
| Trim + add frame | `sfd_add` + `row_clear`/`col_clear` `sprclip.c:41-88` | `ShrinkBBox` `SPRCLIP.POC:313-407` | **same algorithm in own expression** (S2). Trim semantics forced; target scans whole rows/columns with helpers, original nested scans with goto labels. |
| Marked-box discovery | `sfd_add_marked` + `dot` `sprclip.c:90-119` | `ClipSprite` `SPRCLIP.POC:128-305` | **independent**. Target scans for a 2x2 marked corner and verifies edges; original finds the box from screen-centre scan, walks left/down edges, then checks anchors. Same output constraints, different algorithm. |
| Script and sheet helpers | `sfd_from_script`, `sfd_to_script`, `sfd_image_file` `sprclip.c:167-277` | no counterpart; original is an Animator plugin over `GetDot`/`SetFrame` | **independent**. New interfaces and sheet packing have no original text. |

No close paraphrase or copying. Error messages are reworded. No rewrite needed.

### `bsp.c`

| Group | Target | Original analogue | Verdict |
|---|---|---|---|
| `.ra1` read and entity handling | `read_faces`, `read_ra1`, `key_int` `bsp.c:88-223` | `Model::Read` `model.cpp:1689-1999` | **independent** for structure and parsing (**S4** free-order key echo only). Target stores corner points per face and interns names; original creates `Node`s, merges by texture/UV/normal, and passes entities through. |
| Geometry helpers | `texture_axes` `bsp.c:60-74` | `GetTextureSystem` `geomhelp.cpp:162-242` | **independent**. Both solve for M/N/P; target is three 3x3 solves, original 6x6 LU. |
| Filtering/plane setup | `is_bad`, `find_plane`, `repair_mapping`, `prepare` `bsp.c:227-292,349-364` | `GetPlanes`, `Triangle::IsBad`, `FixTextureSystem` `model.cpp:110-160,413-602,1560-1646` | **same algorithm in own expression** (S6, S8). Forced thresholds; target loops/per-triangle, original multi-pass and node merge. |
| Smoothing normals | `cell_of`, `smooth_normals` `bsp.c:294-347` | `Node::Cmp`/`NormalCmp`, `NormalFindNode`, `GetOutputIndecies` `model.cpp:51-95,333-362,2123-2195` | **same algorithm in own expression** (S9). Forced 0.49/smoothing rule; hash-grid vs sorted list; no UV/texture check. |
| Plane side, choose, split | `side_of`, `choose_plane`, `between`, `clip` `bsp.c:368-496` | `PlaneSide`, `DoBspRecur`, `SplitTri` `model.cpp:604-957,988-1510` | **same algorithm in own expression** (S7). Plane-selection formula is closest textual echo; splitting is simpler and differs in bad-triangle handling. |
| Tree build and node boxes | `node_box`, `split_node`, `build_tree` `bsp.c:515-637` | `DoBspRecur` `model.cpp:988-1510` | **independent** implementation; output preorder is behaviour-forced (target comment `bsp.c:603-604` explains the required order). Explicit job stack vs recursion. |
| `.ra2` write | `write_ra2`, `vkey_hash`, `vkey_t` `bsp.c:641-748` | `GetOutputIndecies`, `PrintBsp*`, `Write` `model.cpp:2123-2625` | **independent / format-forced**. Table/column names and keys forced; vertex dedupe uses a new hash keyed by float bytes instead of original normal-node merge. |
| Entry point | `bsp_build` `bsp.c:750-769` | `Model::Read/DoBsp/GetOutputIndecies/Write` and `main` | **independent**. |

The only passages I would call candidates for hygiene rewording are the free-order key reads at `bsp.c:201-203` (S4), not a copied body. No "close paraphrase" verdict for any function group.

### `facify.c`

| Group | Target | Original analogue | Verdict |
|---|---|---|---|
| Vertex welding | `cell_hash`, `weld` `facify.c:81-111` | `MergeWorldNode` `facify.cpp:557-595` | **independent**. Hash grid with 27-cell search vs size-sorted binary search; both forced `EPS_WORLD` merge radius. |
| Texture systems | `find_sys` `facify.c:116-152` | `FindTextureSystems`/`MergeTextureSystem`/`Cmp` `facify.cpp:178-196,716-874` | **independent**. Target per-plane linear chain and 3-corner UV comparison; original global list comparing M/N/P/ambient vectors with tighter tolerance. |
| Triangle merge | `same_kind`, `convex`, `merge` `facify.c:156-174,285-326` | `CheckConvex`, `MergeTriangles` `facify.cpp:909-1052` | **same algorithm in own expression** (S14). Greedy shared-edge convex merge is behaviour-forced; target uses `used` marks and a polygon array, original swaps triangles and mutates linked node lists. |
| Face splitting and storage | `tidy`, `emit_face`, `store_face`, `face_area`, `face_bounds` `facify.c:183-282` | `FindSplitFaces`, `SplitFace` `facify.cpp:2572-2857` | **same algorithm in own expression** for split limits (S11), but **independent** overall: splits geometry before lighting, not lit lixel arrays. |
| Lightmap grid/sampling | `light_grid`, `on_plane`, `clamp_to_face`, `blend_normal`, `light_face` `facify.c:332-407,523-574` | `LightMap::Init`, `GetMinDistToPoly`, `InterpolateNormal`, `LightIt` `facify.cpp:1777-1894,1729-1773,2066-2125,2981-3251` | **same algorithm in own expression** for grid sizing (S10); **independent** for clamping, barycentric normals, no oversampling/downsample, face-level light iteration. |
| Shadow blocking | `face_blocks`, `blocked` `facify.c:411-477` | `PolyBlock`, `GetFaceList`, `LightFace` shadow loop `facify.cpp:1914-2064,2184-2232` | **same algorithm in own expression** (ray/polygon block concept). Target ray-stack traversal per sample with bounding-sphere reject; original per-light face list and all-lixel tests. |
| Spot/attenuation | `cone`, `spot`, `light_point` `facify.c:479-521` | inline `LightFace` math `facify.cpp:2235-2333` | **same algorithm in own expression** (S12). Forced lighting math, refactored. |
| Light parsing | `read_light` `facify.c:750-793` | `Light::Read` `facify.cpp:287-347` | **independent** for parsing order/structure, **same forced semantics** (S15 `dim_` test). Target reads some spot keys in one condition and validates with `tri_*`; original reads in several blocks and sets `Omni=1` on missing direction/hotspot/falloff. |
| Tree/texture/node input | `read_tree`, `read_triangles` `facify.c:800-900` | `Model::ReadBsp`, `BspNode::Read`, `Triangle::Read`, `Node::Read` `facify.cpp:74-98,203-266,360-412,3260-3315` | **independent**. Format names/columns forced; target welds immediately and builds texture systems after read. |
| Face ordering/merge orchestration | `make_faces` `facify.c:903-942` | `Model::Facify`, `CountChildFaces` `facify.cpp:1055-1091` | **independent**. Target order is front, back, agree, disagree; original order is front, agree, disagree, back. Target computes `faces_below` bottom-up; original recurses. |
| Edge vertex insertion | `collect_uses`, `find_run`, `close_edges` `facify.c:598-684` | `MakeNewNodes`/`FindNodesOnEdge` `facify.cpp:598-702,1255-1678` | **same algorithm in own expression** (insert collinear vertices on edges). Target sort/binary-search by `(plane,ent,v)` vs original x-sorted node list and linked lists; target also caps at `VERT_MAX` and restricts to same entity. |
| Vertex colours | `vertex_color`, `to_color` `facify.c:587-594,686-709` | `MakeColor`, `MakeNewNodes` colour blocks `facify.cpp:1093-1132,1403-1593` | **same algorithm in own expression** for hue-preserving conversion (S13); **independent** for neighbourhood: target direct same-vertex/same-plane faces, original two-hop adjacent faces and small-lixel 3D distances. |
| `.vbm` level fill | `fill_level` `facify.c:946-1023` | `Write`/`WriteFaces`/`MakeNewNodes` `facify.cpp:3694-4349` | **independent / format-forced**. |
| Validation, orchestration | `run`, `facify`, `box_int` `facify.c:795-796,1025-1099` | `Go`, `Model::Process`, `SafeWriteFloatAsShort` | **independent** orchestration; `box_int` is forced short conversion (S5). |

No copied body or comment. The closest function-scale similarity is `to_color`/`MakeColor` (S13), but it is a forced conversion re-expressed compactly; I would not call it close paraphrase. If maximal conservatism is wanted, rewriting `to_color` with explicit per-channel clamping and adding a short independent derivation comment would reduce the visual echo, but it is not a copying finding.

### `level.c`

| Group | Target | Original analogue | Verdict |
|---|---|---|---|
| Level validation | `level_check`, `bad_name` `level.c:36-103` | no single original validator; `Sanity` calls scattered through `bspbin.c` | **independent**. Stronger checks than original. |
| `.VBM` write | `put_name`, `vbm_encode` `level.c:110-233` | `OutputModel` `bspbin.c:973-1265` | **independent / format-forced**. Same header/record order and quirk helpers (S5, S16) because the bytes must match; target patches offsets in an output buffer, original seeks. `put_name`'s `0xcd` is reverse-engineered shipped-file padding, not an original source expression: original writes 32 bytes from an uninitialised name tail. |
| `.VBM` read | `vbm_decode` `level.c:235-348` | no original `.VBM` reader in `bspbin.c` (only `TestOutput`) | **independent**. |
| Transparency/floor flags | `level_face_flags`, `trans_flag`, `level_floor_flag` `level.c:26-32,352-364` | `readFace` flag chain and `OutputModel` floor logic `bspbin.c:303-351,1083-1094` | **independent / format-forced** (S5, S16). Array replaces if-chain; bit order follows flag bits. |
| `.ra3` write | `open_table`, `add_bin`, `ra3_encode` `level.c:366-501` | `Model::Write` `facify.cpp:3821-4349` | **independent / format-forced**. Table names and required columns from BSPBIN's reader; target writes a smaller subset (`faces` has different order/omitted optional columns, `texture_systems` omits ambient columns), uses a single binary index table. |
| `.ra3` read | `columns`, helpers, `blob`, `ra3_tables`, `ra3_decode` `level.c:503-804` | `readTexture`/`readFace`/`ReadBsp`/`VR_Load` `bspbin.c:175-720,772-838` | **independent**. Generic table/column lookup vs per-record static column caches; target also reads into a level struct. |
| Actors and key/value dedupe | `level_actors` `level.c:572-623` | `VR_Load`, `CreatePolyobj`, `CreateActor`, `AddKeyValuePair` `bspbin.c:784-971` | **same algorithm in own expression** for two-pass actor collection and dedupe; **one verbatim data list** `skip[]` (**S3**). This is the one passage I would rewrite for provenance hygiene: reorder `skip[]` (or express it as an explicit bit/switch test). |
| Short conversion / helpers | `box_short`, `unit` `level.c:625-636` | `SafeWriteFloatAsShort` `bspbin.c:144-162`; normalization in `modelPrecalculate` | **same algorithm in own expression** (S5); forced format conversion and normalization. |

No copied function body, comment, or message. `skip[]` (S3) is the only verbatim literal sequence with free order. `level_actors` otherwise is rewritten.

## 5. Passages to rewrite, if any

Ranked by provenance hygiene, not by legal risk:

1. **`tools/assets/src/level.c:574`** — reorder the five skip keys, or replace the string list with five explicit `strcmp` tests, so it no longer mirrors `bspbin.c:878-886` in identical order. Keep the same membership; output is unchanged. This is the only verbatim data sequence with non-forced order.
2. **`tools/assets/src/bsp.c:201-203`** — optional: reorder the six `key_int` calls (and keep explicit comments/defaults), since their sequence mirrors `model.cpp:1776-1790` though no output depends on order. If preserving first-error behavior matters, leave it and note the similarity instead.
3. **`tools/assets/src/facify.c:591-593`** — optional only: if a reviewer treats compact rewrites of `MakeColor` as too close, add an explicit per-channel clamp loop or helper and a derivation comment. The current function is already own expression and the transform is forced; I would not treat it as a required rewrite.
4. **`tools/assets/src/{level.c:626-627,facify.c:795-796}`** — optional: one shared clamp helper would avoid the repeated textual shape of `SafeWriteFloatAsShort`, but clamp+ceil is dictated by the short field. Not a required rewrite.

No passages in `geom.h`, `tri.c`, `mipgen.c`, or `sprclip.c` require rewriting on similarity grounds.

## 6. What I did NOT compare

- I did not compare binaries, disassembly, RTTI, or compiler metadata. I used only the checked-in recovered source files under `original/`.
- I did not run the tools, the test suite, `make`, or any byte-for-byte output comparison. This is a source-text comparison, not a behavioural equivalence or regression audit.
- I did not compare the remaining `tools/assets/src` modules (`assettool.c`, `common.c`, `formats.c`, `image.c`, `mid2strm.c`, `safepath.c`, `seqman.c`, `vpk.c`, `vpktool.c`, or any headers other than the seven targets). In particular, `tri.c` helper functions `array_room`, `parse_i32`, `parse_f32`, `arena_*`, and `tool_fail` were not compared with their originals.
- I did not exhaustively compare every original support file: `TR_WRITE.C`, `TR_READ.H`, `TR_STRUC.H`, `tr_write.*`, `bsptool.h` beyond constants/structures, or unused/comment-out code. I did read the relevant `TR_READ.C` parser and `geomhelp.cpp`/`vect3.cpp` for the target helper comparisons.
- I did not compare `facify.cpp`'s downsample/oversample/kernel code, `PackLightMaps` (Meat mode), or Meat-mode output tables with the target's simplified pipeline; the target does not implement them. The README/FIXES notes about simplifications were not audited for accuracy.
- I did not compare `bspbin.c`'s `TestOutput`, `modelPrecalculate` formulas beyond the normalisation/floor/actor paths, or `vbmcoll`/other tools not present in the scope.
- I did not compare against id Software/Raven relatives, other recovered trees, prior research notes, or external sources. I did not assess copyrightability, merger doctrine, licence terms, or legal liability; the verdicts above are technical similarity judgements only.

---

Resolution (coordinator, 2026-12-23): the one verbatim data run (S3, the five skipped keys) is now in
alphabetical order. The optional items are left as they are.
