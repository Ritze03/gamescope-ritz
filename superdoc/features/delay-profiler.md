# Delay profiler

One row, **Delay profiler**, in **OTHER > Compatibility** (`system.diagnostics`, id
`diagnostics.delay_profiler`), since 2026-12-22. Its value is the total added delay; selecting it
shows everything else in the Inspector. The user's request: *"a simple profiler in the diagnostics
group, where the user can easily check which features/layers add how much delay."* It began as 15
rows in two groups; then the user asked: *"make the profiler a single entry in the main gui pane,
with all of the values sitting inside of the inspector rail. If it makes sense, you can add a
graph."* No history, export or setting. Code: `src/DelayProfile.h` (smoothing, splitting and the
graph's ring, pure, `tests/test_delay_profile.cpp`), `DelayProfile_Note()` in `steamcompmgr.cpp`
(one sample per new game frame shown), the row and its page in
`src/Overlay/PanelDiagnostics.cpp`. The page is a readout page (`ui::Entry::ReadoutPage()`): the
Inspector's CONFIGURE page draws the graph and the `.Live()` facts. Background:
[low-latency analysis](../planning/low-latency-analysis.md#profiler-what-exists-and-what-is-missing).

## The page

Short explanation, the graph and its caption, **Delay while playing** (total, its three parts,
Picture, New frames go out), then **What adds delay**, with three short notes on what is measured
and what is estimated. Every value is also a search keyword of the one row.

## Graph

One bar per new game frame for the last 240 (`kFrames`), newest on the right, so spikes that the
means hide are visible. A bar is that frame's waiting + drawing, **plus the latest desktop time**:
the desktop's feedback comes on its own and cannot be matched frame by frame (none for 3 s: left
out). The top of the graph is the highest bar, named in the caption. Frame generation's and blur's
estimates are not in it. It freezes with the other values and restarts with the first frame after
the menu closed; before any play there is a "play a moment" text instead.

## "While playing"

The open settings overlay or launcher forces compositing and ends tearing, so live values would
describe the menu. While either is in the picture, and for 0.5 s after, nothing is recorded: the
panel keeps the last values from play, including which features were on. A changed setting shows
after closing the menu, playing a moment and reopening.

Values are means over the last complete second. A value that stopped being sampled more than
3 s before the last recorded frame is dropped.

## Total and its parts

Three consecutive spans per new game frame, so they add up:

| Value | From, to | Kind |
|---|---|---|
| Waiting for refresh | the frame's fence signalled (`commit_t::present_time`), `paint_all()` begins | measured |
| Drawing | `paint_all()` begins, the backend's `Present()` returns (includes the GPU wait) | measured |
| Desktop showing it | the surface commit, the presentation feedback's presented time (`FeedbackCommit_t::ulCommitNs`) | measured, nested Wayland only |
| Total added (also the row's value) | the sum of the three | without the third: shown as `+ desktop` |

"Desktop showing it" reads **not measured** where no feedback comes (DRM, SDL, OpenVR, headless,
or a host without it); 0 would be a lie. The screen's own delay is never included. The desktop's
part is averaged over all new host commits, not frame by frame, and its few microseconds of
overlap with Drawing (commit to `Present()` return) are ignored.

**Picture** says whether the frame was passed through or redrawn, and for which features (all of them).
**New frames go out** says whether they were painted when they arrived or on the refresh tick
(mixed between 20 % and 80 %).

## What adds delay

| Line | Value | Kind |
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
host presented event one more; one float stored per frame for the graph; and GPU timestamps on at most ten composites a second
(`kGpuEvery`), read back a paint later without waiting. With frame generation on, its paint
split already timed every composite and now feeds this too (status-line statistics are kept
apart). Nothing is added when a frame is passed through, and no readback blocks the paint thread.
The effects timer was already always on while effects are.

## For other painters (2026-12-24)

`delayprofile::Explain( Snapshot )` returns the table above as data: one entry per line with its kind
(measured, part of, estimate, shared pass, not measured, off), so a diagram cannot add what must not be
added. The page's own values come from it. The game's frame times are a separate ring,
`src/FrameTimes.h`, filled in `commit_t::Signal()` with or without the HUD, also while the menu is
open. Both: [THEME-API.md](../ui/THEME-API.md).

## The latency monitor picture

`ui::PictureKind::Delay` (`src/Overlay/PicturesDelay.cpp`, 2026-12-24) shows the same numbers as
one picture, in the Compatibility area's Overview: total, bar, modules, history; `DelayLine` is its
one-line version. It draws what `Explain()` says and nothing else: solid is measured, hatched with
"~" is an estimate and stands beside the total, a module in the shared pass has no number.
A setting changed while the menu is open is not in the frozen values yet: the module is marked
"changed, play to measure" and the total says it is from before the change (`Profiler::Overlay()`
returns true on the first menu paint after play, when the settings are noted). `Why:` turning a
module off and still seeing its time reads as "it does nothing".
