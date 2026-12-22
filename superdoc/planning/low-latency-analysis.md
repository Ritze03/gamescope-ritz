# Low latency: what this fork adds over upstream gamescope, and how to get under it

2026-12-22. Code analysis only, no GPU runs. Ours = branch `low-latency` (`4d25610`), vanilla =
upstream `fcc1341` (cited `v:file:line`). Main path: nested in Hyprland (Wayland backend,
fullscreen, about 280 Hz, RDNA 3). Evidence marks: **C** read from code, **D** derived from code,
**M** measured number already in these docs, **U** unknown (needs a measurement). Line numbers
are of that commit. `T` = one refresh (3.57 ms at 280 Hz, 6.94 ms at 144 Hz).

## Short answer

- With frame generation off and nothing drawn over the game, ours should be **at or below** vanilla
  (D): same commit path, a shorter wake-up lead, and tearing exists on nested Wayland at all.
- With anything composited (HUD, crosshair, effects) ours should still be below vanilla compositing
  because of the measured lead (D). The one exception named here at first, a changed HUD stalling
  a paint and widening the lead for 60 paints, was removed on 2026-12-22 (row 11).
- **Frame generation is the large addition**: up to about one game frame of content delay.
- Three costs are common to both and larger than most of ours: the host compositing instead of
  direct scanout, the game's own GPU queue, and waiting for a refresh tick.

## Display chain

| # | Step | Ours | Vanilla | Cost |
|---|---|---|---|---|
| 1 | Game present. Layer sends present mode and id, driver gets MAILBOX, at least 3 images | `layer/VkLayer_FROG_gamescope_wsi.cpp` (`getMinImageCount` 169, forced MAILBOX 1220-1240) | same | FIFO games queue inside gamescope (step 7), C |
| 2 | Frame limiter | layer sleeps **after** present (`limiterpace`, layer 1581-1597) unless VRR off and the limit divides the refresh | compositor holds FIFO commits | ours better: input is read after the sleep, C |
| 3 | Commit reaches the wlserver thread, queued, compositor thread nudged | `wlserver.cpp` | same | one thread hop, U (tens of us assumed) |
| 4 | Import, then wait for the acquire fence | `steamcompmgr.cpp:9872-9874`; `commit.cpp:80-92` (image waiter thread, then nudge) | `v:steamcompmgr.cpp:7830` | two more hops; fence wait is the game's GPU work |
| 5 | Loop reads new commits, then takes the finished ones (fixed 2026-12-22; the order was the other way round, `4d25610` `steamcompmgr.cpp:11646` before `:11736`) | a fence already signalled calls `Signal()` without a nudge | still the old order (`v::9173`, `v::9254`) | before the fix such a commit waited for the next wake-up, up to `T`. Measured: [low-latency-measurements.md](low-latency-measurements.md) |
| 6 | Flip type | `steamcompmgr.cpp:11900-11931`: VRR = paint on arrival; tearing + async game + no overlay + **last paint not composited** = paint on arrival; else paint on the next timer tick | `v::9395-9418`, but `SupportsTearing()` is **false** on nested Wayland (`v:WaylandBackend.cpp:2292`) | tick path: mean `T/2 + lead` from fence to the targeted vblank, D |
| 7 | FIFO commits released one per tick | `handle_done_commits_xwayland` (`steamcompmgr.cpp:9223`) | same | 0..`T` plus the game's queued frames, C |
| 8 | Wake-up lead before the vblank | `max(last 60 draws, 0.75) + 0.75` ms, 1.5 ms .. `T` (`vblankmanager.hpp:204-218`); VRR: upstream's | rolling draw time + 1.65 ms red zone, floor 2.4 ms while compositing | 280 Hz composite: vanilla 3.57, ours 1.5-2.5 typical (M: 1.85-1.9); passthrough: vanilla about 1.8-2.0, ours 1.5, D |
| 9 | `paint_all` | `steamcompmgr.cpp:2981` | | CPU, U |
| 10 | Composite on the async compute queue, **CPU waits for the GPU** | `WaylandBackend.cpp:1478-1486` | `v:WaylandBackend.cpp:1126-1134` | the whole composite is inside the draw time and so inside the lead. Effects 0.1-0.2 ms (M), one paint with frame generation, blur and HUD 0.65 ms mean (M); FSR/NIS U |
| 11 | HUD and crosshair are drawn on the **general queue**, the game's, into two textures; the composite samples the last completed one (2026-12-22; before, it waited for the draw). Toasts and the settings overlay still make it wait | `FpsDisplay.cpp`, `OverlayRotation.h` | mangoapp is its own client | HUD: nothing; its picture can be a paint late. Before: up to 3-9 ms on about 1 % of paints (M, pacing doc) |
| 12 | Commit and flush to the host, implicit sync, no `linux-drm-syncobj` toward the host | `WaylandBackend.cpp:1516-1520` | same | none added |
| 13 | Host: direct scanout, or composite on the graphics queue behind the game | - | - | scanout: the next vblank. Composite: a tiny job waits p50 3.5-4.5 ms, p99 6-14 ms (M, host-scanout doc) |
| 14 | Host tearing | hint sent, but Hyprland never binds it (backend-wayland, "Tearing") | no hint | so on this host neither tears |

