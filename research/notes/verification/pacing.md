# Verification: even pictures on an Old 3DS (triple-buffered top screen pacing)

Model: `litellm/deepseek-v4.1-flash` (Kilo adversarial code verifier).
Date: 2026-12-23. Mode: read-only on the isolated copy; only this file was created.

Subject: `evidence/change.diff` — `src/pal/n3ds/pace.h`, `src/pal/n3ds/pal_n3ds.c`,
`src/engine/engine_main.c` (plus the `Scene_FxThrift` removal and the new
`src/pal/tests/pace_selftest.c`).

Evidence actually examined

- Full `evidence/change.diff` (627 lines) and the resulting files:
  `src/pal/n3ds/pace.h` (76 lines), `src/pal/n3ds/pal_n3ds.c` (1084 lines),
  `src/pal/pal.h`, `src/pal/Makefile`, `src/pal/tests/pace_selftest.c`,
  `src/engine/engine_main.c`, `src/engine/engine_frame.c`, `src/engine/scene/scene.c`,
  `src/engine/scene/actor_fx.c`, `src/engine/engine_flic.c`, `src/engine/engine_demo.c`,
  `src/engine/engine_subsystems.c`, `src/pal/common/jobs.c`, `src/pal/common/avi_play.c`,
  `src/pal/n3ds/pal_n3ds_audio.c`, `src/pal/n3ds/pal_n3ds_avi.c`, `src/pal/n3ds/padkeys.h`.
- Built and ran the new test without touching the tree:
  `cc -std=c11 -Wall -Wextra -I. src/pal/tests/pace_selftest.c -o /tmp/kilo/pace_selftest`
  → `pace_selftest: 94 checks, 0 failures`.
- libctru 2026-02-19 headers under `/opt/devkitpro/libctru/include/3ds/` and the
  prebuilt `/opt/devkitpro/libctru/lib/libctru.a` disassembled
  (`gfx.o`, `gspgpu.o`, `synchronization.o`, `apt.o`, `console.o`). No libctru C source
  and no GSP/APT firmware are present in this copy; anything that depends on
  firmware behavior is marked UNVERIFIED below.
- No 3DS hardware or Citra run was possible here.

---

## Findings

### F1 — HIGH — `top_close` frees buffer 2 and clears the callback without any
synchronisation with the VBlank callback (use-after-free / NULL framebuffer /
race with the stats read)

Files/lines:
- `src/pal/n3ds/pal_n3ds.c:340-345` (`top_close`: `gspSetEventCallback(..., NULL, ...);`
  then `linearFree(top.buffer[2]); top.buffer[2] = NULL;` — no `top.lock`).
- `src/pal/n3ds/pal_n3ds.c:309-322` (`on_refresh`: reads `top.buffer[i]` and mutates
  `top.pace` under `top.lock`, calls `gspPresentBuffer`).
- `src/pal/n3ds/pal_n3ds.c:407-419` (`PAL_Shutdown`: `helper_stop()`, then
  `const Pace *p = &top.pace; top_close();` then reads `p->stayed[]`/`p->lost` without
  the lock, and `gfxExit()` is only later at line 421-422).

Concrete failing interleaving (callback already dispatched):

1. VBlank0 occurs. `gspEventThreadMain` (disassembled: `ldr r1,[gspEventCb, fp, lsl #2]`
   at `gspEventThreadMain+0xd8`, then `blx r1` at `+0xfc` with no lock) has loaded
   `on_refresh` and is descheduled, or has entered `on_refresh` and is between
   `LightLock_Lock(&top.lock)` and reading `top.buffer[i]`.
2. Main thread runs `PAL_Shutdown` → `helper_stop()` (the helper is already stopped),
   then `top_close()`: `gspSetEventCallback(..., NULL, ...)` only stores NULL into
   `gspEventCb[2]` (`gspSetEventCallback` disassembly is three plain stores); it does
   not wait for an in-flight callback. `linearFree(top.buffer[2])` runs, then
   `top.buffer[2] = NULL` (or the reverse order of visibility on another core).
3. The event thread resumes: it calls `on_refresh` → `pace_refresh` returns `i == 2`
   if the last completed picture was ready in buffer 2 (very ordinary: the last
   `present` before shutdown wrote buffer 2 and `pace_ready` set `ready = 2`, and no
   refresh had sent it yet), then `gspPresentBuffer(GSP_SCREEN_TOP, 0,
   top.buffer[2], top.buffer[2], ...)` with either the freed pointer or `NULL`.
   `gspPresentBuffer` writes that pointer verbatim into the GSP shared-memory
   `GSPGPU_FramebufferInfo` (disassembled: `str r2` at the info slot's
   `framebuf0_vaddr`, `str r5` at `framebuf1_vaddr`), which GSP will later read as the
   LCD scanout address. The main thread meanwhile reads `top.pace.stayed/lost` at
   `pal_n3ds.c:415-417` while `on_refresh` is mutating the same object (unsynchronised
   read/write).

