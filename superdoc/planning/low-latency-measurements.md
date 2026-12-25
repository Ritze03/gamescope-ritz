# Low latency: measured input-to-display baseline

2026-12-22. The baseline later latency work is judged against. Ours = branch `low-latency`
(`4d25610`, FrameGen `597966c`), vanilla = upstream `fcc1341`. Code analysis of where the delay
should come from: [low-latency-analysis.md](low-latency-analysis.md).

## Short answer

- **Nothing on, 280 Hz, 200 fps game: ours 5.9 to 6.2 ms, vanilla 6.2 to 6.3 ms, no gamescope 4.9
  to 5.2 ms** (median, mouse event to picture shown). Ours is level with or slightly under
  vanilla; the difference is inside the noise. gamescope itself adds about 1 ms on this host.
- Vanilla has **no faster setting** nested on Wayland: `--immediate-flips` and
  `-f --adaptive-sync --rt` (without `CAP_SYS_NICE`, host without VRR) measure as its default.
- HUD, crosshair, FSR, NIS, one shader effect: no measurable median cost at this load.
- **Frame generation is the cost**: V4, target = refresh, 200 fps game: Low latency +1.2 ms
  (p95 +2.6), Smoothness +5.2 ms (p95 +12).
- **Auto V-Sync** with a game faster than the refresh: +5.7 ms (400 fps game on 280 Hz).
- **The result hangs on how late the host takes the picture.** Every build commits 1.2 to 1.6 ms
  before the refresh; a host that wants it earlier costs all of them a whole refresh, and ours
  (shortest lead) falls off first.

## Method

`scripts/latency-bench/` (its README has the usage). Hidden host compositor on wlroots' headless
backend with its own exact refresh grid; nested gamescope (`--backend wayland`, `-W -H -w -h`
1920x1080, `-r` = host refresh); an SDL2/OpenGL client under Xwayland with a locked pointer. The
host injects relative motion every 40 to 70 ms (random), the client shows the event count as black
and white cells, the host reads them from the picture it latched. All times `CLOCK_MONOTONIC`:

t0 injected, t1 received by the client, t2 client presents it, t3 committed to the host, t4 shown.
total = t4-t0, input = t1-t0, game = t2-t1, commit = t3-t2 (waiting for gamescope's wake-up plus
painting), host = t4-t3.

No gamescope code was changed or instrumented; both builds are treated alike. Both built with
`scripts/gentle-build.sh` (release, `-O2`, no LTO, `-g0`, lld); vanilla with `-Denable_tests=false`
(its tests need a library that was not installed; tests are not part of the binary). Implicit
Vulkan layers disabled, audio off (ours: `audio.capture` off in every profile).

Machine: AMD RDNA 3 desktop GPU, radeonsi/RADV. The measured processes were confined to 6 threads
(3 cores). Another, light game session ran on the same GPU at about 10 fps (GPU busy 0 to 17 %
between runs, load average 1.5 to 6). Builds elsewhere were waited out; no recorded run overlapped
one.

## Noise

Five interleaved runs of 150 events each per case. Run medians of one case spread over up to
0.9 ms (typically 0.4). The three vanilla cases that behave identically (default, immediate, best)
came out at 6.17, 6.28 and 6.44 ms. So: **differences under about 0.3 ms are not resolved**, and a
single run says little. p95 repeats within about 0.5 ms. Frame generation cases spread more.

A client rate in a simple ratio to the refresh (200 on 280) freezes one phase per run and doubled
the spread; the client therefore runs 0.37 % above the asked rate.

## Results

Milliseconds; total = median (lowest and highest run median). Columns input to host are medians.

### 280 Hz, 200 fps game

