# Delay profiler

One row, **Delay profiler**, in **OTHER > Compatibility** (`system.diagnostics`, id
`diagnostics.delay_profiler`), since 2026-12-22. Its value is the total added delay; selecting it
shows everything else in the Inspector. The user's request: *"a simple profiler in the diagnostics
group, where the user can easily check which features/layers add how much delay."* It began as 15
rows in two groups; then the user asked: *"make the profiler a single entry in the main gui pane,
with all of the values sitting inside of the inspector rail. If it makes sense, you can add a
graph."* No history, export or setting. Code: `src/DelayProfile.h` (smoothing, the
graph's ring and the breakdown, pure, `tests/test_delay_profile.cpp`), `src/DelaySavings.h` (one
frame's parts and savings, pure), `DelayProfile_Note()` in `steamcompmgr.cpp`
(one sample per new game frame shown), the row and its page in
`src/Overlay/PanelDiagnostics.cpp`. The page is a readout page (`ui::Entry::ReadoutPage()`): the
right column lists the `.Live()` facts; the graph is in the picture above them (`PictureKind::Delay`). Background:
[low-latency analysis](../planning/low-latency-analysis.md#profiler-what-exists-and-what-is-missing).

## The page

Short explanation, **Delay while playing** (total, its parts, then the
desktop apart, what the two low-latency switches save, Picture, New frames go out), then **What adds
delay**, with short notes on what is measured and what is estimated. Every value is also a search
keyword of the one row.

## Graph

One bar per new game frame for the last 240 (`kFrames`), newest on the right, so spikes that the
means hide are visible. A bar is that frame's waiting + drawing + head start. Not in it: the
desktop's time (not ours), a missed refresh (only known later, from the desktop's report), and frame
generation's and blur's estimates. The top of the graph is the highest bar, named in the caption
(`Profiler::Highest()`). It freezes with the other values and restarts with the first frame after the
menu closed; before any play there is a "play a moment" text instead.

## "While playing"

The open settings overlay or launcher forces compositing and ends tearing, so live values would
describe the menu. While either is in the picture, and for 0.5 s after, nothing is recorded: the
panel keeps the last values from play, including which features were on. A changed setting shows
after closing the menu, playing a moment and reopening. Two exceptions: frame generation's hold
("The live hold"), and the two low-latency switches, whose change is worked out at once ("Savings").

Values are means over the last complete second. A value that stopped being sampled more than
3 s before the last recorded frame is dropped.

## Total and its parts

Consecutive spans per new game frame, so they add up (`delayprofile::kCauses`, in this order):

| Value (`Id`) | From, to | Kind |
|---|---|---|
| Frames in line (`Line`) | the whole refreshes a frame that is released one per tick (V-Sync, or an FPS limit on the refresh grid) stood behind older ones | measured, split off the wait |
| Waiting for the screen (`Wait`) | the frame's fence signalled (`commit_t::present_time`; the mean of all frames finished since the last paint), `paint_all()` begins; plus refreshes the picture came too late for | measured |
| Drawing (`Draw`) | `paint_all()` begins, the backend's `Present()` returns (includes the GPU wait) | measured |
| Head start (`HeadStart`) | `Present()` returned, the refresh the tick aimed at: gamescope's own early wake-up, not used up by drawing. 0 for a picture painted on arrival, under VRR, or shown at once | measured against the timer's grid |
| **Total added** | their sum | |
| Then your desktop (`Host`), **`Kind::Outside`** | the later of commit and target refresh, the presentation feedback's presented time | measured, nested Wayland only, in **no** sum |

`Why` the desktop is not in the total (2026-12-25): "added by Gamescope-Ritz" is what would be gone
without it, and a game's own window goes through the same desktop. The head start is the opposite
case: it used to hide in the desktop's time, but it is our own timer waking early.

- **A missed refresh is ours.** `presented` more than half a refresh after the target: those whole
  refreshes count as waiting (`Snapshot::flMissed`) and feed the late share. Not tellable from
  a host that is always one refresh behind for everybody; then the total is too high by it, and
  the "late" text says so.