Severity: HIGH for the use-after-free / bad scanout address; the window is small at
exit but the code has no ordering at all between the two sides. Note also that even
without the callback race, buffer 2 can be the front buffer when the player quits;
`top_close` frees it before `gfxExit` blacks the LCD (`gfxExit` disassembly calls
`gspWaitForEvent(VBlank0, true)`, then `GSPGPU_SetLcdForceBlack(1)`, then frees the
gfx buffers). `linearFree` normally leaves the linear page mapped, so this second
part is usually a silent UAF rather than a crash, but it is still the wrong order.

Evidence: disassembly of `gspgpu.o` (`gspSetEventCallback`, `gspPresentBuffer`,
`gspEventThreadMain`), `gfx.o` (`gfxExit`), `pal_n3ds.c` lines above. No hardware
run needed for the unsynchronised free/read; not dependent on firmware details.

---

### F2 — MEDIUM — the buffer that is already on screen at startup
(`top.buffer[1]`) is not tracked by `Pace`; the second picture is written into it
while it is still being displayed (one-frame tear/glitch at startup)

Files/lines:
- `src/pal/n3ds/pace.h:27-33` (`pace_init` sets `ready=sent=seen=-1`; there is no
  representation of the initial displayed buffer).
- `src/pal/n3ds/pace.h:36-47` (`pace_take` only avoids `sent` and `seen`).
- `src/pal/n3ds/pal_n3ds.c:324-338` (`top_open` captures the two libctru buffers:
  `top.buffer[0] = gfxGetFramebuffer()` then `gfxScreenSwapBuffers(TOP,false)` then
  `top.buffer[1] = gfxGetFramebuffer()`), and `src/pal/n3ds/pal_n3ds.c:395-397`
  (`PAL_Init` then calls `consoleInit(GFX_BOTTOM, ...)`).
- `src/pal/n3ds/pal_n3ds.c:315-318` (`on_refresh` sends `top.buffer[i]`).

What libctru actually leaves on screen (from `gfx.o` and `console.o` disassembly):

1. `gfxInit(RGB565, RGB565, false)` sets `gfxCurBuf[]=0`, `gfxIsDoubleBuf[]=1`,
   allocates `gfxTopFramebuffers[0]` and `[1]`; `gfxGetFramebuffer` returns
   `gfxTopFramebuffers[cur ^ double]`, and `gfxScreenSwapBuffers` toggles `cur` and
   calls `gfxPresentFramebuffer(screen, new_cur, hasStereo)`; `gfxPresentFramebuffer`
   passes `new_cur` as the `swap` argument and `gfxTopFramebuffers[new_cur]` as
   `fb_a`/`fb_b`. `gfxInit` itself presents `fb[0]` and waits one VBlank0.
2. `top_open`: `gfxGetFramebuffer` returns `fb[1]` → `top.buffer[0] = fb[1]`.
   `gfxScreenSwapBuffers(TOP,false)` sets `cur=1`, presents `fb[1]` (`swap=1`).
   The next `gfxGetFramebuffer` returns `fb[0]` → `top.buffer[1] = fb[0]`.
3. `consoleInit(GFX_BOTTOM, ...)` (disassembly at `consoleInit+0x5c`) calls
   `gfxSwapBuffersGpu()` for **both** screens. For TOP it toggles `cur` from 1 back to
   0 and calls `gfxPresentFramebuffer(TOP, 0, true)` → presents `fb[0]` with `swap=0`.
   It then waits one VBlank0 (`gspWaitForEvent(VBlank0, true)`). So after
   `PAL_Init` returns, `fb[0] == top.buffer[1]` is the front buffer, while
   `Pace` knows nothing about it (`seen == -1`).

Concrete failing input/interleaving (ordinary launch, pace = 2):

1. First picture: `pace_take` with `sent=seen=-1` returns `0` → `top.buffer[0] =
   fb[1]` (not displayed), rendered, `pace_ready(0)`.
2. `top_wait` blocks until a refresh sends it. At VBlank N the callback sends
   `top.buffer[0]` with `swap=0`; `gspPresentBuffer` is documented to be processed at
   the **next** VBlank, so `fb[0]` (`top.buffer[1]`) is still the LCD's scanout
   buffer until VBlank N+1. `on_refresh` then unlocks and signals `top.room`; the
   game thread wakes immediately.
3. The next `present` calls `pace_take` with `sent=0, seen=-1, ready=-1` → the loop
   returns `1`. `present` starts writing the new 400x240 picture into
   `top.buffer[1] == fb[0]`, which is still being scanned out, until VBlank N+1
   switches to `fb[1]`. If the paint and `pace_ready(1)` complete before N+1
   (normal for a fast menu/first frame), the viewer sees a partially overwritten
   old/blank buffer for one interval, then `fb[1]`, then the second picture. If
   `gspIsPresentPending` stays true for an extra refresh, the window is longer.
4. After N+1, `seen` becomes `0` and the invariant is restored; this is a startup
   glitch, not a permanent tear. It is exactly the "writer gets a buffer that is on
   screen" case the prompt asks about.

