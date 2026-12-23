# The run-length codec of compressed `.VPK` entries

**Status:** `confirmed` by observation of the shipped packs and of the existing tool.
**Purpose:** the specification `src/asset/vpk.c` is written from.

How this note was made: from the prose of `vpk.md` and `vpack-writer.md`, from the 1,184 compressed
entries of `TNP.VPK` next to their uncompressed bytes, and by feeding chosen inputs to the earlier
build of the codec and looking only at what came out. Neither the recovered packer source nor the
earlier C code was used. All byte strings below are hexadecimal and are real results.

## 1. Stream

| offset | size | content |
|---:|---:|---|
| 0 | 1 | escape group, `0..7` (the older notes call it the sentinel) |
| 1 | 1 | always `01` |
| 2 | 4 | size of the original data, little-endian, unsigned |
| 6 | n | tokens |
| 6+n | 1 | end mark `97` |

The smallest stream is 7 bytes. There is no checksum and the stream does not hold its own length.

## 2. Groups and tokens

The top three bits of a byte put it in one of eight **groups** of 32 neighbouring values: group 0 is
`00..1F`, group 1 is `20..3F`, and so on up to group 7, `E0..FF`. Each stream gives up one group, the
escape group `g`, for run tokens. With `base = 32 * g`, the next byte `t` of the stream is

- a **run** if it is in `base .. base+31`: `t - base` is the number of copies and the following byte
  is the value to copy. Two bytes in the stream.
- a **literal** otherwise: it stands for itself. One byte in the stream.

A data byte that lies in the escape group therefore cannot be a literal. It is always written as a
run, even when it occurs once (count 1). Values after a run token are free: any byte, also one of
the escape group.

## 3. What the encoder writes

**Escape group.** The group with the fewest data bytes. Among equals the lowest number wins, so
unused groups are preferred by themselves and the first unused one is taken. No data: group 0.

**Tokens.** The data is cut from the front into maximal pieces of equal bytes, each at most 31 long.

- piece of 2 to 31 bytes: a run token. Also for 2, where two literals would be no longer.
- piece of 1 byte: a literal, or a run of 1 if the byte is in the escape group.

A long stretch gives pieces of 31 and one rest; if the rest is a single byte it follows the
piece-of-1 rule.

**Lead-in.** If the escape group is 0 and the first data byte is not `00`, the tokens start with
`00 00`, a run of 0 copies of `00`. It has no effect on the decoded data, but the shipped streams
have it (`TEXTURES\SP01.TEX` and `TEXTURES\WIND02.TEX`, the only two with group 0), so it must be
written to get the same bytes. It never occurs with another escape group, nor when the data starts
with `00` (checked with 200,000 inputs). This is the only count of 0 the encoder writes.

**Bound.** Every piece costs at most two bytes, so `2 * size + 9` bytes always suffice.

**No data.** The encoder refuses an empty input (result 0). It also gives 0 if the output buffer is
too small.

### Examples

| data | stream | shows |
|---|---|---|
| `41 42 43 43` | `00 01 04000000 00 00 41 42 02 43 97` | group 0 is the first unused one; lead-in; pair as a run |
| `00` | `01 01 01000000 00 97` | group 0 is used, so 1 is the escape group and `00` is a literal |
| `00 20 40 60 80 A0 C0 E0` | `00 01 08000000 01 00 20 40 60 80 A0 C0 E0 97` | all groups equal: 0. The byte `00` needs a run of 1; it comes first, so no lead-in |
| the same and `00 00 00` | `01 01 0B000000 00 21 20 40 60 80 A0 C0 E0 23 00 97` | now group 1 is the first of the smallest; base is `20` |
| 32 times `41` | `00 01 20000000 00 00 1F 41 41 97` | 31, and the rest as a literal |
| 40 times `41` | `00 01 28000000 00 00 1F 41 09 41 97` | 31 + 9 |
| `97` | `00 01 01000000 00 00 97 97` | a data byte `97` is an ordinary literal |
| `00 20 40 60 A0 C0 E0`, 23 times `41` | `04 01 1E000000 00 20 40 60 A0 C0 E0 97 41 97` | group 4: the token for 23 copies is `97` too |

## 4. What the decoder accepts

The end is found by counting output, not by looking for `97`: the last two examples show that `97`
can be a literal or a run token. The decoder takes tokens until the size from the header is reached;
the next byte must then be `97`.

Rejected (result -1, the output buffer is then undefined within the declared size):

- fewer than 6 bytes; escape group above 7; second byte not `01`;
- declared size larger than the output buffer (checked before anything is written);
- the stream ends before the size is reached, or between a run token and its value;
- a run that goes past the declared size;
- the byte after the last token is missing or is not `97`.

Accepted:

- a run of 0 copies, of any value and at any place, not only as the lead-in: two bytes are consumed
  and nothing is written. After `00 01 03000000`, the tokens `00 41 02 42 43` give `42 42 43`. One
  that follows the last data byte is not a token any more, since the size has been reached;

and, although the encoder never writes them:

- bytes after the end mark; they are ignored;
- declared size 0 with the end mark next: result 0;
- single bytes written as runs of 1, or a stretch divided in another way.

Asking only for the size needs the first six bytes and checks only them. A size that a 32-bit
`long` cannot hold is reported as a rejected stream.

## 5. When an entry is compressed at all

The pack writer tries the codec on names ending in `.TEX` and `.SFD` only. It keeps the stream if

    4 * stream size < 3 * original size

that is, if more than a quarter is saved; otherwise the original bytes are stored and the entry's
type byte is 0. The comparison is exact. Rounding the saving to whole percent first and asking for
more than 25 would be a different rule (it needs 26 %) and is wrong: a shipped entry is compressed
with 25.04 % saved. The best saving among the 499 stored `.TEX`/`.SFD` entries is 24.97 %.
Checked with 8,151 files around the limit, 30 of them at exactly 25 % (stored).

## 6. Shipped data

`TNP.VPK` has 1,184 compressed entries; encoding their decoded bytes again gives the stored bytes
for all of them. Escape groups 0 to 7 occur 2, 248, 69, 191, 76, 328, 54 and 216 times.
`MAPS.VPK` has no compressed entry.