- "Your desktop" is what the host reports, not what it would take without us (it may scan out a
  game's own window and draw ours). So it stays a "~" number. **Not reported** where a desktop
  exists but no feedback comes (SDL, OpenVR, headless); on DRM there is none (`Off`).
- **How the host shows pictures** (`delaysave::ShownAs()`, 2026-12-25), from the kind flags of `presented`:
  VSYNC = on a refresh; no VSYNC but HW_CLOCK or HW_COMPLETION = at once (KWin and Hyprland set these two on a torn
  flip too); **no flag at all, or no feedback = unknown** (headless hosts, SDL). `Why:` a missing VSYNC flag alone
  took a headless host for one that shows at once, against "Waiting for the screen: until its next refresh".
  Unknown: the head start still counts (it is ours), no missed refresh is claimed, wake-up has no number, and both
  it and Waiting say "your desktop does not report when pictures show". Shown at once but painted on the tick: Waiting
  says "until the next refresh, then it shows at once". DRM is never unknown.
- **All finished frames count, not only the shown one** (`delaysave::ArrivalMean`, 2026-12-25). `Why:` a game
  much faster than the refresh shows its newest frame, which waited half a *game* frame; what the player
  did waited half a refresh. The shown value for such games is therefore higher than before.
- The screen's own delay is never included. The few microseconds between the host commit and
  `Present()` returning are ignored.
- The host part uses only commits that show a new game frame for the first time, not generated,
  repeated or cursor-only ones (`FeedbackCommit_t::bNewFrame`).

**Picture** says whether the frame was passed through or redrawn, and for which features (all of them).
**New frames go out** says whether they were painted when they arrived or on the refresh tick
(mixed between 20 % and 80 %).

## Savings

What Low-latency wake-up and Low-latency output save, 2026-12-25; the user: *"The savings of
"Low-latency wake-up" and "Low-latency output" should be measured and calculated into the delay of
gamescope."* Pure arithmetic in `src/DelaySavings.h` (`tests/test_delay_savings.cpp`), fed with
`FrameFacts` the main loop notes right before `paint_all()`.

**The total already contains them: now + saved = without**, in every state, also in the printed
tenths. "Now" is measured, a saving and "without" are worked out from the same frames, so they carry
"~". `Why` not switched back and forth to measure: half the time the player would get the worse
setting, and the output switch changes the tearing hint and fills queues.

| Per new game frame | Saving |
|---|---|
| Wake-up: painted on the refresh tick, shown on a refresh | upstream's lead minus the measured lead. `CalcNextWakeupTime()` works out both on every schedule and uses one (`VBlankScheduleTime::ulOtherLead`) |
| Output, painted on arrival although composited | the paint until the next armed wake-up (`NextArmedWake()`), "at least" |
| Output, commit finished when imported and taken in the same pass | on a tick a whole refresh; on arrival until the loop would have woken again, "at least", nothing if it never slept |
| Output, FPS limit paced in the game only because of it | words, no number: how many frames would queue is not known |
| Output, HUD drawn without holding the paint | nothing: not known |

- A frame counts for one row only: output takes the larger, wake-up needs a tick, arrival has none.
- **`Why` the lead difference and not a replay per frame:** one frame gains 0 or a whole refresh, the
  mean is the difference (unit test against replayed ticks), without the noise. It also holds for
  V-Sync games, which the tick releases.
- Wake-up counts for the share of pictures the host reports as shown on a refresh.
- **A switch that is off** gets the same formulas the other way round: "would save". Output needs a
  host known to tear for that; without the hint nothing proves it, so then: "unknown until switched on".
  An FPS limit's queue is measured there
  (Frames in line), "at least": the frames behind it also wait inside the game.
- After a slow draw the measured lead is the longer one for 60 draws. The mean keeps the sign; a
  negative result is shown as 0 with that reason.
- **More than 10 % of the pictures a refresh late (`kLateShare`): no wake-up number**, but "N % of
  pictures reach the screen a refresh late, try it off". `Why:` the longer lead might have caught them;
  the bench has such a host (deadline 1.5 ms before the refresh: 9.55 against 6.20 ms).
- Every 0 has a reason (`delaysave::Why`, `Text()`). Zeros are the common case: with VRR, or really
  tearing, wake-up saves nothing at all, and both at once practically never save.
- `Explain( snapshot, Switches )` with the switches as set now works the parts out for a click in the
  menu: a saving moves from or to head start (wake-up), waiting or in line (output), `bWorkedOut`
  is set, "without" stays the same. Any other change since play is not worked out.
- Side effect: upstream's average now runs while the switch is on too, so switching off starts from
  a settled lead instead of one from before.

Held against `scripts/latency-bench` on 2026-12-25 (profiler's saving / difference of the bench's display
part between runs with the switch on and off, ms):

| Host, game, picture | Wake-up | Output |
|---|---|---|
| waits for its refresh, 144 Hz, 200 fps, HUD | 2.55 / 2.50 | 0 / 0 |
| the same, 280 Hz | 2.07 / 1.98 | 0 / 0 |
| tears, 280 Hz, 200 fps, HUD | 0 / 0 | 1.8 / 1.9 |
| tears, 144 Hz, 500 fps, HUD | 0 / 0 | 3.5 / 4.0 |
| VRR, 280 Hz | 0 / 0 | 0 / 0 |
| waits, takes pictures 1.5 ms before the refresh, 280 Hz | text only (off is 2 ms **faster**) | 0 / 0 |
| waits, 144 Hz, FPS limit 72 | 0.6 / 0.5 to 1.4 | words while on; "at least 13.9" while off / 17 |

The FPS limit is the one place where the number is clearly too low: the frames in the game's own queue are
not seen here (motion to picture differed by about 30 ms), hence "at least". Frame generation's hold was the same with the menu
open and closed (16.6 to 16.9 ms at 30 fps).

## What adds delay

| Line | Value | Kind |
|---|---|---|
| Graphics card work | GPU time of the whole composite (plus frame generation's own submission) | measured, timestamps |
| Behind the game on the graphics card | the composite's submit until finished, minus that time | measured, part of Drawing |
| Shader effects | the effects pre-pass's timer (`vulkan_effects_gpu_us()`) | measured, part of the above |
| HUD and the rest (`DrawRest`) | Drawing without Shader effects and Motion search | measured, part of Drawing |
| FSR / NIS, HUD and crosshair, Zoom | "in the shared pass" or "off" | no number |
| Frame generation | the pacer's hold `D` (`PacingStatus::delayMs`) | estimate, on top of the total |
| Motion search | frame generation's own command buffer, per game frame | measured, part of Graphics card work |
| Motion blur | half the shutter window (`blurWindowMs / 2`) | estimate, on top of the total |

`Why` no per-feature numbers for the shared pass: a timestamp pair brackets one command buffer
whose dispatches overlap on the GPU, so it cannot be split honestly; and part of a feature's cost
is that it forces a redraw at all, which shows in Waiting and Drawing. Instead Drawing names what the
picture was redrawn for ("for new frames, 2 effects and more", `DrawnFor()`).

Frame generation's and blur's estimates are not in the total: they are content age (how old the
pictured moment is), not time between the stamps.

## The live hold

Frame generation's hold goes on while the menu is open, since the pacer does: `delayprofile::HoldNow()`
(`src/DelayLive.h`, arithmetic in `LiveHold`). Smoothed with a time constant of 0.7 s (`flMs`, for a
bar), the printed number at most four times a second (`flShown`). It is the hold with the menu open,
which can differ from play. If only the menu paused generation (Pause while cursor visible, Pause at
refresh rate): the value of play, state `LastPlay`. Off, or it did not generate during play: no number.

## Checking it

`gamescopectl ritz_status 1` logs `status: delay ...` every second: now with its parts, without, the
desktop, the lead, each switch's position, saving (wake-up signed) and reason, the late, VSYNC and
arrival shares, the hold now and in play. `scripts/latency-bench` reads it (`delay` in
`results.jsonl`) and has the modifiers `+nowake` and `+noout`.

## Cost

With the menu closed: per new game frame a few clock reads, the reason flags, about 30 plain stores and a
few subtractions for the savings, and a mutex; per host presented event one more; one float stored per frame
for the graph; per wake-up the second lead's formula; and GPU timestamps on at most ten composites a second
(`kGpuEvery`), read back a paint later without waiting. With frame generation on, its paint
split already timed every composite and now feeds this too (status-line statistics are kept
apart). Nothing is added when a frame is passed through, and no readback blocks the paint thread.
The effects timer was already always on while effects are. Nothing here allocates, and nothing a paint
decides reads it.

## For other painters

`delayprofile::Explain( Snapshot, Switches )` returns all of the above as data: one entry per line with
its kind (measured, part of, estimate, outside, shared pass, not measured, off), its words and the
setting it leads to, and the two savings, so a diagram cannot add what must not be added. The page's
own values come from it. The game's frame times are a separate ring, `src/FrameTimes.h`, filled in
`commit_t::Signal()` with or without the HUD, also while the menu is open. Both:
[THEME-API.md](../ui/THEME-API.md).

## How the menu shows it

`src/Overlay/PaneDelay.cpp` (`DelayView.h`) draws every place from one `Explain()` per frame, so the
numbers agree everywhere:

- **Display > General, "Added delay"** (`CardPicture::DelayShort`): total, bar, what comes on top
  (Frame generation live, Motion blur), the desktop in a line of its own, and a button to the page below.
- **Compatibility, "Delay profiler"** (`CardPicture::DelayProfiler`): the same with every cause as a row
  (what happens there, the setting that changes it), the two low-latency switches with what they save
  and why, and Details. Pointing at a cause dims the others.
- **The top bar** (`DelayHeader()`): the total and its measured parts. Estimates are not in it.
- **Under the two low-latency switches** (`DelaySavingLine()`): what the switch saves right now.
- **The picture** `PictureKind::Delay`: total, bar and the last 240 pictures of play.

Solid is measured, outlined is saved or worked out, and "~" stands before every number that is not
measured. Turning one of the two switches in the menu gives a worked-out number (`Breakdown::bWorkedOut`).
Any other setting the delay depends on cannot be worked out: the numbers get a "~" and the text says they
are from before the change. The settings of the last play are noted by `Pictures_PlayEnded()`
(`Profiler::Overlay()` returns true on the first menu paint after play). `Why:` turning something off and
still seeing its time reads as "it does nothing".