Severity: MEDIUM (visible one-interval tear/glitch at startup). The selftest cannot
see it because `pace_selftest.c:35` initialises `S.front = S.sent = -1` instead of
the real initial front `1`; setting `S.front = 1` in `begin()` makes the
`S.torn` counter at `pace_selftest.c:76` non-zero (I re-ran the exact `pace.h`
functions in a small throw-away Python model: with `front=-1` the second take is
clean, with `front=1` the frame-1 `pace_take` returns `1` while `front==1` and
`sent==0`). A fix would be to seed `seen=1`
(or otherwise mark `top.buffer[1]` as front) in/at `top_open`, or to present a known
buffer through the same tracker before the first game picture.

Evidence: `pal_n3ds.c` above, `gfx.o` disassembly (`gfxInit`, `gfxGetFramebuffer`,
`gfxScreenSwapBuffers`, `gfxPresentFramebuffer`), `console.o` (`consoleInit`), and
the absence of any `seen=1` in `pace_init`/`top_open`.

---

### F3 — MEDIUM (partly UNVERIFIED) — the bottom screen is never presented again
after `consoleInit`; only its memory is written/flushed

Files/lines:
- `src/pal/n3ds/pal_n3ds.c:633-646` (`PAL_Video_PresentSecond`: writes bottom
  framebuffer and calls `GSPGPU_FlushDataCache`, no `gspPresentBuffer` /
  `gfxScreenSwapBuffers`).
- `src/pal/n3ds/pal_n3ds.c:395-397` (`consoleInit` is the only code that ever
  presents `GFX_BOTTOM`; before the diff `present()` ended with
  `gfxSwapBuffers()` which presented **both** screens every frame — see diff lines
  406-407 and `gfx.o` `gfxSwapBuffers`).
- `src/pal/n3ds/pal_n3ds.c:447` (`PAL_FatalError`'s `gfxFlushBuffers()` only flushes
  the current libctru buffers; it does not re-present bottom either).

Concrete scenario: after a HOME/suspend/resume round trip, or any system-to-app
transition in which the system applet/GSP changed or released the LCD configuration,
the bottom LCD is never reconfigured with `top`-style `gspPresentBuffer`/`SetBufferSwap`
because nothing calls a bottom present after init. The top recovers as soon as the
next paced picture is sent, but the PDD/console bottom stays at whatever the system
left until (if ever) `Engine_SecondScreen` actually changes its picture
(`src/engine/engine_subsystems.c:1734-1785`: the early returns at 1770/1774 can skip
`PAL_Video_PresentSecond` indefinitely when the signature is unchanged), and even then
`PresentSecond` only flushes memory, it never re-activates the bottom LCD config.
Any bottom pixel redraw is single-buffered and can also tear while scanned out
(pre-existing, but the old per-frame gfx present at least re-emitted the config).

UNVERIFIED part: `src/pal/n3ds/pal_n3ds.c:648-657` calls `aptMainLoop()`;
`apt.o` disassembly shows `aptWaitForWakeUp` on wake calls `GSPGPU_AcquireRight(0)`
and `GSPGPU_RestoreVramSysArea()`, and `aptHandleSleep` calls hooks and on one path
`GSPGPU_SetLcdForceBlack(0)`. It does **not** call any framebuffer-present function
and knows nothing about either `gfx`'s two buffers or `top.buffer[]`. Whether the
GSP/firmware retains this process's bottom-screen LCD config across HOME/suspend and
restores it on return is outside this copy; if it does, this finding is harmless, if
it does not, the bottom screen can stay blank/stale after returning. I cannot test
that here — marked unverified.

Severity: MEDIUM if the firmware does not restore the LCD config; otherwise LOW
(still a behavioural regression from presenting bottom each frame). Evidence:
`pal_n3ds.c` lines above, diff hunk at old `present()`, `console.o` `consoleInit`
(`gfxSwapBuffersGpu` call), `gfx.o` `gfxSwapBuffers`, `apt.o` `aptWaitForWakeUp` /
`aptHandleSleep`.

---

### F4 — LOW — `top_wait`'s 100 ms timeout can take back a picture that is only
late, runs the game at ~10 fps while refreshes are absent, and runs **before**
`aptMainLoop()`

Files/lines: `src/pal/n3ds/pal_n3ds.c:362-376` (`top_wait`), `:649-657`
(`system_turn` order: `jobs_wait(); top_wait(); aptMainLoop();`),
`src/pal/n3ds/pace.h:38-43` (`pace_take` increments `lost` when it retrieves a
`ready` buffer).

Concrete inputs:
- Audio feeder runs at priority 0x18 on core 1 (`pal_n3ds_audio.c:137`,
  higher than GSP event thread 0x1a and game 0x30); a long scheduling stall of the
  GSP event thread >100 ms while the main thread waits for a send makes
  `LightEvent_WaitTimeout` return non-zero and `top_wait` breaks with `pace_full`
  still true. The next `present` calls `pace_take`, takes the ready buffer back and
  counts it in `lost` (`pace.h:40-43`), even though a refresh would have sent it —
  "a picture lost without need".
- When the system has the screens (HOME, lid, system applet), no VBlank callbacks
  run; every frame that has a ready picture waits the full 100 ms before
  `aptMainLoop()` is even called. Game frame rate drops to <=10 fps in the
  background and each of those frames loses the ready picture. HOME/close is also
  noticed up to 100 ms late because `top_wait` precedes `aptMainLoop()`.