| case | n | total | p95 | p99 | input | game | commit | host |
|---|---|---|---|---|---|---|---|---|
| no gamescope | 750 | 4.94 (4.68-5.16) | 7.89 | 8.58 | 0.09 | 2.29 | 0.07 | 2.36 |
| vanilla, default | 750 | 6.17 (6.01-6.23) | 9.22 | 9.58 | 0.12 | 2.34 | 2.13 | 1.62 |
| vanilla, `--immediate-flips` | 750 | 6.28 (6.25-6.36) | 9.02 | 9.57 | 0.12 | 2.59 | 2.06 | 1.63 |
| vanilla, `-f --adaptive-sync --rt` | 750 | 6.44 (6.04-6.63) | 9.18 | 9.84 | 0.13 | 2.44 | 2.16 | 1.63 |
| ours, default | 750 | 5.91 (5.68-6.26) | 8.89 | 9.39 | 0.12 | 2.56 | 1.91 | 1.46 |
| ours, everything off (wake-up off) | 750 | 6.26 (5.85-6.72) | 9.07 | 9.91 | 0.12 | 2.45 | 2.02 | 1.63 |

"Ours default" has one optional thing on, Low-latency wake-up (`vblank_measured_lead`), so the
last two rows are also that switch on against off. Against "no gamescope", what a build adds sits
in the display part (commit + host): 3.4 to 3.8 ms against 2.4 ms.

One feature at a time, ours unless said; 3 runs, separate series (compare within a series):

| case | n | total | p95 | p99 | commit | host | composited |
|---|---|---|---|---|---|---|---|
| default (series A) | 450 | 6.16 (5.84-6.29) | 8.74 | 9.23 | 2.16 | 1.46 | no |
| HUD, steady digits | 450 | 5.96 (5.96-6.04) | 9.17 | 9.78 | 2.40 | 1.20 | yes |
| HUD, changing digits (Immediate) | 450 | 6.05 (5.79-6.21) | 8.89 | 9.83 | 2.28 | 1.20 | yes |
| crosshair | 450 | 5.96 (5.87-6.44) | 8.98 | 9.48 | 2.38 | 1.20 | yes |
| FSR at native | 450 | 6.04 (5.73-6.07) | 8.75 | 9.31 | 2.26 | 1.19 | yes |
| vanilla, FSR at native | 450 | 6.10 (5.91-6.14) | 8.99 | 9.93 | 1.86 | 1.63 | no (by code) |
| default (series B) | 360 | 6.00 (5.83-6.25) | 8.99 | 9.52 | 2.12 | 1.46 | no |
| NIS at native | 360 | 5.94 (5.94-6.02) | 8.70 | 9.47 | 2.29 | 1.20 | yes |
| vanilla, NIS at native | 360 | 6.25 (6.21-6.28) | 9.14 | 9.81 | 2.05 | 1.63 | no (by code) |
| Vibrancy effect | 360 | 5.96 (5.88-6.17) | 8.95 | 9.43 | 2.28 | 1.14 | yes |
| Auto V-Sync (no effect below refresh) | 360 | 6.01 (6.01-6.20) | 8.92 | 9.80 | 2.16 | 1.46 | no |
| game at 2560x1440, linear | 360 | 5.94 (5.88-6.13) | 8.83 | 9.34 | 2.15 | 1.45 | no |
| vanilla, same | 360 | 6.36 (6.18-6.38) | 9.04 | 9.77 | 2.11 | 1.55 | ? |
| game at 2560x1440, FSR | 360 | 5.98 (5.73-6.51) | 9.18 | 9.62 | 2.29 | 1.17 | yes |
| vanilla, same | 360 | 6.31 (6.26-6.60) | 9.05 | 9.56 | 2.11 | 1.54 | ? |
| motion blur | 360 | 6.44 (6.44-6.62) | 9.15 | 9.82 | 2.85 | 0.92 | yes |

Frame generation V4 (series B; "shown" = different pictures the host got to show per second):

