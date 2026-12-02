# Reference oracle — original *Take No Prisoners* under Wine

Captured 2026-12-02. Goal: ground-truth frames of the **original** `tnp.exe`
(Vampire engine, Raven/Red Orb, 1997) so the port's `tnp_engine --dump-frame`
renders can be diffed against the real thing.

## Verdict

**The original renders under Wine: YES.** Genuine game content was captured —
main menu, skill select, and a real in-game level (the COMPANY territory start
room, full HUD). No frame here is fabricated or hand-drawn; every saved PNG is a
direct `import -window root` grab of the Wine window, verified by reading it back
(dimensions, distinct-colour count, and visual inspection).

## Environment

- Wine `9.0` (`/usr/bin/wine`), isolated prefix `WINEPREFIX=/tmp/kilo/wine-tnp`
  (created with `wineboot --init`). `WINEDEBUG=-all`.
- Display: **`Xvfb :199 -screen 0 640x480x24`** (the task suggested `:99`, but
  `:99` was already held by another agent — `X99` socket present — so a free
  display was chosen per the private-X-display isolation pattern).
- Capture: ImageMagick `import -window root`. Input: `xdotool` (no window
  manager on Xvfb, so windows land at 0,0 and `import -window root` grabs the
  game directly).
- Scratch run dir: `/tmp/kilo/tnp_ref/full` (a copy of the full install — see
  below). Nothing was written into the read-only extracts or `TC/`.

## Assets used

The `research/bin/tnp_z_extract/` is a **partial** extract (only `tnp.exe`,
`TNP.VPK`, the three `.dem`s, `tnp.cfg`). It is missing data the engine needs.
The **full retail install** is `/mnt/nas/Development/Take_No_Prisoners/TC/`
(`TNP.VPK` md5-identical to the extract's, plus `MAPS.VPK`, `TNP/AVIS/*.AVI`
movies, `Music/`, per-player save dirs `0/`,`1/`). The scratch run dir was built
by copying `TC/` data + the extract's `tnp.exe` + demos into `/tmp/kilo/tnp_ref/full`.

## Boot blocker chain (and the fix)

Running `wine tnp.exe -playdemo demo1` from the partial extract booted the engine
but hit a fatal, in this order:

1. Dialog: *"The movies were not found. Restart with Take No Prisoners CD in
   drive for movies. Do you wish to continue?"* (OK/Cancel) — non-fatal, click OK.
2. Dialog: *"For best performance, set your desktop to 256 colors. Other settings
   may cause unpredictable results on some computers. Continue?"* (OK/Cancel) —
   Xvfb is 24-bit; click OK.
3. Dialog: **`RES_MAN: Unable to locate default resource 'DEFAULT.AVI'.`** (OK) →
   then **"Fatal Error...Shutting down"**. **This is fatal.**

`DEFAULT.AVI` is a boot-time "default resource" the resource manager loads
alongside `DEFAULT.TEX/.WAV/.RPC/.MDS/.TBL/.SFD`. It is **absent from our entire
data set**: not in `TNP.VPK` or `MAPS.VPK` (checked the file tables), not in the
unpacked VPK tree (`unpacked/TNP/` has every other `DEFAULT.*` but no
`DEFAULT.AVI`), and not a loose file in `TC/`. Per the recomp project's
`game/distrib.cfg`, the real install places it at `tnp/DEFAULT.AVI` from the
disc's `PROGRAM/TNP/` directory — a loose disc file we do not have (no CD image
`.mds/.mdf/.cue/.iso` exists on this machine).

**Workaround used:** `DEFAULT2.AVI` (a real 640x480 RIFF AVI that *is* in
`TNP.VPK`) was copied to `TNP/DEFAULT.AVI` (and the run root) purely to satisfy
the resource-manager boot check. With that placeholder present, the engine boots
past the fatal and renders normally. **The level/menu frames below are genuine
original-engine output** — the placeholder is only a boot asset, it is not drawn
in any saved frame. To reproduce faithfully without a stand-in, obtain the real
`DEFAULT.AVI` from the retail CD (`PROGRAM/TNP/DEFAULT.AVI`).

`-playdemo demo1` is **not** a valid switch for this engine (it is Vampire, not
stock Quake) — it is silently ignored and the game drops to the main menu. Demos
were not played back (see demo→map mapping below for how the maps were derived
without playing them).

## Exact commands that worked