- This timeout is intentional per the comment (`:362-364`) to avoid a deadlock, but
  it is worth knowing it is the only escape; the loop does not guard against the
  timeout while refreshes are merely slow.

Severity: LOW (by design, but measurable loss/latency and an ordering smell).

---

### F5 — LOW (UNVERIFIED hardware/GSP behaviour) — `swap == i & 1` maps the three
buffers onto only two LCD config banks; buffer 0 and buffer 2 share bank 0, and
`top_open` plus `consoleInit` issue two top presents before any VBlank

Files/lines:
- `src/pal/n3ds/pal_n3ds.c:317-318`:
  `gspPresentBuffer(GSP_SCREEN_TOP, (unsigned)i & 1u, top.buffer[i], ...)`.
  For `i=0` and `i=2` both pass `swap=0`; only `i=1` passes `swap=1`.
- `src/pal/n3ds/pal_n3ds.c:331`: `top_open` calls
  `gfxScreenSwapBuffers(GFX_TOP, false)` (a top `gspPresentBuffer`).
- `src/pal/n3ds/pal_n3ds.c:396`: `consoleInit` then calls `gfxSwapBuffersGpu()`
  (another top `gspPresentBuffer`, disassembly at `consoleInit+0x5c`) with no VBlank
  wait between the two; `libctru/include/3ds/gfx.h` on `gfxScreenSwapBuffers`
  explicitly warns "Only call this once per screen per frame, otherwise graphical
  glitches will occur since this API does not implement triple buffering."

`gspPresentBuffer` disassembly (`gspgpu.o`) shows the `swap` argument is stored as
both `active_framebuf` and `framebuf_dispselect` in the 28-byte
`GSPGPU_FramebufferInfo` record; the record itself is chosen by an independent
header low-byte toggle, and the pending flag is bit 8 (`gspIsPresentPending` tests
`0xff00`). Thus `swap` selects a GSP/LCD bank (0 or 1), not the buffer index:
buffer 2 overwrites the same bank that buffer 0 uses, including while that bank may
be the active one. Whether the GSP firmware/hardware latches an update to the
currently-displayed bank cleanly at VBlank, and what two queued `gspPresentBuffer`
calls before one VBlank do to the alternating info records and pending bit, cannot
be determined from libctru headers/library alone. UNVERIFIED; if the hardware only
latches on a bank change (dispselect 0→1 or 1→0), reusing bank 0 for both buffer 0
and buffer 2 could drop/glitch frames; setting `swap` to the bank not currently
displayed on every present would avoid relying on that.

Severity: LOW as a verified code fact, potentially MEDIUM if the unverified latch
assumption is false. Evidence: `gspgpu.o` disassembly of `gspPresentBuffer`,
`gspIsPresentPending`, `gfxPresentFramebuffer`; `gfx.h` warning; `pal_n3ds.c` lines
above.

---

### F6 — LOW — settled `stayed` semantics / counters: 4+ refreshes are possible
despite the "two, or three when late" description, and the `stayed` index is wrong
at exact `now` wrap

Files/lines: `src/pal/n3ds/pace.h:59-73` and `:68`.
- There is no upper bound on `stay`: with `period=2`, if the next picture is ready
  after 4 refreshes, `pace_refresh` sends it with `stay=4` and counts it in
  `stayed[3]` ("more"). The commit message and `pace.h` comment say "three when the
  next one is late"; the code and the shutdown log ("1/2/3/more") allow any larger
  number. This matters because the diff also removes `Scene_FxThrift`
  (`src/engine/scene/actor_fx.c:305-315`, `scene.c:3991`), restoring the doubled
  flamethrower glow/smoke (`actor_fx.c:308` and `:315`); on an Old 3DS a frame that
  takes >50 ms now yields 4+ refresh stays and conspicuously uneven pictures
  (unverified timing; no hardware here).
- At wrap of the 32-bit refresh counter (`now`/`last` both `unsigned`,
  `pace.h:20,59`), the unsigned subtraction `++now - last` is well-defined and
  recovers after one refresh, but the single value `stay == 0` maps to
  `stayed[0]`, reported as "stayed 1 refresh" (`pace.h:68`). Wrap is 2^32 refreshes
  ≈ 2.27 years at 60 Hz; the default 3DS loop of 2e9 frames at 30 fps is ≈2.11 years,
  so a very long default run comes close but does not reach it.
- The first sent picture is deliberately not counted (`any` guard at `:67`), so the
  logged "pictures that stayed ..." total is one less than the number of pictures
  sent; minor.

Severity: LOW (stats/doc; performance risk from the thrift removal is unverified).

---

### F7 — LOW — calling `PAL_Video_SetPace` before `PAL_Init` silently loses the
period; the `top.lock`/event used by `PAL_Video_SetPace` are only initialised in
`top_open`