| case | total | p95 | p99 | first blend | commit | shown |
|---|---|---|---|---|---|---|
| Low latency, fixed 2x (does not generate here) | 5.78 (5.67-6.11) | 8.99 | 9.47 | 5.78 | 2.61 | 201 |
| Smoothness, fixed 2x | 7.83 (7.78-7.88) | 12.37 | 13.25 | 7.38 | 4.15 | 280 |
| Low latency, target = refresh | 7.20 (7.20-7.66) | 11.61 | 13.32 | 7.11 | 2.88 | 232 |
| Smoothness, target = refresh | 11.18 (10.96-11.76) | 20.89 | 24.75 | 10.46 | 6.62 | 210 |
| Low latency + Mouse warp | 7.52 (7.51-8.14) | 12.46 | 15.20 | 7.44 | 3.03 | 226 |
| HUD + crosshair + Low latency | 7.48 (7.33-7.83) | 12.62 | 17.17 | 7.39 | 3.00 | 231 |

### Other game rates, 280 Hz (2 runs, 240 events; total median / p95)

| game | no gamescope | vanilla | ours default | ours wake-up off | ours FG Low latency |
|---|---|---|---|---|---|
| 100 fps | 7.59 / 12.46 | 8.79 / 13.46 | 8.47 / 13.28 | 9.11 / 13.65 | 10.18 / 17.11 |
| 400 fps | 3.84 / 6.39 | 4.88 / 7.09 | 4.72 / 6.89 | 5.00 / 7.27 | 4.78 / 6.83 |
| uncapped | 2.36 / 5.72 | 3.63 / 5.18 | 3.37 / 4.99 | 3.71 / 5.22 | 3.64 / 5.10 |
| vsync (FIFO) | 8.73 / 10.53 | 3.51 / 5.21 | 3.25 / 5.03 | 3.42 / 5.23 | 3.36 / 5.05 |

Ours with Auto V-Sync, 400 fps game: 10.41 / 11.93 (the game is held at 280 and blocks in its swap).
The FIFO "no gamescope" row is not a fair floor: Mesa on Wayland and Xwayland queue differently.

### 144 Hz (2 runs, 240 events; total median / p95)

| game | no gamescope | vanilla | ours default | ours wake-up off | ours FG LL | ours FG Smoothness | mix |
|---|---|---|---|---|---|---|---|
| 200 fps | 6.89 / 10.98 | 7.88 / 12.08 | 7.80 / 11.62 | 7.67 / 11.88 | 7.59 / 12.17 | - | - |
| 100 fps | 8.91 / 15.03 | 10.27 / 16.50 | 10.19 / 15.89 | 10.23 / 16.14 | 13.47 / 24.13 | 18.39 / 30.58 | 13.24 / 21.15 |

### When the host takes the picture earlier (`--latch-us`, default 500 us before the refresh)

| total median, 280 Hz, 200 fps | 500 us | 1500 us | 2500 us |
|---|---|---|---|
| no gamescope | 4.94 | 6.05 | 7.24 |
| vanilla default | 6.17 | 6.30 | 9.64 |
| ours default | 5.91 | **9.55** | 9.72 |
| ours, wake-up off | 6.26 | 6.20 | 9.96 |

A cliff, not a slope: a commit that is too late waits a whole refresh. Vanilla's margin is only
about 0.1 ms larger than needed at 1500 us; composited and frame-generating paints of ours commit
later still (host 0.9 to 1.3 ms) and would miss a 1500 us deadline too (not run). **Where a real
compositor's deadline lies has to be measured on the real display**, and it decides whether
Low-latency wake-up helps or costs a refresh.

## Where the time goes (280 Hz, 200 fps)

- **Game, about 2.4 ms**: half a game frame; the event waits for the client's next frame.
- **Commit, about 2 ms**: from the client's swap to gamescope's commit. Almost all of it is
  waiting for the wake-up: passthrough paints take 0.02 to 0.07 ms (vanilla logs a lead of
  1.67 ms, ours 1.50 ms). Composited paints take 0.4 to 0.6 ms (HUD, FSR, effects), frame
  generation 1.4 to 2.2 ms.
