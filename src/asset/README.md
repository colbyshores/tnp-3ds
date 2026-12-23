# `src/asset` — libasset: the shared VPK container + sentinel-RLE codec

One implementation of the Vampire/Nightdive pack format, used by **both** the
engine (through `src/engine/resource`) and the host tools
(`tools/assets`). Before this library existed the format was implemented twice —
once in `tools/assets/src/vpk.c` and again in any engine slice that needed a
pack — and the two copies drifted on exactly the details that decide whether a
real archive opens: the output-driven RLE loop, the terminator test, and the
index arithmetic.

SPEC SOURCE: `research/notes/formats/vpk.md`, `research/notes/formats/vpack-writer.md`,
`research/notes/analysis/resource-layer.md` §3–§8.

## Why it is a separate library

`libasset.a` is **pure computation over memory buffers**:

- it performs **no file I/O** — callers hand it a `[48-byte header][index records]`
  image and caller-owned output buffers;
- it **allocates nothing** — every output is a caller-provided buffer or a
  pointer into the input image;
- it touches **no platform API**. `nm -u libasset.a` shows only
  `memcmp memcpy memset strrchr` and `__stack_chk_fail`.

That last property is what keeps the engine boundary honest: an engine subsystem
may link a codec, but a codec that opened files or called `malloc` would smuggle
platform calls past the PAL. Verified by `tests/check_engine_boundary.sh`.

Because it is allocation- and I/O-free, the same object can be linked into the
engine (PAL-backed), the CLI tool (stdio-backed), and the parity harness
(Python re-derivation cross-checks the same numbers) without a porting layer.

## API (see `vpk.h` for the contract on each function)

| group | entry points |
| --- | --- |
| header / index parse | `vpk_parse_header`, `vpk_parse_index`, `vpk_archive_find` |
| record codecs | `vpk_index_record_parse`, `vpk_index_record_write`, `vpk_header_write` |
| payload | `vpk_entry_data`, `vpk_decode_entry`, `vpk_entry_uncompressed_size` |
| sentinel RLE | `vpk_rle_choose_sentinel`, `vpk_rle_compress`, `vpk_rle_decompressed_size`, `vpk_rle_decompress` |
| names | `vpk_normalize_name`, `vpk_ext_is_compressible` |
| diagnostics | `vpk_status_text` |

Two contracts worth knowing before calling anything:

1. **Two-pass decompression.** `vpk_rle_decompressed_size` reads the declared
   size from the 6-byte container header, then `vpk_rle_decompress` fills a
   buffer of exactly that size. The decoder is **output-cursor driven** — it
   fills until `oSize` bytes exist and only *then* requires the next input byte
   to be `0x97` (`CCompressor::Decompress`, `research/sources/vpacksrc/VPACK.CPP:865-912`).
   A decoder that scans the input for `0x97` decodes past the terminator and
   silently returns the wrong length; that bug produced 213 bogus `.TEX`
   failures in the parity harness before it was caught.
2. **The codec's failure value is `-1`** (`VPK_ERR_REJECTED`), pinned so it
   matches the tool suite's assertions. Container failures keep `vpk_status`
   codes; the codec does not subdivide *why* a stream was rejected because no
   caller can act on the difference.

## Build and test

```sh
make          # -> libasset.a
make test     # tests/test_asset.c — 104 synthetic checks, 0 failures
make check-core   # nm -u gate: only <string.h> helpers may be undefined
```

`tests/test_asset.c` is synthetic only (no game data, no paths compiled in) and
covers: header/index acceptance and rejection, record round-trips, name
normalisation, sentinel choice and the >25 % gate, RLE round-trips and every
rejection path, and payload decode against a hand-built archive. It is clean
under `-fsanitize=address,undefined`.

The **real-archive** validation lives with its consumers, because it needs the
archives as arguments:

- `tools/assets` — `make test` (167 checks), `vpktool validate` (TNP.VPK
  1686/1686, MAPS.VPK 23/23), and `vpktool repack --keep-title`, which
  reproduces **both shipped archives byte-for-byte**. That repack is the
  load-bearing oracle: codec, sentinel choice, compression gate and index layout
  must all be right simultaneously for the output to compare equal.
- `src/engine/resource/tests` — mounts a user-supplied pack through the engine
  API and compares extracted bytes with `vpktool get` (see that README).

## Provenance

The sentinel-RLE codec is a C port of `CCompressor::ChooseSentinel / Compress /
Decompress` in the recovered `VPACK.CPP` (Raven Software, "(c) 1997 Raven
Software Corp."), which states no licence, so it is not GPL (`docs/CONFORMANCE.md`, open questions). Everything
else is derived from the Phase 1/2 written specs.
