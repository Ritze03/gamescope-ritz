# Delay profiler

Two groups in **OTHER > Compatibility** (`system.diagnostics`), since 2026-12-22: **Delay while
playing** and **What adds delay**. The user's request: *"a simple profiler in the diagnostics
group, where the user can easily check which features/layers add how much delay."* Rows only: no
graphs, history, export or setting. Code: `src/DelayProfile.h` (smoothing and splitting, pure,
`tests/test_delay_profile.cpp`), `DelayProfile_Note()` in `steamcompmgr.cpp` (one sample per new
game frame shown), rows in `src/Overlay/PanelDiagnostics.cpp`. Background:
[low-latency analysis](../planning/low-latency-analysis.md#profiler-what-exists-and-what-is-missing).

## "While playing"

The open settings overlay or launcher forces compositing and ends tearing, so live values would
describe the menu. While either is in the picture, and for 0.5 s after, nothing is recorded: the
panel keeps the last values from play, including which features were on. A changed setting shows
after closing the menu, playing a moment and reopening.

Values are means over the last complete second. A value that stopped being sampled more than
3 s before the last recorded frame is dropped.

## Total and its parts

Three consecutive spans per new game frame, so they add up:

| Row | From, to | Kind |
|---|---|---|
| Waiting for refresh | the frame's fence signalled (`commit_t::present_time`), `paint_all()` begins | measured |
| Drawing | `paint_all()` begins, the backend's `Present()` returns (includes the GPU wait) | measured |
| Desktop showing it | the surface commit, the presentation feedback's presented time (`FeedbackCommit_t::ulCommitNs`) | measured, nested Wayland only |
| Total added | the sum of the three | without the third: shown as `+ desktop` |

"Desktop showing it" reads **not measured** where no feedback comes (DRM, SDL, OpenVR, headless,
or a host without it); 0 would be a lie. The screen's own delay is never included. The desktop's
part is averaged over all new host commits, not frame by frame, and its few microseconds of
overlap with Drawing (commit to `Present()` return) are ignored.

**Picture** says whether the frame was passed through or redrawn, and for which features.
**New frames go out** says whether they were painted when they arrived or on the refresh tick
(mixed between 20 % and 80 %).

## What adds delay

| Row | Value | Kind |
|---|---|---|
| Graphics card work | GPU time of the whole composite (plus frame generation's own submission) | measured, timestamps |
| Shader effects | the effects pre-pass's timer (`vulkan_effects_gpu_us()`) | measured, part of the above |
| FSR / NIS, HUD and crosshair, Zoom | "in the shared pass" or "off" | no number |
| Frame generation | the pacer's hold `D` (`PacingStatus::delayMs`) | estimate, on top of the total |
| Motion search | frame generation's own command buffer, per game frame | measured, part of Graphics card work |
| Motion blur | half the shutter window (`blurWindowMs / 2`) | estimate, on top of the total |

`Why` no per-feature numbers for the shared pass: a timestamp pair brackets one command buffer
whose dispatches overlap on the GPU, so it cannot be split honestly; and part of a feature's cost
is that it forces a redraw at all, which shows in Waiting and Drawing.

Frame generation's and blur's estimates are not in the total: they are content age (how old the
pictured moment is), not time between the three stamps.

## Cost

With the menu closed: per new game frame a few clock reads, the reason flags and a mutex; per
host presented event one more; and GPU timestamps on at most ten composites a second
(`kGpuEvery`), read back a paint later without waiting. With frame generation on, its paint
split already timed every composite and now feeds this too (status-line statistics are kept
apart). Nothing is added when a frame is passed through, and no readback blocks the paint thread.
The effects timer was already always on while effects are.
