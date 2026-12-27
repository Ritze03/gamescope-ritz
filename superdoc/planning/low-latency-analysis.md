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
| 2 | Frame limiter | layer sleeps **after** present (`limiterpace`, layer 1581-1597) unless VRR off and the limit divides the refresh (since 2026-12-23, with Low-latency output on: unless VRR off and the limit is not below the refresh) | compositor holds FIFO commits | ours better: input is read after the sleep, C |
| 3 | Commit reaches the wlserver thread, queued, compositor thread nudged | `wlserver.cpp` | same | one thread hop, U (tens of us assumed) |
| 4 | Import, then wait for the acquire fence | `steamcompmgr.cpp:9872-9874`; `commit.cpp:80-92` (image waiter thread, then nudge) | `v:steamcompmgr.cpp:7830` | two more hops; fence wait is the game's GPU work |
| 5 | Loop reads new commits, then takes the finished ones (fixed 2026-12-22; the order was the other way round, `4d25610` `steamcompmgr.cpp:11646` before `:11736`) | a fence already signalled calls `Signal()` without a nudge | still the old order (`v::9173`, `v::9254`) | before the fix such a commit waited for the next wake-up, up to `T`. Measured: [low-latency-measurements.md](low-latency-measurements.md) |
| 6 | Flip type | `steamcompmgr.cpp:11900-11931`: VRR = paint on arrival; tearing + async game + no overlay + **last paint not composited** = paint on arrival; else paint on the next timer tick | `v::9395-9418`, but `SupportsTearing()` is **false** on nested Wayland (`v:WaylandBackend.cpp:2292`) | tick path: mean `T/2 + lead` from fence to the targeted vblank, D. Since 2026-12-22 nested Wayland paints composited frames on arrival too once the host has proven tearing |
| 7 | FIFO commits released one per tick | `handle_done_commits_xwayland` (`steamcompmgr.cpp:9223`) | same | 0..`T` plus the game's queued frames, C |
| 8 | Wake-up lead before the vblank | `max(last 60 draws, 0.75) + 0.75` ms, 1.5 ms .. `T` (`vblankmanager.hpp:204-218`); VRR: upstream's | rolling draw time + 1.65 ms red zone, floor 2.4 ms while compositing | 280 Hz composite: vanilla 3.57, ours 1.5-2.5 typical (M: 1.85-1.9); passthrough: vanilla about 1.8-2.0, ours 1.5, D |
| 9 | `paint_all` | `steamcompmgr.cpp:2981` | | CPU, U |
| 10 | Composite on the async compute queue, **CPU waits for the GPU** | `WaylandBackend.cpp:1478-1486` | `v:WaylandBackend.cpp:1126-1134` | the whole composite is inside the draw time and so inside the lead. Effects 0.1-0.2 ms (M), one paint with frame generation, blur and HUD 0.65 ms mean (M); FSR/NIS U |
| 11 | HUD, crosshair, toasts and the settings overlay are drawn by a compute shader on the composites' queue, into two textures each; the composite samples the last completed one (since 2026-12-26, [overlay-drawing](../features/overlay-drawing.md); before, on the **general queue**, the game's) | `OverlaySurface.cpp`, `OverlayRaster.cpp`, `OverlayRotation.h` | mangoapp is its own client | nothing; a picture can be a paint late. On the general queue every draw held back our finished pictures at the host, see row 12 |
| 12 | Commit and flush to the host, implicit sync, no `linux-drm-syncobj` toward the host | `WaylandBackend.cpp:1516-1520` | same | none of its own. **But the flip waits for every submission of ours that is still running, also one that only lists the output images**: one job behind the game's frame, 15-20 ms late (M, 2026-12-26) |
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