- **Host, about 1.5 ms**: commit to refresh, set by the lead.

## Claims of the code analysis, checked

| claim | result |
|---|---|
| `--immediate-flips` does nothing in vanilla nested | consistent (same numbers) |
| FSR/NIS at native composites in ours, passes through in vanilla | ours composited 100 %; vanilla's paint time stayed 0.02 ms. Median cost not resolved |
| A changing HUD stalls some paints and widens the lead | not seen: p99 9.83 against 9.23 ms is inside the noise, lead at run end 1.50 ms. The client loads the GPU next to nothing, so the general-queue wait it rests on cannot be expected here |
| Tearing on against off | **not measurable**: the OpenGL client's commits never ask for async, so ours never sends the hint |
| VRR on against off | **not measurable**: the host has no VRR |
| Frame generation delay at 200 fps, 280 Hz: LL 1.4-2.4 ms, Smoothness about 5 ms | LL +1.2, Smoothness +5.2 ms median |

## Seen on the way

- **Target = refresh sends more pictures than the host can show**: about 308 commits/s on 280 Hz
  (the documented 0.9-tick oversupply), but the host showed only 209 to 236, because in 10 to
  22 % of refreshes the newest commit's GPU work was not finished when it looked
  (`unready` in `results.jsonl`; 0 with a fixed 2x multiplier, which showed 280, and in
  passthrough). Possibly an output image being redrawn while it still waits to be shown, possibly
  a property of this host; not investigated.
- Fixed 2x with Low latency and Pause at refresh did not generate at 200 fps on 280 Hz.
- With an empty shader cache, the first frame-generation paint of a session blocked for 1.4 s.

## What carries over to a real display, and what does not

Carries over (both builds see the same host):
- Comparisons between builds and settings in passthrough; the frame generation and Auto V-Sync
  costs, which are pacing, not host behaviour.
- The commit column: it is gamescope's own schedule.

Does not, or only with care:
- Absolute totals. There is no scanout (a real panel adds up to one refresh from top to bottom),
  no pixel response, and no real mouse or USB polling.
- The host column, which is set by `--latch-us`. A compositing Hyprland takes the picture earlier
  than direct scanout does, and draws on the GPU behind the game; neither is modelled.
- VRR, tearing, direct scanout, HDR, DRM (embedded) mode: not covered.
- GPU contention: the client costs next to nothing, so everything that waits for the game's GPU
  work (composites, overlay draws, frame generation queueing) is measured at its best.
- Vulkan games through the WSI layer, keyboard input, other resolutions than 1080p, Motion
  versions other than V4: not measured.
- **Mouse warp's effect is not measured**: the marker is static, so a turned picture cannot show,
  and the warp stayed in "learning" (no camera). Its row only says it costs about nothing.

## 2026-12-25: what each switch saves, against the delay profiler

