# tools/hd - remade wall and floor textures

**The finished pictures are in the repository, `assets/hd`** (710, 60 MB; the owner's decision of 2026-12-25), because the upscale needs a
graphics card and hours. `packs.sh OUT GAME` makes the packs of them on any machine, and `make package` of the 3DS build calls it.
The pictures are made of the game's own textures. Those themselves, and everything between the steps, are not in the repository; the
working folder is `research/artifacts/hd-textures/work` (ignored by git), or `TNP_HD`.

| Step | |
|---|---|
| `census.c` | which map uses which texture, how much of it, how often it repeats (`usage.tsv`) |
| `art.py` | reads the originals; `sheet.py` makes contact sheets of them, the most used first |
| `hd_materials.tsv`, `hd_rules.tsv` | sorted by eye: what each texture is; exceptions and why |
| `up.py` | the plain upscale (RealESRGAN x4plus, twice). The only step on the graphics card, and only below Turok 2's `tools/gpu_job.py` |
| `finish.py` | the fine relief of the material, the original's colours, seams, outlines; `--compare` shows old and new |
| `store.py` | the finished pictures into `assets/hd` |
| `packs.sh` | both packs from there, with what it needs of your copy of the game |
| `pack.py` | ETC1 / ETC1A4 with all smaller sizes into one file, `Textures/HD.pak` beside the game's packs; `--original` makes `Textures/Original.pak` from the game's own textures |

The game reads a pack where the menu says "Textures HD" (`src/engine/gpu/gpu_pack.c`): sizes up to 256 on an Old 3DS, 512 on a
New one, 1024 on the PC, and smaller where memory does not allow it, first for what covers the least of the map.

The recolouring tables (`.TBL`) are for sprites only; no wall or floor texture is ever recoloured. 807 of the 1,032 textures are on
the maps, and 200 of them cover 95 % of all surfaces.