Also C: nested vanilla re-anchors its timer on every host `presented`; ours filters (M: vanilla
behaviour ran the timer up to 11 % fast). The timer phase is what decides which vblank we hit.

### When the game's buffer is passed through

Passthrough (game dmabuf on the host surface, no GPU work by gamescope) needs every condition in
`WaylandBackend.cpp:1364-1420` to be false. Vanilla's list is `v:1072-1087`.

| Forces a full composite | Ours | Vanilla |
|---|---|---|
| FSR/NIS selected, **game already at native size** | yes (`steamcompmgr.cpp:3107-3117`, EASU + RCAS run at 1:1) | **no** (`v::2688-2690`, `needsScaling`) |
| FSR/NIS upscaling; nearest/pixel filter when scaled | yes | yes |
| FPS HUD or crosshair on (texture has no backend buffer, `:1418`) | yes | mangoapp is a second plane, not a composite |
| Toasts, settings overlay, launcher | yes while visible | - |
| Shaders effects (`:1382`), frame generation and motion blur (`:1384`) | yes | - |
| ReShade, colour sliders, HDR ITM, fades, blur | yes | yes |

Time cost of being composited (not GPU load):

1. Under tearing setting on, the paint leaves the arrival path for the tick path (`:11927`):
   mean `T/2 + lead` = 3.3-5.4 ms at 280 Hz, 5-10 ms at 144 Hz, to the vblank (D). This is not
   worse than vanilla on this host, which has no arrival path without VRR.
2. Composite time enters the draw maximum, hence the lead.
3. Under VRR the paint stays on arrival: the cost is only the composite itself.

A second surface (HUD as a subsurface) is **not** a way out: Hyprland scans out only a single
surface (backend-wayland, "Direct scanout under a host"), so it would composite instead (step 13).

### Vanilla's best settings for this setup

`gamescope -f -W <native w> -H <native h> -r <refresh> --adaptive-sync --rt -- game`, filter
linear (no `-F`), no `--framerate-limit`, no `--mangoapp`, no HDR, no ReShade, no colour settings;
`setcap cap_sys_nice+ep` on the binary. Host: VRR for fullscreen windows, direct scanout on.

- `--adaptive-sync` is the one that matters: with a VRR host, vanilla paints on every commit
  (`IsVRRActive()`, `v:WaylandBackend.cpp:1190`).