Files/lines: `src/pal/n3ds/pal_n3ds.c:347-360` (`PAL_Video_SetPace` locks
`top.lock` and sets `top.pace.period`), `:324-328` (`top_open` calls
`LightLock_Init`, `LightEvent_Init`, `pace_init(&top.pace, 0u)`).
Concrete input: any caller that does `PAL_Video_SetPace(2)` before `PAL_Init()`
(the header `pal.h:989-999` does not state a dependency on `PAL_Init`) gets the
write wiped by `pace_init(..., 0u)` in `top_open`, and `top.lock` is a zeroed
`LightLock` rather than `LightLock_Init`'d (the zero value happens to behave as
unlocked with libctru's `LightLock_Lock` implementation, but that is an
implementation detail). In this tree the engine calls it at
`src/engine/engine_main.c:1170`, after `PAL_Init` at `:819`, so the engine path is
safe. Severity: LOW (API ordering).

---

### F8 — LOW (conditional) — pace + fixed-step demo playback runs at half speed if a
`--frames` >= 1e9 is combined with `--demo-follow`

Files/lines: `src/engine/engine_main.c:1170` (pace condition ignores
`g_fixed_step`/fixed-step mode), `src/engine/engine_demo.c:381`
(`Engine_SetFixedStep(next - D.clock)`), `engine_frame.c:1299-1303`
(`fr.frame_time = g_fixed_step; total_time += g_fixed_step`).
`--demo-follow` normally gets `frames = 1` because `EngineDemo_Watched()` is false
(`engine_main.c:1166-1167`), so pace is 0. If a caller explicitly asks for
`--demo-follow` with `--frames 2000000000` (or any value >= `ENGINE_ENDLESS_FRAMES`),
pace becomes 2 and the recording's time advances by the fixed per-frame step once
per *rendered* frame, i.e. 30 times a second instead of whatever rate the recorded
message deltas encode; if those deltas are ~1/60 s the demo plays at half wall-clock
speed. UNVERIFIED recording cadence; not hit by the default `main_n3ds.c` arguments.

---

## Unverified libctru/GSP-dependent risks (not counted as proved bugs)

U1. **`pending` clear timing vs. the VBlank0 callback.** `on_refresh`
(`pal_n3ds.c:315`) passes `gspIsPresentPending(GSP_SCREEN_TOP)` into
`pace_refresh`; `pace_refresh` only retires `sent → seen` when `pending == 0`
(`pace.h:61-66`). libctru's `gspPresentBuffer` docs say the buffer is processed at
the screen's *next* VBlank, and `gspIsPresentPending` reads bit 8 of the shared
memory word (`gspgpu.o` disassembly). Whether GSP clears that bit before or after
delivering the VBlank0 interrupt relay to `gspEventThreadMain` is firmware behaviour
I cannot see. If it clears it *after* the callback on the following VBlank, every
picture effectively stays an extra refresh and throughput drops below 30 fps; if
the bit is ever left set across suspend (e.g., a present queued just before HOME
that GSP discards without clearing the shared word), `pace_refresh` returns `-1`
forever (`sent >= 0` branch at `pace.h:65`), `sent`/`seen` never advance, and the
top screen freezes permanently while the game continues at the 10 fps timeout rate.
There is no timeout/escape for a stuck pending bit. HIGH impact if the firmware
can leave it set; UNVERIFIED.

U2. **`gspPresentBuffer` bank reuse / `swap` mapping** — see F5. Depends on GSP
firmware and LCD register latching, not visible here.

U3. **Bottom-screen LCD persistence across HOME/suspend** — see F3. `apt.o`
disassembly shows `GSPGPU_SaveVramSysArea`/`RestoreVramSysArea` and
`GSPGPU_AcquireRight`/`ReleaseRight` around sleep, and `aptScreenTransfer` uses
`GSPGPU_ImportDisplayCaptureInfo` + `aptConvertScreenForCapture` on the returned
GSP framebuffer pointers (it does not touch libctru's `gfxTopFramebuffers[]` /
`gfxBottomFramebuffers[]`). Whether the LCD configuration itself is restored on
return without a re-present is not observable here.

U4. **GSP screen capture with our buffers.** `aptScreenTransfer` (disassembly)
reads the format bits and framebuffer pointers returned by
`GSPGPU_ImportDisplayCaptureInfo` and converts with `aptConvertScreenForCapture`.
Our `TOP_MODE` low three bits are `GSP_RGB565_OES` (2), bit 5 (3D) is clear, and
`fb_a == fb_b == active buffer`, so a 2D capture should read the active buffer
(which `present` flushed); however whether `ImportDisplayCaptureInfo` returns the
active bank's pointer for our `swap` scheme is firmware-dependent. UNVERIFIED.

U5. **Whether `svcFlushProcessDataCache` (invoked by `GSPGPU_FlushDataCache`)
flushes all cores' L1 for a buffer written by the helper and presented from the
other core.** In this code `present` writes and flushes on the same thread (helper
or main, depending on who finished the last row), so the same-core case is
covered; cross-core visibility to the LCD DMA after `GSPGPU_FlushDataCache` is the
standard libctru assumption and is not checked here. UNVERIFIED for the exact
service implementation.

U6. **Software keyboard.** There is no software-keyboard path in this tree:
`pal_n3ds.c:715-717` documents that no char handler ever fires
(`g_charfn` is stored at `:734` and never invoked), and no
`aptLaunchLibraryApplet`/`APT_StartLibraryApplet` call exists in `src/`
(grep). If an external applet were launched via APT, it would behave like the
HOME/suspend case (no VBlank callbacks → `top_wait` timeouts, pictures lost).
UNVERIFIED only in the sense that no applet invocation exists to test.