```bash
# 1. private display (use a FREE number; :99 was taken)
Xvfb :199 -screen 0 640x480x24 -nolisten tcp &
export DISPLAY=:199

# 2. isolated prefix
export WINEPREFIX=/tmp/kilo/wine-tnp WINEDEBUG=-all
wineboot --init

# 3. stage a writable copy of the FULL install + the exe + a DEFAULT.AVI stand-in
#    (TC/ data + tnp.exe + demos), then:
cp <somewhere>/DEFAULT2.AVI  <rundir>/TNP/DEFAULT.AVI   # boot-check placeholder
cd <rundir>
wine tnp.exe -playdemo demo1     # lands on main menu after the 3 dialogs

# 4. dismiss the two startup dialogs (click OK), then drive the menu with xdotool:
GID=$(xdotool search --name "Take No Prisoners" | head -1)
xdotool windowfocus $GID
xdotool key --window $GID Return          # Single Player
xdotool key --window $GID Up; xdotool key --window $GID Up   # -> Recruit
xdotool key --window $GID Return          # load level (COMPANY)

# 5. grab frames
import -window root frame.png
```

The two startup dialogs are dismissed by clicking their OK button (screen coords
~`275,285` for the two-button dialogs). The game's own menus respond to
`xdotool key --window $GID <Key>` after `windowfocus`.

## What appeared, and frame timings

All frames 640x480 (the engine ran at desktop resolution under Xvfb, not its
320x200 default — see caveat). Distinct-colour counts from `convert -format %k`.

| file (in `frames/`) | screen | distinct colours | notes |
|---|---|---|---|
| `boot_dialog_movies.png`   | "movies were not found" dialog | 1118 | Win32 MessageBox, not game gfx |
| `boot_dialog_256color.png` | "set desktop to 256 colors"    | 1194 | Win32 MessageBox |
| `boot_dialog_default_avi.png` | `RES_MAN ... 'DEFAULT.AVI'` | 1038 | the fatal blocker |
| `menu_main.png`            | main menu (logo + 7 items)     | 114  | Single Player / Multiplayer / Save / Load / Options / Credits / Quit |
| `menu_main_selected.png`   | main menu, item highlighted    | 134  | |
| `menu_skill_select.png`    | "SELECT SKILL" (Recruit…Legionnaire) | 95 | live gameplay plays behind the menu |
| `level_company_start.png`  | **in-game level, COMPANY start** | 201 | office room: wood walls, desk+chair, plants, framed pics, player sprite, HUD (health 999, ammo 022, armor 80) |
| `level_company_start_b.png`| same room, +2 s               | 202 | camera static at spawn |

Timings: dialogs appear ~4–6 s after launch; after the last OK the menu is up
~5 s; after selecting a skill the level loads in ~8–10 s.

## Map / demo identification

- **Captured level frame = COMPANY** (the single-player starting territory).
  Confirmed from the install's own save state: `TC/0/levname` = `company`,
  `TC/0/descript` = `levelstart`. This matches the port's
  `--map 'MAPS\COMPANY.VBM'`. Camera = player spawn, facing the desk.
- **Demos** (`VAMPDEMO` magic; map name sits at file offset `0x70`, right after
  the `wrect-em` tag; recorded player name `colonic`):
  - `demo1.dem` → **mission**
  - `demo2.dem` → **bamc**
  - `demo3.dem` → **prison**
  All three are real maps present in `MAPS.VPK`. (The `.DEM` header itself does
  not store the map; it is in the first demo message.)

## Caveats for diffing against the port

- **Resolution mismatch:** the original rendered at **640x480** here; the port
  dumps **320x200** P6. For a pixel-exact oracle, force the original to
  320x200x256 via in-game Options → Video → Set Video Mode (not attempted — mode
  changes under single-mode Xvfb are unreliable), or compare at matched scale.
- **Camera:** the level frame is the spawn view, not an arbitrary port camera.
  To match a specific port camera, drive the original to the same position.
- **`DEFAULT.AVI` is a stand-in** in these captures (see blocker section). It
  does not affect the rendered level/menu pixels, but a faithful reproduction
  should use the real file from the CD.

## Cleanup

Only the harness's own processes were killed (`tnp.exe`, the `wineserver` under
`/tmp/kilo/wine-tnp`, and `Xvfb :199`). A co-tenant `wineserver` (different
prefix) was left untouched.
