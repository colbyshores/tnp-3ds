# TRI / `.ra` — Raven Textual Intermediate (map interchange)

**Status:** `confirmed` grammar (recovered reader/writer source).
**Primary source:** `research/sources/rtsource/bsp/TR_READ.C`, `TR_READ.H`, `TR_STRUC.H` ("Generic-TRI format reader", Chris Hargrove, (c)1996 Raven Software — `TR_STRUC.H:6`).
**Consumers:** `bsp` (builds `.ra2`), `facify` (lighting → `.ra3`), `bspbin` (`.ra3` → `.vbm`).

## Grammar (text format)

Whitespace/CR/LF/tab-delimited tokens; quoted `"..."` tokens allowed (`TR_READ.C:171-233`, `235-310`).

- **File** = sequence of **entities**, each `{ ... }` (`TR_LoadTRIFile` `TR_READ.C:498-540`; `PushEntity` `:436-496`).
- **Entity body** = lines of either:
  - a **key/value pair**: `key value` (value may be quoted) → `PushKeyValue` (`TR_READ.C:466-472`), or
  - a nested **table**.
- **Table** = `{` on its own line, then a **specifier row**, then data rows, then `}` (`PushTable` `TR_READ.C:324-434`). Specifier row tokens:
  ```
  <tabletype> <title> <numrows> <numcolumns> <colkey0> <colkey1> ...
  ```
  (`TR_READ.C:358-383`). `numrows`/`numcolumns` may be `-1` (unknown → count rows until `}`, `TR_READ.C:402-430`).
- Each data row is one whitespace-separated line; columns are read positionally (`TR_FastGetTableEntry` `TR_READ.C:679-706`).

## Binary sidecar

A table whose `title` begins with `!` is a binary blob table (`bspbin.c:677`). `TR_FilenameToBinary` maps the `.ra` filename to a sibling binary file (`TR_READ.C:967-985`); within that table, column 1 = byte offset, column 2 = size (`TR_GetBinaryDataPre` `:998-1012`, `TR_GetBinarySize` `:987-996`). Lightmap/dimmer pixel data is stored this way (`bspbin.c:692-712`).

## In-memory model (`TR_STRUC.H`)

- `tr_keyvalue_t {char *key; char *value; next}` (`:16-20`).
- `tr_table_t {tabletype, title, numrows, numcolumns, columnkeys[], data[], next}` (`:24-32`).
- `tr_entity_t {keyvaluestack, tablestack, next}` (`:36-40`).
- `tr_binary_t {table, fp, Read, Offset, Number}` (`:44-50`).

## Pipeline stages (`.ra1` → `.ra2` → `.ra3` → `.vbm`)

- `bsp` (`bsptool.h`, `model.cpp`): reads source geometry, builds BSP tree, emits `.ra2` (triangles/planes/nodes). `Model::Read/Write/DoBsp` (`bsptool.h:222-224`).
- `facify` (`facify.h`): reads `.ra2`, runs radiosity/lighting (`Model::Facify`, `LightIt`, `ProcessLight`, `LightFace` — `facify.h:421-444`), emits `.ra3` (faces + lightmaps + dimmers).
- `bspbin`: reads `.ra3`, requires entity `classname == "bsp-faces-light"` with `version == 3` (`bspbin.c:790-797`), emits `.vbm`.

## `.ra3` table titles consumed by `bspbin` (`bspbin.c:539-627`)

`textures`, `world_vertices`, `planes`, `texture_systems`, `faces`, `light_maps`, `BspNodes`, `PolyEntities`, `Dimmers`, `DimmerMaps`. Column keys per table are enumerated in the `read*` functions (`bspbin.c:175-465`) — e.g. faces use `plane, normal_agree, texture, texture_system, light_map, transparency, nverts, wverts..., colors...` (`bspbin.c:284-293`).

## Open questions

- `.ra1`/`.ra2` exact table sets differ from `.ra3`; only the `.ra3` consumer is fully visible here. Recover `bsp`/`facify` writers (`TR_WRITE.C`, `facify.cpp`, `model.cpp`) for the producer-side column orders.
- Whether TNP shipped any `.ra` files (likely not — shipped maps are `.vbm`). This format is an editor/compile-time interchange, not a runtime format.
