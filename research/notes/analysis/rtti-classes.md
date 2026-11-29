# RTTI classes — tnp.exe

**Source:** `retrokit classes` → `decomp/classes.txt`. **Date:** 2026-11-29.

## Headline: 57 RTTI classes, **all** MSVC C++ runtime — zero engine classes

`retrokit classes` recovered **57 classes with RTTI**. Every one is a Microsoft C/C++ runtime (CRT/STL) type. There are **no** engine-authored C++ classes (no `Vp*`, `DR_*`, `VR_*`, actor/poly/surface classes).

**Confidence: confirmed** — filtered `classes.txt` for any class not matching `std::` / `?$…@std@@` / `exception` / `type_info`; result set is empty.

### Implication for the engine's language
The Vampire engine game code is **C, not C++**. This matches the source-file evidence (all engine modules are `.c`: `Vampire.c`, `Vp_main.c`, `dr_draw.c`, …) and the procedural `PREFIX_Function` naming (`MM_Malloc`, `SEQ_SetState`, `VP_RenderActor`). C++ appears only as statically-linked CRT/STL, pulled in by a small amount of C++ usage (in-memory text formatting via `strstream`/`istrstream`/`ostrstream`, and locale machinery).

## Class inventory (grouped)

| group | classes | engine meaning |
|---|---|---|
| **Streams** | `basic_streambuf`, `basic_filebuf`, `basic_istream`, `basic_ostream`, `basic_iostream`, `basic_ios` (char + wchar), `strstream`, `istrstream`, `ostrstream`, `strstreambuf` | in-memory text formatting / parsing (config, console, script text). `basic_filebuf` ⇒ file iostreams used somewhere. |
| **Locale facets** | `locale`, `locale::_Locimp`, `locale::facet`, `ctype`, `collate`, `codecvt`, `num_get`, `num_put`, `numpunct`, `moneypunct`, `money_get`, `money_put`, `messages`, `time_get`, `time_put`, `ctype_base`, `messages_base`, `money_base`, `time_base`, `_Mpunct` | locale-aware formatting; largely CRT static-init baggage from `<iostream>`/`<locale>` linkage, not necessarily engine logic. |
| **Exceptions** | `exception`, `bad_alloc`, `bad_cast`, `logic_error`, `length_error`, `out_of_range`, `runtime_error`, `ios_base::failure` | C++ EH present (CRT); engine itself uses `__cdecl` + error helpers (`FUN_0047f190`/`FUN_00439c00`), not C++ exceptions. |
| **RTTI infra** | `type_info` | MSVC RTTI runtime. |

## Vtable / code footprint
- Vtables live in `.rdata`: `0x4e576c … 0x4e6614`.
- Virtual-method implementations span `0x40dce0 … 0x4db390` — i.e. a large contiguous block of `.text` is CRT/STL, not engine code. This is the main reason the module map (module-map.md) leaves ~3900 functions unmapped: a big fraction of the 3981 functions are C++ runtime, not Vampire engine modules.
- `retrokit classes --names` named **232 virtual methods** (applied during `retrokit names`); these are CRT methods, so they are intentionally **not** in `names_seeds.csv` (low engine value).

## Open questions
- Which engine code actually instantiates `strstream`/`istrstream`? Tracing the `strstream` vtable (0x4e5f9c) / `istrstream` (0x4e5f94) callers would identify the text-formatting subsystem (likely config/script parsing). Raise confidence on the "C++ only for text formatting" claim.
- Whether any engine object uses C++ EH at all (the presence of `bad_alloc`/`length_error` vtables may be pure CRT linkage).