Four positions of Low-latency wake-up and Low-latency output on every host kind, 60 to 240 events each: the
profiler's own numbers match the differences measured here. Table and the one gap (FPS limit):
[delay-profiler.md](../features/delay-profiler.md#savings).

## 2026-12-22: same-pass commit handling and the HUD draw, old against new

Old = `85d0711`; new = the two changes of the [analysis](low-latency-analysis.md)'s shortlist 1
(HUD and crosshair drawn off the paint's path) and 2 (ready commits taken in the same pass).
Same method and machine as above; old and new runs interleaved, 150 events per run, 280 Hz,
200 fps game. **No timing difference is resolved in any case.**

Total median in ms (lowest and highest run median), p95 / p99:

| case (runs per build) | old | new |
|---|---|---|
| default (5) | 6.23 (5.91-6.30) 9.20/9.69 | 6.09 (5.79-6.29) 8.80/9.63 |
| HUD, changing digits (5) | 5.93 (5.77-6.16) 8.99/9.81 | 6.14 (5.61-6.23) 8.89/9.41 |
| crosshair (3) | 5.98 (5.92-6.12) 8.90/9.94 | 6.13 (6.04-6.14) 8.98/9.57 |
| FG Low latency, target = refresh (3) | 7.39 (6.68-7.40) 11.48/14.94 | 6.99 (6.92-7.38) 11.70/14.85 |
| HUD + crosshair + FG (3) | 7.31 (7.26-7.95) 12.27/15.86 | 7.33 (7.32-7.35) 12.54/14.90 |
| **game loaded** (`--gpu-load 4`, GPU about 83 % busy) | | |
| HUD, changing digits (5) | 12.94 (12.57-13.11) 17.01/17.80 | 12.91 (12.81-12.99) 17.31/17.82 |
| crosshair (3) | 13.00 (12.12-13.00) 17.04/17.45 | 12.50 (12.44-12.82) 17.08/17.86 |
| **second process loaded** (`--gpu-hog 3`, GPU about 69 % busy) | | |
| HUD, changing digits (5) | 8.54 (7.24-10.81) 11.54/12.61 | 8.88 (6.43-10.43) 12.10/12.85 |
| crosshair (5) | 7.44 (5.44-9.49) 9.36/10.06 | 6.96 (6.80-8.10) 9.46/9.83 |

The loaded-game **default** case (nothing composited, which neither change should touch) is not in
the table: its run medians fall anywhere from 8.6 to 14.7 ms in both builds. Over 10 more
interleaved runs each, old 14.25 against new 14.6 ms, p95 19.3 in both, p99 22.5 against 22.6.

**The HUD change could not be shown to save time here.** With the load in the game, the composite
itself (compute queue) waited about 4.3 ms, the same with a static crosshair as with changing
digits, so the draw it no longer waits for was not the longer wait; lead 3.57 ms in both builds.
With the load in a second process the composite slowed too (about 3 ms with changing digits in
both builds). The `status:` line shows the mechanism at work: about 7 to 8 paints a second showed
the previous digits (`late`), each of which would have waited for the general queue before. How
long that wait was is not measured: the paint split only runs under frame generation. The 3 to
9 ms stalls in [frame-generation-pacing](../features/frame-generation-pacing.md) were seen with a
real game; whether this removes them there is unchecked.

**Frame generation under a loaded game collapses in both builds** (`--gpu-load 4`, V4, Low
latency, target = refresh): 26 to 28 pictures a second shown from a 200 fps game, draw time
14 to 18 ms, total median 37 to 40 ms, p99 120 to 220 ms. Not investigated.

**Ready commits** (`status:` counters; the bench's OpenGL client uses implicit sync and never
has one, so these are from a hidden headless gamescope with `vkcube`):

- Old order: every commit ready at import waited for a later pass. X11 `vkcube` immediate or
  mailbox: about 800 to 1100 a second ready, of which only 10 to 23 in a pass that was a tick.
  FIFO: about 280 a second ready, none in a tick pass.
- New order: none taken later, X11 and native Wayland alike.
- What it gains, derived and not measured: on the tick-paced path only the commits that arrive
  in the tick's own pass gain (up to one refresh, about 1 to 2 % of frames, nothing on the
  median). Under VRR and tearing, where a finished commit paints at once, every ready commit used
  to wait for the next wake-up. The bench has neither.

**Native Wayland FIFO client stuck on its first frame** (headless, `--expose-wayland`,
`vkcube --wsi wayland --present_mode 2`): stalls on the old build and on vanilla, runs with the
new order. The first commit is drained before its window is in the window list and is dropped, so
the client never gets a frame callback. The new order only narrows that window (inferred from the
code, not proven); draining `wlserver_xdg_commit_queue()` before checking `wlserver_xdg_dirty()`
should close it.

## 2026-12-22: composited frames painted on arrival under tearing

The change: [backend-wayland.md](../features/backend-wayland.md) "Painting on arrival, also
when composited". Builds: **before** = the branch tip without it, **after** = with it,
**vanilla** = upstream `fcc1341`. Client: the bench's Vulkan client through each build's own WSI
layer (MAILBOX, so it may tear). Host kinds: `tear` (tearing forced, shown when the commit's
fences signal), `vrr`, `notear`, see `scripts/latency-bench/README.md`. Total input-to-shown
median in ms, run range in brackets; runs of the builds interleaved; 3 to 5 runs of 100 to 120
events.

**Noise.** Run medians of one configuration spread 0.3 to 0.5 ms (one outlier run of up to
3 ms in some series). The VRR 200 fps case shows it: before and after run the same code there
and still differed by 0.3 ms. A difference under about 0.5 ms decides nothing.

### 280 Hz, 200 fps game

| Host | HUD on, before | HUD on, after | vanilla |
|---|---|---|---|
| tear | 4.61 (4.56-4.84) | **3.10** (2.95-3.20) | default 4.58 (4.53-5.15), best 4.56 (4.54-4.94) |
| vrr | 2.92 (2.81-3.00) | 2.63 (2.56-2.97), same code | best 2.63 (2.58-3.11) |
| notear | 6.03 (5.76-6.22) | 6.19 (6.05-6.58) | default 6.24 (6.13-6.34) |

- Tearing: p95 7.56 to 5.21, p99 8.29 to 5.38; gamescope's GPU use 3.9 to 1.2 % (one paint per
  game frame instead of one per tick plus the cursor's). Passthrough (no HUD) is 2.9 to 3.0
  either way, so composited now costs about 0.1 ms over passthrough.
- The same with crosshair (4.96 to 2.69), FSR (4.66 to 2.96), one effect (4.60 to 3.26), and at
  144 Hz (6.42 to 3.10; vanilla 15.75, where it holds the game below the refresh it asks for).
- A host that advertises the tearing protocol and does not tear: unchanged, the proof never
  comes.
- Auto V-Sync on: 3.05 on the tearing host, 6.21 (before 6.18) on the other.

### Faster games (280 Hz)

| Host, game | before | after | game fps before / after | compute GPU % before / after |
|---|---|---|---|---|
| tear, 600 fps | 3.23 | **1.30** | 602 / 602 | 4.8 / 3.7 |
| tear, uncapped | 2.13 | **0.73** | 9211 / 8884 | 1.8 / 6.8 |

VRR, uncapped: not changed (2.3 to 2.5, about 48 % compute); vanilla best 5.76.

**The bound on composited arrivals** (paints per refresh, game uncapped, HUD on):

| Bound | tear ms / GPU % | vrr ms / GPU % |
|---|---|---|
| none (old code) | 2.18 / 1.8 (on the tick) | 2.46 / 49 |
| 2 | 1.24 / 3.5 | 3.08 / 3.4 |
| **4** | 0.75 / 6.8 | 2.56 / 6.6 (and 2.77 against 2.26 in a later series) |
| 8 | 0.53 / 13.3 | 2.28 / 12.9 |

So tearing is bounded at four and VRR is left unbounded: any bound that saves GPU there shows an
older picture.

### With the GPU loaded (tear host)

| Load | before | after | vanilla |
|---|---|---|---|
| the game itself (`--gpu-load 4`, zink, 200 fps, 5 runs) | 9.99 | **7.21** (passthrough 6.83) | 14.32 |
| another process (`--gpu-hog`, 3 runs) | 7.76 | **3.15** (one run 5.92) | 9.86 (one run 5.67) |
| the game, uncapped (`--gpu-load 1`) | 6.73 | **5.17** | - |

At uncapped under load the game loses about 4 % of its frames (1007 to 969 fps) to the extra
composites.

### Commit-time fence check

With frame generation's Target = refresh on a host that does not tear, the old latch-time check
called 10.0 % of the bench's frames unready (510 of 5095); checked at commit time, as the host
does, 0.0 %.

### Limits

The bench's tearing host takes a picture as shown the moment its fences signal; there is no
scanout, and no real tearing compositor was measured.
