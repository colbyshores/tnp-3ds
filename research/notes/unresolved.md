# Take No Prisoners — Unresolved / Established-Unavailability Log

**Compiled:** 2026-11-29. Records items that remain unavailable, **with the evidence of what was tried**, and items previously blocked that were resolved this session.

---

## RESOLVED this session

### 1. `mtools.zip` — Wayback copy is a dangling record; recovered from an alternate source
**Prior state:** `research/artifacts/mtools.zip` was 4,660 B of HTML (Wayback replay error page), capture `20240702220907`, digest `5E3SAKYHKOH5Z4OQO45PMOGPFXIKNJDP`.

**Wayback evidence (unavailable via Wayback):**
- CDX `thebaratusii.com/vampire/files/tools/mtools.zip` lists two records: `20240702220907` (`application/zip`, status 200, digest `5E3SAKYHKOH5Z4OQO45PMOGPFXIKNJDP`, length 1,088,986) and revisit `20250824165911` (same digest). `filename`/`offset` fields are **null** → the index entry has no resolvable WARC location (dangling).
- Raw replay attempts, all → **HTTP 404** (`x-ts: 404`, body "The Wayback Machine has not archived that URL"; `PetaboxLoader3.datanode` ~12.6 s then fail):
  - `…/20240702220907id_/…mtools.zip` (×2)
  - `…/20250824165911id_/…mtools.zip` (×2)
  - `…/20240702220907if_/…` and `…/20240702220907/…` (plain)
- Live origin `thebaratusii.com/vampire/files/tools/mtools.zip` and `…/vampire/tools.html` → **HTTP 404** (site/vampire section offline).

**Resolution:** the Internet Archive **item** `mageslayer-tnp-tools` (a mirror of the Workshop tools) hosts a working `mtools.zip`.
- Downloaded `https://archive.org/download/mageslayer-tnp-tools/mtools.zip`
- **Verified:** `Zip archive data`, 1,093,246 B, SHA-256 `f4ad94462d1261c327d18fe3a4c5c68b2cf0d9fda8158ef0c16e608d382d085d`.
- Saved to `research/artifacts/mtools.zip`; extracted to `research/sources/mtools/` (15 files incl. `TOOLS.DOC`).

### 2. Steam technical guide — prior HTTP 429 was transient
`https://steamcommunity.com/sharedfiles/filedetails/?id=2995911675` returned **HTTP 200** (192,406 B) on a single polite retry with a browser UA + `?l=english`. Saved to `research/web/steam-guide-2995911675-20261129200334.{html,txt}`. (Wayback had no capture — 404 — consistent with the earlier note.) Content is a player walkthrough but confirms engine facts (Quake-1 lineage, 4 damage types, IPX multiplayer).

### 3. VPKView nested InstallShield payload — extracted
`_SETUP.1` is InstallShield 4.x **compressed** format (magic `13 5d 65 8c`), which `unshield` (built 1.6.2 from source), `7z`, and `cabextract` all reject; `innoextract` unavailable; no root to apt-install. **Resolved** by running the 16-bit `SETUP.EXE` under Wine 9.0 + Xvfb, driven to completion with `xdotool`. Payload captured to `research/sources/vpkview_extracted/`: `VPKView.exe` (365,568 B, `3aedceb3…`), `vpkview.txt` (author doc), `SETUP.INI` (build metadata). Documented in `sources.md` §A.

---

## STILL UNAVAILABLE

### 4. Original retail `TNP.mds` disc image — not located
**Goal (spec §Blocked):** the retail CD image (CloneCD `.mds`/`.mdf`).
**Tried:**
- archive.org `advancedsearch` `title:("take no prisoners")` → only `cdrom-take-no-prisoners-demo` (demo ISO), `setup_take_no_prisoners_1.2_85455` (v1.2 patch exe), `manual_20250712` (manual). No retail `.mds`/`.mdf`.
- GitHub repo search `take+no+prisoners`, `take+no+prisoners+demo` → no disc image.
**Closest found:** `TNP_DEMO_I.ISO` (official demo, ISO 9699, `a0cb7c00…`) — recovered; contains a sibling `tnp.exe` and loose native format files. The retail disc image remains unfound. Modern distribution is GOG (app `take_no_prisoners`) / Steam (app `2464670`) — not raw `.mds`.

### 5. `mtools.zip` via Wayback specifically — remains unavailable
Even though mtools was recovered from archive.org, the **Wayback** capture of thebaratusii `mtools.zip` is still a dangling record (evidence in §1). Do not re-attempt the Wayback raw URL; use the archive.org item.

---

## RETRIEVABLE LEADS (recorded, not downloaded — binary-only game content)

All confirmed present in the Wayback CDX (status 200) with digests; retrievable via `…/web/<ts>id_/<url>` if needed. Not pulled this session to avoid pulling large non-redistributable game binaries; they are engine-predecessor distributions (MageSlayer/Necrodome), relevant mainly for VPK/sprite format cross-checks (VPKView reads MageSlayer VPKs).

| File (thebaratusii `files/…`) | Wayback ts | digest | size |
|---|---|---|---|
| `sharew/magedemo.zip` | 20250824170129 | `HHMRDQG4MWZESKBC7N5223TO6DMVGUD7` | 8,969,425 |
| `sharew/MAGESLAY_6_7_1997.zip` | 20250824170121 | `QED4VA4JXQGU3Z7LXTQP3AIPF6XAPOU4` | 5,808,094 |
| `sharew/NECRDOME_E3.zip` | 20250824170125 | `F7UYBEFZTE6OCR2VW55RQOIB5NMIVW6Z` | 4,121,077 |
| `sharew/NECRO_1996-08-21_both.zip` | 20250824170133 | `NKO2J36WBUBIENXZISWODRIUM4SMJWO5` | 30,674,868 |
| `sharew/necro_sw.exe` | 20250824170127 | `X2UASM55H54A4R7PE2MYXDTU63W7OQ75` | 7,860,236 |
| `sharew/necro_sw_40.exe` | 20250824170131 | `VOW7NQNEWPFJE3KAMNEXIQ55W6BZ3DC3` | 7,843,215 |
| `sharew/nswpatch.exe` | 20250824170123 | `JQAGAAT77ZJ7WPMDV4JK5PQ3NCIOIJVY` | 346,981 |
| `ms/patches/mage11.exe` | 20250824170657 | `J7L6HMHZVIZTOQUKF6VY7MNXRFMHPO5W` | 1,388,089 |
| `tnp/misc/vtake.mov` (TNP trailer) | 20250824170415 | `QHNMECTQYM463YTEHPAAASCHF4Z7WTGO` | 30,092,878 |

Other un-pulled leads: archive.org `setup_take_no_prisoners_1.2_85455` (v1.2 patch, 121 MB — possible third `tnp.exe` build); archive.org `manual_20250712` (TNP manual, OCR text); archived `ravensoft.com` (Wayback `19980121093049`) and `mageslayer.telefragged.com` (Wayback `19980109221526`); `raven-05.narod.ru` (Raven fansite/archive); `ettingrinder.youfailit.net`.

---

## Notes on method / politeness
- Wayback CDX used with `matchType=prefix` and `collapse`; small sleeps between requests; no host hammered (≤ a handful of retries on web.archive.org, all 404s were genuine dangling records, not rate limits).
- Every downloaded archive verified with `file` + `sha256sum` before saving; no HTML was saved as `.zip` (the earlier `mtools.zip` HTML stub was overwritten only after a verified ZIP was obtained).
- Wine/Xvfb/xdotool used only to run the 1997 installer for legitimate payload extraction.
