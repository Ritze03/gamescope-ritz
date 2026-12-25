# Frame limiter

The Display > **Frame limiter** area (`display.frame_limiter`, `src/Overlay/PanelDisplay.cpp`, its
`display.fps_limit` stepper) caps the *game's* frame rate. The compositor side lives in
`src/FpsLimitApply.h` (what is pushed and when) and `g_uLimiterPaceFps`; for Vulkan games the pacing
itself happens in the WSI layer through `src/LimiterPace.h` ([vk-wsi-layer.md](vk-wsi-layer.md)).

## The switch and the number (2026-12-25)

`display.fps_limit.enabled` is the area's main switch, `display.fps_limit` the number (10 to 480 in
tens), which stays while the limiter is off. Stored as before: `gamescope.fps_limit`, 0 = no limit;
beside it `gamescope.fps_limit_kept`, the remembered number (60 when a file has none). `Why:` one
file is read by older builds too, so the old key keeps its meaning and nothing new is needed to
read it. "Reset to inherited" on either row drops both keys. The frame budget meter is not on the
page any more; the picture beside the limit shows it.

## Frame generation and the Frame limiter

The Frame limiter caps the *game*; [frame generation](frame-generation.md) multiplies the
capped rate on screen, and never caps the game itself. refresh/N is the natural pairing
(144 Hz, limit 48, 3x). Frame generation reads the refresh the vblank timer ticks at: the
nested refresh if set, else the output refresh, and steps N down when the game is too fast
for it.

## The saved limit is applied at launch and on a profile switch (2026-11-04)

Nothing used to apply `gamescope.fps_limit` outside the stepper's own edit: the startup config
apply returns before the compositor exists, and the panel's reload push skipped it on purpose. So
the stepper showed the saved 120 while the game ran uncapped until the stepper was touched. Now
`PanelDisplay_ApplyConfigFpsLimit()` (`PanelDisplay.cpp`) runs once in `steamcompmgr_main()` as soon
as the Xwayland servers exist, and again from `main.cpp`'s live-apply hook on a profile switch (0
included, so a switch to a profile with no limit uncaps). It uses the stepper's own setter (the
`g_nCombinedAppRefreshCycleOverride` path, plus the `GAMESCOPE_FPS_LIMIT` property at startup), and
`update_runtime_info()` puts the rate in the limiter file, which the layer reads per present, so
the game may start before or after.

The limiter file lives in `/dev/shm` (`gamescope-limiter-XXXXXXXX`, mode 0600, `main.cpp` via
`MakeTempFile`'s directory parameter), falling back to `$XDG_RUNTIME_DIR` if `/dev/shm` cannot be
used; a preset `GAMESCOPE_LIMITER_FILE` is respected. It is unlinked at a clean exit; after a crash
the 8-byte file stays behind in `/dev/shm` (nothing reads it).

- `Why` `/dev/shm` and not the runtime dir (found 2026-11-22): inside the Steam Linux Runtime
  container the runtime dir is private (only a few sockets are bound in), so the file was invisible
  to the layer and no limit, Auto V-Sync included, reached a containerised Vulkan game. `/dev/shm`
  is shared between host and container.

- `Why` only a change of the configured value is pushed (`fpslimit::NeedsPush()`,
  `src/FpsLimitApply.h`): the hook fires on every config change, and a limit set live meanwhile
  (the `gamescope_control` protocol, `debug_set_fps_limit`, the stepper) must survive an unrelated
  reload.
- An explicit `--framerate-limit` wins over the profile (`Opt::FramerateLimit`), and is now applied
  through the same setter: the bare variable it used to set was zeroed by the first frame's
  `update_app_target_refresh_cycle()`.

## The limiter holds every Vulkan game (2026-11-03)

The compositor only holds commits flagged FIFO (`wlserver_surface_is_fifo()` from the
`set_present_mode` the layer sends), and the layer always forces MAILBOX at the driver. The layer
used to report the app's own mode unless the app was "frame-limiter aware" (DXVK >= 2.3 /
vkd3d >= 2.12), so a game presenting MAILBOX / IMMEDIATE (vsync off: CS2, Forza under
vkd3d-proton, Minecraft's LWJGL Vulkan) was never held. While the limiter is active the layer now
reports FIFO to the compositor for every app (`layer/VkLayer_FROG_gamescope_wsi.cpp`,
`QueuePresentKHR`); aware apps still also see FIFO-only mode lists and get `OUT_OF_DATE` once on a
limiter flip, unchanged. `Why:` tearing is moot when the user asked for a cap, and the report is
only the compositor's pacing hint, not what the driver presents. Needs the layer's
`GAMESCOPE_LIMITER_FILE` (set by `main.cpp`) as before. Since 2026-11-04 this applies only while the
limiter is on the vblank grid; see the next section (since 2026-12-23, with Low-latency output on,
that is only a limit equal to or above the refresh).

## The limiter paces Vulkan games in the layer (2026-11-04)

The compositor's limiter works at its paints: without VRR it releases every Nth vblank (an integer
divisor, so 120 on 280 Hz is really 140); with VRR a time schedule is only looked at when something
wakes the loop. A Vulkan game is now paced by the WSI layer instead: `update_runtime_info()` writes
a second word to the limiter file, the rate to pace to (`g_uLimiterPaceFps`, set in the main loop),
and after each present the layer sleeps to an absolute deadline
(`limiterpace::NextDeadline()`, `src/LimiterPace.h`, `clock_nanosleep`) and reports MAILBOX so the
compositor holds nothing. No per-frame traffic, no protocol: it reaches X11 bypass, X11 non-bypass
and native Wayland swapchains alike.