---

## Checked and found correct

1. **`pace_take` / `pace_ready` / `pace_refresh` state machine, normal operation.**
   - `pace_take` (`pace.h:36-47`) returns `ready` if present (clearing it and
     incrementing `lost`), else the lowest index not equal to `sent` or `seen`. The
     loop terminates within 3 iterations even if `sent == seen` (it would return 1
     for 0, or 0 for 2), and never returns a buffer equal to a live `sent`/`seen`.
   - `ready`, `sent`, `seen` are pairwise distinct whenever multiple are `>= 0`:
     `pace_refresh` only moves `ready → sent` and `sent → seen` under the same lock
     (`pace.h:61-73`), and a buffer in `ready` cannot become `sent` or `seen` while
     `take`/`ready` are split because refreshes only send from `ready` and clear it
     simultaneously. Two pictures are never sent in one call (`pace_refresh` sends
     at most one; `sent >= 0` blocks another), and no picture is sent twice.
   - Ordering is newest-first only when `period <= 1` or after a timeout: a newer
     picture takes back an older `ready` instead of showing the older one out of
     order; with `period > 1` `top_wait` normally prevents the takeback, so shown
     pictures are strictly in order. I found no path that shows an old picture after
     a new one (apart from the untracked startup front F2).
2. **Refresh callback between `pace_take` and `pace_ready`.** Traced all four
   states (ready present/absent × sent present/absent) across one or more refreshes
   during the write. The buffer being written is untracked, and the refresh cannot
   send a buffer that is not `ready`; the written buffer is also distinct from
   `sent`/`seen` at take time, and a `sent → seen` transition during the write only
   moves the protected front, never the buffer being written. No tear/loss/order
   violation in that window (the only tear is the initial unaccounted front, F2).
   The selftest's model covers ordinary interleavings of this (94 checks pass).
3. **Counter wrap.** `now`, `last`, `period`, `stayed[]`, `lost` are `unsigned`
   (`pace.h:20-24`); `++p->now - p->last` uses well-defined unsigned modular
   subtraction, `stay < 4u` guards the index, and `stay - 1u` is guarded by
   `stay != 0u` (`pace.h:68`). No out-of-bounds or infinite loop; only the
   `stay == 0` bucket label is off (F6).
4. **`LightEvent` RESET_ONESHOT / lost wake-up / pre-signalled event.**
   - `synchronization.o` disassembly: `LightEvent_Init(event, RESET_ONESHOT=0)`
     sets `state=-1`; `LightEvent_Signal` sets `state=0` and signals the arbiter
     (extra signals while already `0` are dropped — verified branch at
     `LightEvent_Signal+0x10`), and `LightEvent_WaitTimeout` consumes `0` to `-1`
     and returns 0, or returns 1 after the nanosecond timeout (constant
     `0x09401bfe` compare at `+0xb0`). `100000000LL` ns is 0.1 s, and the return
     check `!= 0` in `top_wait` is the timeout branch.
   - A signal that arrives between `top_wait`'s `LightLock_Unlock` and
     `WaitTimeout` is not lost: the event is already `0`, `WaitTimeout` returns
     immediately (0), the loop re-reads `pace_full` under the lock, and either exits
     (the send happened) or waits again (spurious/stale signal). A stale signal
     from an earlier send only causes one extra loop iteration before a real wait.
     `pace_full`/pace state are read under `top.lock` after the wait, and
     `on_refresh` signals after unlocking, so there is no check-then-sleep window
     that can lose the wake-up for the current ready picture.
   - `pace_refresh` does not signal when it returns `-1` (stay < period or pending),
     but in those cases the ready picture is still ready and a later refresh that
     sends it will signal; the 0.1 s timeout is the only way out if refreshes stop.
5. **Priority inversion / same-core lock contention in `on_refresh`.** `LightLock`
   is not a spinlock: `synchronization.o` `LightLock_Lock` uses `ldrex`/`strex`
   and, on contention, `svcArbitrateAddressNoTimeout(arbiter, &lock, type=1, ...)`
   (kernel wait), so a higher-priority GSP event thread (priority 0x1a vs game
   0x30, `gspInit` disassembly) blocking on `top.lock` held by the game/helper
   sleeps and lets the holder run. `on_refresh` does not take any other lock and
   `gspPresentBuffer` is memory writes only (no IPC/wait); the holder never waits
   on anything that depends on VBlank delivery. No deadlock found. The audio feeder
   (priority 0x18, `pal_n3ds_audio.c:137`) is an independent thread and does not
   take `top.lock`.
