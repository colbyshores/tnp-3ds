# one-target verification

Reviewer: deepseek-v4.1-flash
Scope: `evidence/change.diff` and the working tree. `research/notes/verification/sound-dsp.md` is absent from this checkout, so the sound items were checked against the diff and code only.

## Findings

### 1. Data-read failure is not remembered as a bad track (High)
- **Where:** `src/pal/n3ds/pal_n3ds_music.c:157-160` (see also `:207-212`, `src/engine/engine_players.c:203-208`)
- **Failing case:** A file passes `look()` and `begin()` (valid header) but a later `read_at()` in `more()` fails (truncated/removed file/card read error). `more()` logs, closes and silences, but never sets `M.bad`; the reader stops. The engine sees `!PAL_CD_IsPlaying()` with a non-zero track and calls `PAL_CD_Play()` again. `M.bad` is still zero, so it returns `PAL_OK`; `begin()` succeeds again and the next `more()` fails again: an unbounded retry/log loop that hammers the card.
- **Fix:** Capture `M.track` and set `M.bad = track` in the `!ok` branch of `more()` under `M.lock` before `silence()`, alongside the existing `begin()` failure path.

### 2. `M.bad` and `M.track` cross-core data race (Medium)
- **Where:** `src/pal/n3ds/pal_n3ds_music.c:209` (reader writes `M.bad = M.track`), `:349-350` (game writes `M.track` and reads `M.bad` without `M.lock`)
- **Failing case:** The reader runs on the second core. It sets `M.bad` under `M.lock`, but `PAL_CD_Play()` tests `track == M.bad` before taking the lock, and sets `M.track` outside it. A stale cache/compiler read of `M.bad` returns false every time, so a bad track is retried forever instead of returning `PAL_NOTFOUND`; conversely a concurrent `M.track` change can make the reader mark the wrong track bad. This is C11 undefined behaviour regardless of scheduling.
- **Fix:** Move the `M.track` assignment and the `M.there`/`M.bad` check in `PAL_CD_Play()` under `M.lock` (or make both `_Atomic int`); have `PAL_CD_Track()` and the reader consistently use the same protection.

### 3. `on_copied` cannot identify its PPF event; stale/timeout PPF and close race (Medium)
- **Where:** `src/pal/n3ds/pal_gpu_n3ds.c:88-99`, `:109-124`, `:814-816`, `:845-852`, `:307-329`
- **Failing case:** (a) After `n3ds_gpu_idle()` times out, it calls `on_copied(NULL)` and clears `G->buffer` while the old display transfer is still outstanding. The next picture sets `G->buffer = i` at `:816` before its transfer is queued/completed. If the old transfer's late PPF arrives in that window, `on_copied` accepts it as the new picture's transfer: it marks the new buffer ready, sets `G->buffer = -1`, and releases `n3ds_gpu_idle` while the new transfer is still running; the real PPF later finds `-1` and is ignored. The old per-eye `copied` count absorbed one late event; the new code accepts the first PPF unconditionally. (b) `G->buffer = -1` is published at `:98` before `LightEvent_Signal(&G->done)` and before the callback returns. `PAL_Gpu_Close()` can observe `-1` from `n3ds_gpu_idle()`, unregister PPF and `free(G)` at `:328` while the callback still accesses `G->done`; a callback already dispatched after unregistration can also run after the `G == NULL` check and dereference freed `G`.
- **Fix:** Add a picture generation/token (or transfer cookie) captured when the picture is armed and compare it in `on_copied`; ignore PPFs not matching the current picture, and only arm completion after the display-transfer command is submitted. Serialize close against the callback (e.g. a lock/refcount or completion flag waited on before `free(G)`), and publish `G->buffer = -1` only after signalling or use an atomic exchange so the callback and timeout path cannot both complete one picture.

### 4. `room()` fallback mixes two-eye and flat state (Low)
- **Where:** `src/pal/n3ds/pal_gpu_n3ds.c:796`, `:815-822`, `:825-827`, `:845-846`
- **Failing case:** With `eyes == 2` but `room(to - from) == 0` for the second eye, the code sets `G->eyes = 1` and breaks, yet local `eyes` stays `2`. The first eye was already drawn with `side = -1` (half the stereo offset) rather than the flat `side = 0`, so the fallback flat picture is an off-centre left-eye view, not a flat centre view. The display transfer also still copies `eyes * W` = 800 rows, writing the unused second half of `top.buffer[i]`, even though `on_copied` records `deep = 0`. This only triggers on command-buffer exhaustion, but it makes the fallback visually wrong and wastes the transfer it was meant to avoid.
- **Fix:** Decide the flat fallback before drawing the first eye (or render a centred flat pass when it triggers), and use the effective `G->eyes` in the `GX_BUFFER_DIM` arguments for the transfer. If fallback must remain post-hoc, at least set the transfer height from `G->eyes` and document/avoid the half-stereo first-eye view.

## Checked without finding

Viewport/tiled memory-order mapping (`pal_gpu_n3ds.c:744`), half-target `FrameBufClear` (`:817-819`), GX transfer dimensions/limits (`:845-850`), top buffers/right-eye offset/`gspPresentBuffer` stride (`pal_n3ds.c:361-362,388-395`), `pace_init(..., -1)` and HOME restore (`:401,418-429`), software `present()` in the enlarged buffers, `PAL_Gpu_ReadPixels()`, `settle()` (`pal_n3ds_audio.c:137-141`), and the `dspadpcm.c` arithmetic fixes.

Verdict: REQUEST CHANGES — the graphics happy path is sound, but the sound bad-track retry/lock bugs and the unkeyed `on_copied` PPF handling need fixes.

## Resolution (after the review)

| | |
|---|---|
| 1, 2 | Fixed: a track whose data cannot be read is remembered as well, and all of it is under the lock |
| 3 | (b) fixed. (a) accepted: the next picture begins only when the chip's queue is empty, so there is no copy left that could end late |
| 4 | Accepted: it takes a picture with six times the commands of the heaviest one seen (16 % of the room) |