- `--immediate-flips` does **nothing** nested on Wayland in vanilla (row 6).
- There is no user setting for the red zone or draw-time floor in vanilla (C).
- `CAP_SYS_NICE` gives nice -20, a realtime-priority Vulkan queue (`rendervulkan.cpp:604-616`) and
  with `--rt` `SCHED_RR`. The install checked while writing had no capability on either binary.

## Input chain

| Step | Ours | Added over vanilla |
|---|---|---|
| Host event, read by the Wayland input thread | `WaylandBackend.cpp` `CWaylandInputThread::ThreadFunc` (3887) | none |
| `wlserver_lock()`, one call per event, no coalescing | relative motion, key, button, wheel handlers | none |
| Scaling chain | `wlserver.cpp:4318-4430`: sensitivity, overlay gate, True Sens, Zoom, mouse-log and mouse-warp taps | a few atomics, under 1 us (D, not measured) |
| Seat notify, then `wlserver_unlock()` **flushes all clients** | `wlserver.cpp:3528` | none: input is sent at once |
| Xwayland to game | - | none |
| Keys: Null binds, keybinds | `wlserver.cpp:3831` | lookup only, except below |

- **Null binds** (off by default): on an A/D or W/S switch with both held, the new key is pressed
  `delay_ms` +/- `jitter_ms` later, **5 +/- 3 ms** by default (`ConfigSchema.h:498-501`). Single
  keys are not delayed. This is the largest input delay the fork can add, and it is intended.
- True Sens or Zoom scaling carries fractions: below one count nothing is sent until the sum
  reaches one. Autoclicker, Caps Lock, keybinds add no delay.
- Lock holders: the compositor thread takes it only for short sections (presented/frame-done walks,
  buffer unlock, focus). It is **not** held across `paint_all` or `vulkan_wait`, so a slow composite
  does not block input (C). Real contention: U.
- DRM: libinput is dispatched on the wlserver thread; SDL: SDL thread takes the lock. Both as
  vanilla (C).

## Added delay per feature

Added = relative to the same frame passed through. All "composite" rows also carry the composite
costs above. "0" means nothing beyond them.