6. **`TOP_MODE`, stride, pointer arguments, and flush sizes match
   `gfxPresentFramebuffer` / `gfxFlushBuffers`.** From `gfx.o` disassembly:
   - `gfxPresentFramebuffer` computes stride as `240 * bytesPerPixel`: 480 for
     RGB565; for top `gfxTopMode == 0` (no 3D/wide) it sets `format | BIT(6)`; for
     non-VRAM (`gfxIsVram == 0` from `gfxInit(..., false)`) it ORs `BIT(8)` (and not
     `BIT(9)`), passing `fb_a == fb_b` when not stereo. `TOP_MODE =
     GSP_RGB565_OES | BIT(6) | BIT(8)` = `0x142`, and
     `TOP_H * sizeof(u16) = 240*2 = 480` bytes (`pal_n3ds.c:306,318`): exact match.
   - `gfxFlushBuffers` for RGB565 top non-wide flushes 0x2ee00 = 192000 bytes at the
     current top buffer base, and 0x25800 = 153600 bytes for bottom. `present`
     flushes `TOP_W * TOP_H * 2 = 400*240*2 = 192000` at `dst`
     (`pal_n3ds.c:619`); `PAL_Video_PresentSecond` flushes `320*240*2 = 153600` at
     the base recovered as `dst - BOTTOM_W * TOP_H` after the loop advanced `dst`
     by exactly `w * h = 320 * 240` `u16`s (`pal_n3ds.c:642-645`). Both sizes and
     directions (`GSPGPU_FlushDataCache` = CPU→memory) are right, and the flush
     happens before `pace_ready` for top, and immediately for bottom.
   - `gfxFlushBuffers` in `PAL_Init`/`PAL_FatalError` (`pal_n3ds.c:402,447`) now
     only covers libctru's current buffers; it is redundant for the paced buffers
     because each written buffer is flushed in `present`, but not wrong.
7. **Initialisation/teardown order apart from F1.** `PAL_Init` (`:384-405`) calls
   `gfxInit` → `top_open` (init lock/event/pace, capture both libctru buffers,
   alloc/memset buffer 2, register callback) → `consoleInit` → `helper_start`.
   `PAL_Shutdown` calls `helper_stop` (waits `jobs_wait`, quits, joins the helper)
   before `top_close`, then logs, closes the log, then `gfxExit`. `PAL_Video_Init`
   and `PAL_Input_Init` call `PAL_Init` only once (`g_up` guard). `PAL_Video_Shutdown`
   (`:511`) does `jobs_wait()` before freeing `vid.fb`, so an in-flight `present`
   has finished reading the 320x200 surface. The callback can no longer present
   after a *completed* `gspSetEventCallback(NULL)` load, but the in-flight race
   F1 remains.
8. **One writer / one present at a time.** All top-screen `present` calls run
   through `jobs_later(present, ...)` (`PAL_Video_Update`) or as the `last` callback
   of `jobs_row` (`PAL_Video_UpdateAfter` → `finish`: `g_last(ctx); present(NULL);`),
   and every `PAL_Video_Update*` starts with `system_turn()` → `jobs_wait()`, which
   waits `PAL_Jobs_Settle`, `PAL_Jobs_Wait`, and `jobs_later_wait`; in `jobs.c`
   `last(r->ctx)` runs before `left` is cleared (`jobs.c:109-111`) and
   `H.later` is cleared after `H.fn` returns (`jobs.c:135-137`), so `pace_ready`
   always happens before the barrier releases. `PAL_Video_GetFramebuffer`,
   `PAL_Video_SetPalette`, `PAL_Video_ReadPixels`, `PAL_Video_PresentSecond`, and
   `PAL_Video_Shutdown` all call `jobs_wait()` before touching shared surfaces.
   With the helper absent (`!H.up`) `jobs.c:265-277` runs items and `last`
   synchronously on the caller, still serialised. I found no path that starts a
   second `present` while the first is between `pace_take` and `pace_ready`.
9. **Engine loop / time accounting (question 6).** `engine_main.c:1170` sets pace
   only when `!profile && !EngineScript_Active() && frames >= 1e9`, so `--profile`
   and scripted/measurement runs (small `--frames`) keep pace 0; operator precedence
   is `(...&&...) ? 2 : 0`. `Engine_Frame` (`engine_frame.c:1287-1303`) computes
   `fr.frame_time` from `PAL_Time_Seconds()` since the previous frame *start*
   (`fr.last_time` is set before the frame's `phase_present` wait), so the time
   spent in `top_wait` is included in the next frame's `dt` (clamped at
   `FRAME_LONGEST = 0.1 s`), and the engine's main-loop sleep at
   `engine_main.c:1172-1178` sees the already-elapsed wait and does not add a
   second delay. The simulation therefore runs in real time at ~30 updates/s
   rather than silently slowing to 30 fps with 16 ms dt. Sound is unaffected in
   thread terms: the audio feeder (priority 0x18, core 1) mixes 3×736-frame buffers
   independently (`pal_n3ds_audio.c:82-96,120-146`), and AVI sound has 5×4096-sample
   buffers (`pal_n3ds_avi.c:17-18, 70-120`) refilled from the main thread during
   movie frames; a 33 ms main-thread wait is far below their ~0.4–2 s capacity.
   The measurable costs are input latency and sampling: `PAL_Input_Pump` runs once
   per `phase_input` (`engine_frame.c:551-553`), i.e. every ~33 ms, so taps shorter
   than a frame can be missed and worst-case input-to-photon adds one frame + up to
   two refresh stays (~66 ms). That is a design consequence of 30 fps, not a
   correctness bug, but worth noting for input responsiveness.