- **Who paces** (`limiterpace::LayerPaces()`): the layer, unless VRR is off, none of frame
  generation / motion blur / the lag spike buffer is on, and the limit is one the vblank grid
  keeps: with [Low-latency output](display-general.md#low-latency-output-displaylow_latency_output)
  on (the default), a limit equal to or above the refresh; with it off, a limit that divides the
  refresh. A game without our layer (GL, plain X11) never reads the word and is limited as before,
  on the grid, frame callbacks included.
- **Below the refresh the layer paces (2026-12-23).** `Why:` a Vulkan game at a limit of 40 on
  280 Hz with VRR and frame generation off showed +100 ms added delay in the
  [delay profiler](delay-profiler.md), 0.66 ms with VRR on. From the code: 40 divides 280, so the
  grid held the game; it renders ahead until its swapchain is full and about four finished frames
  wait in line (4 x 25 ms). The layer sleeps before the game's next frame, so nothing queues. The
  delay was read from the profiler in one game; the new path has not been measured.
  - The trade: without VRR or tearing the layer's timer is not locked to the display, so a frame
    can be shown up to one refresh late, and near the refresh it can beat. Small at high refresh
    rates, visible at 30 on 60 Hz. Switching Low-latency output off brings the grid back.
  - With Allow tearing on, such a limit can now tear: the layer reports MAILBOX, which the
    compositor treats as async, as it already did for limits that do not divide the refresh.
- `Why` a limit equal to the refresh stays on the vblank grid: it is exact there and locked to the
  display, where a timer would beat against the refresh (60 on 59.94 Hz drops a frame every 16 s;
  the refresh is compared in rounded Hz, so that counts as equal).
- **Where it sleeps**: after the present, before the game's next frame, where Minecraft's own
  limiter sleeps, so input is read after the wait. Sleeping before the driver's present was tried:
  no better on output, and it delays a finished frame by the whole sleep.
- **Why not at the paints.** Traced with the paint times beside the game's acquire and present
  times: under the old limiter the game sat blocked in `vkAcquireNextImageKHR` for 6.0 ms per
  frame, and came back 0.01 ms (median) after a paint's wake-up, because that is when a held commit
  is let go and its buffer freed. With about 3 ms of CPU to record its frame it then presented
  right before the next paint, 883 of 3000 paints fell within 1 ms after a present, and those
  waited 5.4 ms on average, 7.4 at most, for the frame that had just been queued. The game's limiter
  and the layer's put the frame at whatever phase the timer gives, so it hits fewer paints, and a
  paint that is hit waits only for what is left of the burst. That is the gap between the 6.5 and
  3.5 ms maxima under the two limiters. It stopped mattering much once the wait itself was fixed,
  see [frame-generation](frame-generation-pacing.md#paints-behind-the-games-gpu-burst-2026-11-04), but the
  held game stays wrong: output locked at 2.00x, and a limit that is not the number asked for.
- `Why` a word in the limiter file and not the frame gate the Hold game switch used: the layer
  already reads that file at every present; the gate needs compositor traffic per frame, and a timer
  on the compositor's loop to make it exact.

Measured (Minecraft, 280 Hz, VRR on, Target = refresh, Smoothness, HUD fix in, same session, two
25 s runs each; the worktree build with the limiter path switched live):

| Limit | Old limiter | Layer |
| --- | --- | --- |
| 90 | game 89, output 121-164 | game 90, output 311 |
| 120 | game 118, output 243-281 | game 120.5, output 311 |
| 160 | game 157, output 310 | game 160, output 311 |

Before the HUD fix, and for comparison Minecraft's own limit of 120 in the same scene: old limiter
game 113-117, output 220-240; layer game 121, output 299-300; Minecraft's own game 119, output
300-301, `other` paints missing 35-41% in both. With VRR off the old limiter gave output 184-195
and the layer 302.

**Not verified live:** a game that does not bypass Xwayland (frame callbacks are still gated there,
so with VRR it may run a little under the limit); DXVK / vkd3d-proton games (the limiter-aware
path), Minecraft being the only game tested. With frame generation off the rate was checked
headless only (vkcube at 280 Hz, frames over time: limit 120 gave 119.5 on X11 bypass with FIFO,
119.8 with MAILBOX, 118.6 on native Wayland; limit 140, on the grid, 139.9; at 60 Hz, limit 60,
60.1), not by eye on a display.

## Auto V-Sync: a runtime limit on top (2026-11-22)

The Display > General switch **Auto V-Sync** ([display-general.md](display-general.md#auto-v-sync-displayauto_vsync))
lowers "no limit" or a limit above the refresh to the refresh while the nested Wayland output cannot
show frames faster (tearing off, a host found not to tear, or gamescope compositing its paints,
which makes every paint a sync flip, one per vblank-timer tick). It is applied in
`update_app_target_refresh_cycle()` after `g_nSteamCompMgrTargetFPS` was computed from
`g_nCombinedAppRefreshCycleOverride`, so the stored `gamescope.fps_limit`, the stepper and every
other way to set a limit keep their values; `steamcompmgr_auto_vsync_fps()` says whether it is in
force. Measured headless (sway, 120 Hz, vkcube): the stepper and the profile still read 0 after the
auto limit engaged and lifted; a user limit of 60 stays 60.

**Phase lock.** A limit equal to the refresh must sit on the host's refreshes, or two nearly equal
clocks drift and a frame is skipped or repeated every few seconds. So Auto V-Sync acts only where
`limiterpace::LayerPaces()` keeps it on the vblank grid (no VRR, no frame generation / motion blur,
and the limit is not below the refresh, whatever Low-latency output says): divisor 1, the compositor releases one held FIFO commit per vblank,
and the vblank timer follows the host's `presented` times (`MarkVBlank()`). The layer's own
sleep-to-deadline timer is never used for it. The game's frame times as the game sees them are
bursty under this hold (vkcube at 120 Hz: about half 16.6 ms and half 0.2 ms, 120 a second) exactly
as under a user limit of 120 without Auto V-Sync; that is the held-commit backpressure, not what the
host is sent (at most one commit per vblank). The same holds when the limit engages because gamescope
composites its paints (2026-11-22): measured headless with tearing on and `composite_force 1`, the
`status:` line reads `limiter user 0 target 120 file 1,0 grid`, the game at the vblank-timer rate.

## Related

- [frame-generation.md](frame-generation.md), [frame-generation-limits.md](frame-generation-limits.md) — the capped rate frame generation multiplies.
- [vk-wsi-layer.md](vk-wsi-layer.md) — the layer half of the pacing.
- [resolution-and-refresh.md](resolution-and-refresh.md) — where this page was split from.