| Feature | 280 Hz | 144 Hz | Mark |
|---|---|---|---|
| Low-latency wake-up on | lead 1.5..3.57 ms (M 1.85-1.9) | 1.5..6.94 ms | C/M; **saves** 1.5-2 ms of lead against upstream |
| Low-latency wake-up off | composite lead 3.57, passthrough about 1.9 | 4.05 / about 1.9 | C/D |
| HUD / crosshair | composite (the changed-HUD stall of up to 3-9 ms was removed 2026-12-22) | same | C; stall M; lead widening D |
| Zoom | composite while held | same | C, time U |
| Shader effects | composite + 0.1-0.2 ms GPU | same | M (720p), larger sizes U |
| FSR / NIS | composite (also at native) + filter time | same | C, time U |
| Pre-emptive upscaling | moves FSR/NIS out of the paint for FIFO games only; off with frame generation | same | C (upstream's own) |
| Auto V-Sync (off by default), while it limits | FIFO hold: 0..3.57 ms plus queued game frames | 0..6.94 | D |
| Frame limiter, layer paced | 0 (sleep is before the game's next input read) | 0 | C |
| Frame limiter, grid | FIFO hold 0..`T` | same | D, as vanilla |
| Motion blur | picture centre lags by half the shutter window, about 0.9 ms for a 1.8 ms window; 0.03-0.1 ms GPU per sample; forces tick pacing | same idea | D/M |
| UI protection, Crosshair | about 0.003-0.03 ms GPU | same | M |
| UI protection, Whole screen (V2) | about +0.8 ms (1080p), +1.3 ms (1440p) per real frame | same | M |
| Mouse warp | GPU 0.03 ms; turns the shown picture by newer mouse motion, so camera delay **falls** by up to the hold below | same | M cost; effect U, never played |

### Frame generation

Content delay `D` (what an output shows lags the newest real frame), `i` = game interval,
`o = max(i/N, T)` for a fixed multiplier with Pause at refresh on, `o = T` for Target = refresh.

- **Low latency:** `D = max(0, i - o) + margin`, `margin <= min(1 ms, 0.2 i)` (M, pacing doc).
- **Smoothness:** about one game frame, `D` about `i` (approximate, pacing doc).
- Game at or above the output rate: passthrough by the pacer, `D = 0`.

| Game fps | 280 Hz, LL 2x | 280 Hz, LL 3x+ or Target | 280 Hz, Smoothness | 144 Hz, LL | 144 Hz, Smoothness |
|---|---|---|---|---|---|
| 100 (`i` 10) | 5.0-6.0 ms | 6.4-7.4 ms | about 10 ms | 3.1-4.1 ms | about 10 ms |
| 200 (`i` 5) | 1.4-2.4 ms | 1.4-2.4 ms | about 5 ms | 0 | 0 |
| 400 (`i` 2.5) | 0 | 0 | 0 | 0 | 0 |

(D from the formulas; measured 120 fps about 5.5 ms, 160 fps 3.5 ms at 280 Hz.) Pause at refresh
off with a fixed `N`: `o = i/N`, so 200 and 400 fps keep generating with `D` about `i - i/N`.

On top of `D`, while generating: every paint is composited and tick paced (also under VRR and
tearing), and the estimate + one synth sit in the draw and so in the lead. GPU time per pair, 2x
(M, V4.0 doc): V4.0 1.00 ms at 1080p, 1.58 at 1440p; V3 1.13 / 1.90; V1 0.36 / 0.52. Priority,
multiplier and Target change `o`; the Motion version changes only the GPU part.

## Ways to go lower

| Idea | Cuts | Gain 280 / 144 Hz | Vanilla has it | Risk, effort, measure, default | Verdict |
|---|---|---|---|---|---|
| Overlay draw never on the paint's path | row 11 | removes 3-9 ms spikes; lead back to 1.5-2 from up to `T` | - | low, small; `paint split`, wake-up lead; on | **built**, gain not shown by the bench ([measurements](low-latency-measurements.md)) |
| Robust lead: ignore lone outliers, margin checked against `presented` | row 8 | 0.5-1.5 ms / up to 4 ms after a spike | no | missed vblanks, medium; commit-to-shown, `missed`; on with fallback | **build** |
| Take ready commits in the same loop pass | row 5 | up to `T` for affected frames | no | very low, tiny; counter of ready-at-commit; on | **built**; on the tick path only about 1-2 % of frames gain |
| Anti-lag pacing | the game's own render queue (one frame, 2.5-10 ms when GPU bound) | large when GPU bound, 0 when CPU bound | no layer support either | low to verify, high to build | **verify first** |
| Cap just under refresh under VRR | frames queueing for the host's vsync | 0..`T` when the game exceeds the refresh | manual limit only | low, small; on only under VRR | **build** |
| Host tearing on Hyprland | the refresh wait itself | mean about `T/2` plus lead: 2-4 / 4-6 ms | cannot (nested) | high: four documented failures (backend-wayland) | **spike** |
| Paint on every arrival at fixed refresh | the lead | up to the lead | no | under direct scanout a queued flip cannot be replaced, so the **first** frame of a refresh may win (U). Today's arrival path under "Allow tearing" on a non-tearing host already does this | measure, do not build yet |
| Explicit-sync acquire point to the host instead of the CPU wait | row 10 | at most the composite time, only if the lead is retuned to the fence | no | the host still waits for the fence; large change | later |
| Keep passthrough with HUD on subsurfaces | composite | negative on Hyprland (kills scanout) | mangoapp does it | - | reject |
| Changed-region compositing | GPU time | none: each game frame changes the whole picture | no | - | reject |
| Graphics instead of compute queue | queueing | negative: it queues behind the game | compute too | - | keep compute |
| Realtime queue and threads (`setcap`, `--rt`) | scheduling tails | U, small (M: realtime queue barely helped the HUD wait) | same option | `setcap` lost on every rebuild; `SCHED_RR` starvation | document only |
| Frame-generation estimate submitted at arrival | lead under FG | up to about 1 ms | - | tried as "Early pair" and reverted (M); retry only after idea 1 | later |
| Swapchain depth in the layer | FIFO queue | 0 for vsync-off games | no | games assume 3 images | skip |
| Late-latched cursor or crosshair | - | none: host cursor, static crosshair | - | - | reject |
| Mouse warp without generation (turn real frames at paint) | render + queue + lead, camera only | several ms perceived | no | artifacts at edges and HUD, library work | later experiment |
| Input flushed at once, never blocked | - | already so | same | - | nothing to do |
| FSR/NIS at native as a choice | composite at 1:1 | one composite | yes (passthrough) | it is a wanted sharpen filter; only document it | note in help text |
| Host direct scanout (user's host setting) | row 13 | p50 3.5-4.5 ms under load (M) | equal | fullscreen artifacts still open | advise, Compatibility already shows it |

On anti-lag: Mesa 26.3 RADV exposes `VK_AMD_anti_lag` natively
([Phoronix](https://phoronix.com/news/Mesa-26.3-RADV-VK_AMD_anti_lag)), and the development machine
reports it. Whether it still works through our WSI layer (forced MAILBOX, FIFO emulated by the
compositor) and whether a given game enables it on Linux: **U**. Verify before writing pacing code.

## Shortlist, in build order

1. **Overlay drawing off the critical path. Built 2026-12-22 for the HUD and crosshair**
   ([fps-display](../features/fps-display.md#drawing-off-the-paints-path-2026-12-22)); two textures
   are enough. `Notifications.cpp` and the settings overlay were left (brief and animated; see
   there). `DrainPrevSubmission()` never blocked on an unchanged HUD; on a changed one it could
   block the CPU when the previous draw was still queued, which can no longer happen.
2. **Same-pass commit handling. Built 2026-12-22**: the import (`check_new_xwayland_res` /
   `check_new_xdg_res`) moved before `handle_done_commits_*`. Neither of the two ways first
   proposed here would have done it: a second handling call starts a fresh one-FIFO-commit set
   and could release two FIFO commits in one tick, and a nudge makes a pass that is not a tick,
   so a tick-paced paint still waits a refresh. Counter: `ready-at-import` on the `status:` line.
3. **Robust wake-up lead.** `vblankmanager.{hpp,cpp}` (`UpdateLastDrawTime`, `MeasuredLead`),
   `WaylandBackend.cpp` presented feedback. Drop the single largest of the 60 draws (or p95), widen
   at once when a frame misses (two misses in a short window), and let the margin shrink from 0.75
   toward 0.3 ms only while commit-to-shown stays under one lead. Keep the old rule behind a
   ConVar. Tests: extend the pure `MeasuredLead` tests; `status: timer` `missed`. Stays under
   Low-latency wake-up.
4. **Anti-lag: verify, then decide.** No code first: run a GPU-bound test client using
   `VK_AMD_anti_lag` inside gamescope and outside, compare frame start to fence time. If it works,
   document it and show it in Compatibility. If the layer breaks it, fix
   `layer/VkLayer_FROG_gamescope_wsi.cpp`. Own pacing for games without it (layer sleeps before the
   next acquire, fed by fence times from the compositor) is a second, larger project.
5. **VRR auto cap.** Display > General switch beside Auto V-Sync ("cap just under refresh when
   VRR"), `steamcompmgr.cpp` `AutoVsync_Apply` path, `AutoVsync.h`: limit = refresh minus 3 %,
   paced by the layer (`LayerPaces()` already does under VRR). Default off until measured. Tests:
   `tests/test_limiter_pace.cpp`.
6. **Hyprland tearing spike** (time-boxed). `WaylandBackend.cpp` `CWaylandPlane::Init` (create the
   tearing object after the toplevel), then buffer holds and hint switching as listed in
   backend-wayland. Keep it only if shown rate and latency both improve; off by default.

Same code: 1 and the profiler both touch the paint-split timestamps in `rendervulkan.cpp`; 2 and 5
both edit the main loop in `steamcompmgr.cpp`; 3 and 6 both change what `MarkVBlank` and the
presented feedback see, so build 3 first and re-measure.

## Profiler: what exists and what is missing

| Stamp | Where | State |
|---|---|---|
| Mouse event's host time (us) and receipt | `wlserver_mousemotion()` `ulHwTimeUs`, mouse log | exists (log only) |
| Lock wait, time to client flush | input handlers | **missing** |
| Commit received by wlserver | wlserver commit handler | **missing** (only `ulReceivedNs`, taken later on the compositor thread) |
| Commit taken / fence signalled / made current | `commit_t::ulReceivedNs`, `present_time`, `ulDoneNs` | exists |
| Wake-up, targeted vblank, lead | `g_SteamCompMgrVBlankTime`, `GetLastLead()` | exists |
| Wake to commit (draw) | `ReportDrawTime` | exists |
| GPU exec and wait | paint split (`vulkan_paint_split_*`) | exists for composite + FG; no per-pass split |
| Overlay draw (general queue) duration and wait | - | **missing** |
| Per-effect, FSR/NIS, zoom GPU time | effects have some | mostly **missing** |
| Why this paint was composited (bit per reason) | `Present()` | **missing**, cheap and very useful |
| Host commit and presented time, zero-copy, torn | `FeedbackCommit_t`, `presented` | exists |
| Pacer hold `D`, blur window | `PacingStatus::delayMs`, `blurWindowMs` | exists |

Direct per new game frame: `presented - fence` = gamescope + host delay, split into **wait for
tick** (`wake - fence`), **draw** (`commit - wake`) and **host** (`presented - commit`). Show these
three live, plus the composite reason. Per feature: GPU time is direct; "added delay" is derived:
composite = extra lead and, with tearing on, the lost arrival path; frame generation = `D` from the
pacer (never measurable from timestamps alone); blur = half the window; Null binds = the delay it
drew. Presentation feedback exists on nested Wayland only; say "not measured" elsewhere.

## Comparisons the measuring harness should run

Each: 280 Hz and 144 Hz, game capped at 100 / 200 / uncapped; report `presented - fence` (mean,
p99) split as above, shown rate, zero-copy share. Headless can do the gamescope-internal parts
only; host-side ones need a real host.

1. Vanilla (settings above) against ours, everything off; and relative-motion receipt to client.
2. Ours: passthrough / HUD static / HUD changing / crosshair only / FSR at native; lead per case.
3. Allow tearing on against off, passthrough, host direct scanout on (first-frame-wins question).
4. Host direct scanout off against on.
5. VRR on against off; VRR with a cap at refresh minus 3 %.
6. `vblank_measured_lead` 1 / 0.
7. Frame generation off / Low latency / Smoothness.
8. Share of commits ready at import, and arrival-to-paint before and after shortlist 2.
9. `CAP_SYS_NICE` on against off under GPU load.

## Main uncertainties

- Where Hyprland's latch deadline lies against our commit, with and without direct scanout.
- Which commit wins when several arrive in one refresh under direct scanout without tearing.
- How often the HUD stall really pinned the lead before 2026-12-22 (the 60-paint widening is
  derived; the bench's synthetic GPU load did not reproduce it).
- FSR/NIS and composite GPU time at 1440p and above.
- Anti-lag through the WSI layer.
- DRM and SDL were only checked for differences in the chain, not measured; on DRM the flip waits
  for the composite in both (`vulkan_wait`), async flips exist in both, and the same composite
  reasons apply to our HUD and effects.