10. **Movies, menus, demo loop paths (question 7).** All three use the same paced
    `PAL_Video_Update`:
    - Movie `draw` (`engine_flic.c:148-173`) does `PAL_Video_GetFramebuffer`
      (jobs_wait) → write `vid.fb` → `PAL_Video_SetPalette` (jobs_wait) →
      `PAL_Video_Update` (system_turn jobs_wait + top_wait, then jobs_later
      present), so previous present/readers are finished before each write and the
      30 fps cap is applied. Movie timing uses `PAL_AVI_Time()` wall clock and
      `soundHeard()` sync (`avi_play.c:98-160`), so a 60 fps movie is skipped/
      displayed at 30 fps while sound stays synced; 15/24/30 fps movies have no
      extra wait because the previous picture is already sent. `PAL_AVI_Frame`'s
      `LATE_MAX = 8` bound still applies.
    - Menu (`may_leave` false in `engine_frame.c:854-858`) goes through
      `PAL_Video_GetFramebuffer` every frame and `PAL_Video_Update`; the wait is in
      `system_turn`, serialised with the helper by `jobs_wait`; menu timing uses
      `PAL_Time_Seconds`/`Engine_TotalTime` real time, so it runs at 30 fps without
      changing wall-clock durations.
    - Demo loop: `Engine_FlicAttract` → `EngineDemo_Draw(fb, dt)` uses
      `fr.frame_time` (~33 ms real time) so the recorded client clock advances in
      real time; demos played through the queue (`EngineDemo_Play`, `queued=1`) are
      rendered by `play_step`/`draw` with real `dt`; `EngineDemo_Watched` only
      affects the queue selection, not the dt source. The fixed-step
      `--demo-follow` edge is F8.
11. **APT/HOME/suspend observations (question 3).** `apt.o` disassembly shows the
    APT hook types correspond to `APTHOOK_ONSUSPEND=0`, `ONSLEEP=2`; `on_apt`
    (`pal_n3ds.c:724-729`) only calls `padkeys_suspend()`. `aptMainLoop`
    (`apt.o`) handles sleep via `aptHandleSleep` (calls hooks, `aptSleepEvent`
    wait, and on one path `GSPGPU_SetLcdForceBlack(0)`) and `aptWaitForWakeUp`
    (`GSPGPU_AcquireRight(0)`, `GSPGPU_RestoreVramSysArea()`, hooks) — it never
    presents or reads libctru framebuffer pointers. `aptScreenTransfer` uses
    `GSPGPU_ImportDisplayCaptureInfo` and `aptConvertScreenForCapture`, i.e. the
    GSP-reported capture pointers, for both screens (format bits masked with 7,
    bit 5 = 3D). So APT is not "confused" by libctru's two buffers versus our
    three, but it also does not restore bottom/top config for us (F3/U3).
    `PAL_FatalError` (`pal_n3ds.c:441-456`) prints on the bottom console and loops
    on `aptMainLoop()`; its `gfxFlushBuffers()` at `:447` only flushes libctru's
    current top buffer and bottom; paced buffers were already flushed on write.
    The crash handler `log_crash` (`:189-203`) uses ERRF's error screen and never
    touches `top`; no state restore is attempted after ERRF.
12. **`PAL_Video_UpdateAfter` and `g_last` serialisation.** `g_last` is a single
    static set before `jobs_row` (`pal_n3ds.c:665-677`); the next call's
    `system_turn` `jobs_wait` waits the previous `row`/`finish` (`left` cleared
    only after `finish` in `jobs.c:109-111`), so `g_last` cannot be overwritten
    while an old `finish` is still pending. `present` is called on whichever
    thread completes the last row item (helper or main); both paths take
    `top.lock`, and `pace_ready` is inside `present`, before `finish` returns.
13. **The new test itself.** `pace_selftest` passes 94/94, including the uneven
    20–42 ms distribution, the long stop, 40 ms steady state (2 or 3, never 4),
    the deaf-screens case, and the manual pending check. Its model is a valid
    cross-check for ordinary `pace.h` transitions, but it starts `S.front = -1`
    (`pace_selftest.c:35`), does not model the real initial displayed buffer (F2),
    and passes `pending=0` at `:50` in every tick except the final manual checks,
    so it does not exercise the real pending-clear timing or the startup/consoleInit
    present sequence (U1/F5).

## Resolution (coordinator, after the audit)

| Finding | Result |
|---|---|
| F1 | **Fixed**: `top_stop` marks the end under the lock, and buffer 2 is freed after `gfxExit`. |
| F2 | **Fixed**: `pace_init` is told which buffer is on the screen; the test starts that way, too. |
| F3, U3 | **Fixed as far as it can be here**: after HOME or sleep both screens are given their buffers again (`top_back`, APT hook). Not tried: the emulator setup cannot do HOME. |
| F4 | No change: the limit is meant for that case; the engine is suspended in `aptMainLoop` meanwhile. |
| F5, U2 | **Changed**: the system's two banks take turns, as in libctru's own swap. |
| U1 | **Fixed**: a picture the system does not take for half a second no longer holds up the others. Tested. |
| F6 to F8 | No change: wording of a statistic, and orders of calls that the engine does not use. |
| U4 to U6 | For the hardware test. |