1. Under tearing setting on, the paint left the arrival path for the tick path (`:11927`):
   mean `T/2 + lead` = 3.3-5.4 ms at 280 Hz, 5-10 ms at 144 Hz, to the vblank (D). This was not
   worse than vanilla on this host, which has no arrival path without VRR. **Changed
   2026-12-22**: on a host that tears, composited frames go on arrival
   ([backend-wayland](../features/backend-wayland.md#tearing)).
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
(M, V4 doc): V4 1.00 ms at 1080p, 1.58 at 1440p; V3 1.13 / 1.90; V1 0.36 / 0.52. Priority,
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
| Frame-generation estimate submitted at arrival | lead under FG | up to about 1 ms | - | tried as "Early pair" and reverted (M). Row 12 is the likely reason: it holds up the flip of the picture before | superseded 2026-12-27 by starting such a paint earlier ([pacing](../features/frame-generation-pacing.md#costly-paints-start-earlier-2026-12-27)) |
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
   are enough. `Notifications.cpp` and the settings overlay followed 2026-12-26. `DrainPrevSubmission()` never blocked on an unchanged HUD; on a changed one it could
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
| Overlay draw duration and wait | - | **missing** |
| Per-effect, FSR/NIS, zoom GPU time | effects have some | mostly **missing** |
| Why this paint was composited (bit per reason) | `Present()` | **missing**, cheap and very useful |
| Host commit and presented time, zero-copy, torn | `FeedbackCommit_t`, `presented` | exists |
| Pacer hold `D`, blur window | `PacingStatus::delayMs`, `blurWindowMs` | exists |

Built 2026-12-22 as the [delay profiler](../features/delay-profiler.md) (the paint-split
timestamps and existing stamps; no per-pass GPU split).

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

## Host deadline and wake-up lead (2026-12-22)

Read only (no runs). **R** read in source, **M** measured (journal or docs), **A** assumed.
Hyprland 0.56.2 (`H:`, `src/`), aquamarine 0.15.1 (`Q:`, `src/`). The development machine's
running session is **mango** 0.19.15 (wlroots 0.20), not Hyprland; its config mirrors the
Hyprland one (gamescope: tearing forced, VRR while fullscreen). `V` = the presented time the
timer aims at, `T` = 3.57 ms.

### When the host takes a commit

Hyprland does not wait for a point before the vblank. Damage from a commit schedules a frame
at once when no page flip is pending (`H:output/Monitor.cpp:1125`, `Q:backend/drm/DRM.cpp:2955-2990`);
after a flip completes it renders at once (`Q:backend/drm/DRM.cpp:1472-1504`,
`H:output/MonitorFrameScheduler.cpp:84`). With a flip pending no second one can be submitted
(`Q:backend/drm/DRM.cpp:2970`, `:2610`). A dmabuf commit first waits for the implicit fences
it had when it arrived (`H:protocols/core/Compositor.cpp:172`). (R)

| Case | Latest commit that still makes `V` | Confidence |
|---|---|---|
| Direct scanout, fixed refresh | submitted at once (`H:output/Monitor.cpp:2103-2204`): only the kernel latch is left. About **0.2-0.5 ms** before `V` (vblank here is 30 lines, 97 us, from the EDID; kernel commit time A) | low-medium; 1.4 ms passed in the field test, but that ran in VRR mode at full rate (M) |
| Composited, idle GPU | latch + Hyprland's draw (`H:render/Renderer.cpp:2019-2258`; about 0.15 ms of GPU): **0.4-1 ms** | low |
| Composited, game loading the GPU | draw waits for the game's job (p50 3.5-4.5 ms, M): **more than `T`**, no lead helps | medium |
| VRR | no deadline. Shown at `max(commit + latch, last flip + T)` | medium |
| Tearing | no deadline: rendered from the commit handler and flipped async (`H:desktop/view/Window.cpp:2763-2772`, `H:output/Monitor.cpp:2176`). A window rule `immediate` overrides the missing hint (`H:desktop/view/Window.cpp:1173-1175`); a visible hardware cursor blocks it (`H:output/Monitor.cpp:1978`) | medium |

- `render:new_render_scheduling` (default off): off under direct scanout
  (`H:output/MonitorFrameScheduler.cpp:14-18`); composited, it can queue a late render one
  refresh deeper. It does not move the deadline. (R)
- **A late commit is not just one late frame.** After the frame was rendered or the latch
  passed, a newer commit does not replace it: it waits for the flip, is rendered right after,
  and shows at `V + T`. The commit after that again finds a flip pending. While gamescope
  commits every refresh, the pipeline **stays one deep**: commit-to-shown = lead + `T`, however
  early the later commits are, until one refresh has no commit. (R, derived; the field test's
  5.1 ms "before" against 1.4 ms "fixed" at a 1.5 ms lead fits it, M.) The bench host has no
  such queue (it latches the newest at latch time), so it understates a miss.
- mango/wlroots commits on the output frame event or an idle schedule
  (`manage/monitor.c:1408-1466`, `:399-460`), the same one-flip-in-flight model (R, shallow).

### What real logs show

No journal holds a `status:` line (`ritz_status` was never on), so there is **no real
commit-to-shown value** beyond the Hyprland field test in
[frame-generation-host-scanout.md](../features/frame-generation-host-scanout.md) (M). Frame
generation's status lines (mango sessions) do show: gamescope's window really tears
(`torn` = `shown`, above 280/s) and is often zero-copy; the lead is often the VRR one (2.70 ms);
on fixed refresh without tearing, 311/s sent gave 229-234 shown (M). Where the window tears or
VRR is active the deadline question does not arise. This corrects 'on this host neither tears'
in the display chain above (row 14): the host rule tears without our hint. With tearing but no arrival path (Allow
tearing off), painting on arrival would save more (mean `T/2`) than any lead tuning (A).

### Design: a self-correcting lead

`lead = draw + margin`, only the margin is learned from presentation feedback.

- **Place:** pure `vblanksched::LeadLearner` in `vblankmanager.hpp` (tests beside
  `tests/test_vblank_schedule.cpp`); `CalcNextWakeupTime()` uses it instead of `MeasuredLead()`;
  `WaylandBackend.cpp` adds target vblank, wake time, draw and lead to `FeedbackCommit_t` and
  reports from `Wayland_PresentationFeedback_Presented()`. Sample only the first paint after a
  refresh-timer wake-up (as `ArmDrawSample()` marks it).
- **Sample:** `commit, target, presented, draw, lead, T, flags`, previous sample's `presented`.
  `k = round((presented - target) / T)`.
- **State:** `margin` (starts so that the lead equals today's), draw ring of 60, `bad` (largest
  margin that missed) with an expiry, miss window, clean count, fallback timer.
- **Draw:** the **second** largest of the 60 (one slow frame is ignored), floor 100 us. Keep the
  largest composited draw for 10 s as a further floor, so a passthrough stretch does not forget
  what a composite costs.

Classify each sample, first match wins:

| Sample | Test | Action |
|---|---|---|
| discarded, not a timer paint, or VRR | - | ignore |
| torn / shown at once | no VSYNC flag, or off the grid and `presented - commit < T/4` | ignore; mostly such: use today's lead |
| on time | `k == 0` | count clean |
| queued behind our own frame | `k >= 1` and `prev.presented > commit` | not evidence about the margin; 8 in a row: **drain** (skip one paint, at most once a second) |
| our fault (slow draw, late wake) | `k >= 1` and `target - commit < margin - 100 us` | the draw ring handles it |
| deadline miss | `k >= 1` otherwise | count miss |

A late game frame cannot be counted: without a new frame there is no commit and no sample.

| Constant | Value | Why |
|---|---|---|
| widen after | 2 misses in 128 samples | one lone miss is noise |
| widen step | +250 us | few steps to any real deadline |
| shrink | -50 us after 512 clean samples (about 2 s) | slow; today to the floor in about 30 s |
| margin floor | 200 us | kernel latch plus commit transit (A) |
| lead cap | `T` | as today |
| anti-oscillation | never below `bad + 100 us` while `bad` lives (5 min, doubling to 1 h) | settles instead of probing into the cliff |
| fallback | 3 widenings that do not lower the miss rate: today's lead for 60 s | a host no lead can reach (composited under load) |

A miss followed by the queue is undone by the drain, at the price of one skipped frame.
Without feedback (other backends), under VRR, and on a tearing host: today's lead exactly.
Frame generation: vblank-timer paints are sampled like any other (the margin is independent of
the larger draw); extra-timer paints (output above the refresh) are not. Add ConVars for the
old rule and for a fixed lead override (the override is what measures a real deadline), and
add the margin to `status: timer`.

**Below 1.5 ms?** On the bench host (latch 500 us, passthrough draw 0.05 ms) yes: it should
settle near a **0.65-0.75 ms** lead, about **0.8 ms** less delay than today and 0.9 ms less than
vanilla's 1.67 ms (D). On a direct-scanout host with the deadline above, similar or slightly
more. Composited under a loaded GPU, or torn or VRR: nothing to gain.

## Target = refresh oversupply (2026-12-22)

Bench: about 308 commits/s to 280 Hz, 209-241 shown, `unready` at 9.5 % (Low latency) and
22 % (Smoothness) of refreshes, 0 with fixed 2x (M, `fgdiag`).

**Can a held output image be redrawn?** Not by the code: `vulkan_select_free_output_image()`
takes only images no host attach holds, `wl_buffer.release` ends the hold, four images, and the
bench counted `no free image` 0. (R, M)

**Confirmed 2026-12-22** by the experiment below (10.0 % by the latch-time check, 0.0 % by the
commit-time fences, same run; [measurements](low-latency-measurements.md)). **Cause of `unready`:** the committed image gets a **new write fence from later
submissions that never touch it**.

1. Nested Wayland allocates output images without the WSI memory struct (the direct-scanout
   crash fix, `rendervulkan.cpp:2588`), so RADV puts them on its global buffer list
   (`radv_device_memory.c:230`, Mesa 26.3.2) and every submission of gamescope lists all of
   them. Vanilla does not. (R)
2. amdgpu adds each submission's fence to every listed buffer as `DMA_RESV_USAGE_WRITE`
   (`amdgpu_cs.c:1355`, Linux 7.3). (R)
3. `vulkan_wait()` covers the composite only. At 0.9 tick the next paint often starts before
   the host's latch; the bench host `poll()`s the dmabuf at latch time (`host.c`
   `buffer_ready()`), sees that paint's fence and drops the refresh. With one paint per vblank
   nothing is submitted between commit and latch, hence 0. (R, D)

So it is mostly **an effect of when the bench host looks**. Hyprland takes the fences when the
commit arrives (above), before the next paint exists. A real host can still be delayed where
it looks later: a composite (its GPU job waits for all other owners' fences) or a direct
flip submitted after a pending one (the kernel takes the write fences then). The real
direct-scanout runs showed 272-278 of 311 (M), so there the cost is small.

The rest of the shortfall: of 1969 refreshes, 119 had no new commit (Low latency run) although
commits are faster than the refresh. The timer is even, but the commit comes at the end of a
draw that varies between about 0.5 and 1.4 ms. (M, D)

**Why oversupply at all:** 0.9 tick is deliberate (`FrameGen/AtRefreshExtra.h`), so that a late
paint does not lose an output. It costs about 31 generated frames a second that are never
shown, plus uneven content steps; the 2026-11-04 recheck found no shown-frame gain from it
over 0.95-1.00 (M, pacing doc). Delay: the host shows the newest commit, so it adds none on a
latest-wins host; on a one-flip host it can keep the queue above (A).

**Experiment that proves it** (bench only, no gamescope change): in `host.c`, at commit time
export the fences (`DMA_BUF_IOCTL_EXPORT_SYNC_FILE`, read) and poll that file at latch,
as Hyprland does; count both ways in one run. Predicted: the old count stays at 10-22 %, the
new one is 0. Cross-check: a test build that keeps the WSI struct (safe on headless, no
scanout) drops the old count to 0 too.

**Proposed fix**, in order: (1) make the bench host look at commit time (and add its
one-flip-in-flight mode); re-measure. (2) On a host that does not tear, run Target = refresh
on the vblank timer, one paint per refresh, without needing Auto V-Sync or an async hint to
learn it (presented flags show tearing for any commit); keep 0.9 only where the output really
goes above the refresh. Check the late-paint case that motivated it (GPU-heavy game) before
removing it. (3) Keep the allocation as it is: the WSI struct would bring the GPU page fault
back. Explicit sync to the host is the clean cure but large, and KMS still needs an explicit
in-fence from the host for it.

### Fixed 2x, Low latency, Pause at refresh: nothing generated at 200 fps on 280 Hz

A flaw, following from a documented choice. The status says generating, `presented` 1.00x, no
synth ran (M). `o = max(i/2, T) = T`, `D = max(0, i - o) + margin` = about 1.5 ms. `D` has no
wake-up lead term by design ([frame-generation-pacing.md](../features/frame-generation-pacing.md),
"Low latency"). A vblank-timer paint is for `V` but knows only frames that arrived before
`V - lead`; content time `V - D` with `D <= lead` is never older than the newest of them, so
there is never a pair to interpolate (D). It hits every game with `i <= T + lead`: above about
197 fps at a 1.5 ms lead. Target = refresh differs because the extra timer paints for
`V` = now. Fix options: the library gets the lead (`D >= lead + margin` while it generates,
costing that delay), or the host reports pass-through honestly and stops compositing. A
shorter lead (above) narrows the range.

### What only a real display can settle

- Which case of the table applies and its real commit-to-shown: in a running game,
  `gamescopectl ritz_status 5`, play 30 s, `gamescopectl ritz_status 0`, then
  `journalctl --user -g 'status:'`. `latency mean` near the lead: the commit makes its
  vblank; near lead + 3.6 ms: queued; near 0: torn or shown at once. Also read `torn`,
  `zero-copy`, `host-vrr`, `lead`.
- The same with frame generation on, Target = refresh, then a fixed multiplier: compare
  `host sent / shown`.
- The deadline itself needs the lead override above (fixed refresh, tearing off in the host).
