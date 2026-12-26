# Delay profiler

The page **OTHER > Delay profiler** (`system.delay_profiler`, below Compatibility, since 2026-12-26; one
card in Compatibility before, 2026-12-22): everything Gamescope-Ritz adds between a finished picture of the
game and handing it on, live, by cause, and what each cause is made of. The user: *"a simple profiler ...
where the user can easily check which features/layers add how much delay"*, and later: *"a separate page for
the delay profiler that really shows what adds the delay and updates live as well"*.

| Code | What |
|---|---|
| `src/DelayStages.h` | the stages of drawing one picture, pure (`tests/test_delay_stages.cpp`) |
| `src/DelaySavings.h` | one picture's parts and savings, pure (`tests/test_delay_savings.cpp`) |
| `src/DelayProfile.h` | smoothing, the total, `Explain()`, `Steps()`, pure (`tests/test_delay_profile.cpp`) |
| `src/DelayMenu.h` | the delay behind the open menu, pure (`tests/test_delay_menu.cpp`) |
| `rendervulkan.cpp` "PAINT SPLIT", `record_play_passes()` | timestamps, and the passes as they are without the menu |
| `steamcompmgr.cpp` `DelayProfile_Note()` | one sample per new picture on the screen |
| `src/Overlay/PanelDelay.cpp`, `PaneDelay.cpp` (`DelayView.h`) | the page's registry entries, and everything drawn |

Background: [low-latency analysis](../planning/low-latency-analysis.md#profiler-what-exists-and-what-is-missing).

## Total and its parts

One sample per **new picture on the screen**: a new game frame, or one that Frame generation or Motion blur
made. Everything ours is in the one total (2026-12-26). `Why`, the user: *"it should be in the main bar as
well and also show in the top right. Because right now I have to add up values in my head ... without being
lied to essentially."* Until then Frame generation and Motion blur stood beside it as estimates.

Consecutive parts, so they add up (`delayprofile::kCauses`, in this order):

| Value (`Id`) | From, to | Kind |
|---|---|---|
| Frames in line (`Line`) | the whole refreshes a frame that is released one per tick (V-Sync, or an FPS limit on the refresh grid) stood behind older ones | measured, split off the wait |
| Frame generation (`FrameGen`) | how much older a picture's content is at `paint_all()` than the game's own newest frame would have been (**holding back**), plus its own graphics work (**making**, taken out of Drawing) | measured |
| Motion blur (`MotionBlur`) | half the window a picture mixes, `(t1 - t0) / 2` of the pair's spacing; without Frame generation also making it | measured spacing, worked out window |
| Waiting for the screen (`Wait`) | the frame's fence signalled (`commit_t::present_time`; the mean of all frames finished since the last paint), `paint_all()` begins; plus refreshes the picture came too late for; plus, for a picture painted on Frame generation's own timer, from its commit to the next refresh | measured |
| Drawing (`Draw`) | `paint_all()` begins, the backend's `Present()` returns (includes the GPU wait) | measured, [stage by stage](#stages) |
| Head start (`HeadStart`) | `Present()` returned, the refresh the tick aimed at: our own early wake-up, not used up by drawing. 0 for a picture painted on arrival, under VRR, or shown at once | measured against the timer's grid |
| **Total added** | their sum | |
| Then your desktop (`Host`), **`Kind::Outside`** | the later of commit and target refresh, the presentation feedback's presented time | measured, nested Wayland only, in **no** sum |
| This menu (`Snapshot::flMenu`) | what the open menu makes drawing longer by | measured, in **no** sum |

**The delay of a made picture** is the time from the moment it *shows* until it is shown. That moment lies
between the arrivals of the two game frames it is made of, at `t` of the way (`FrameGen_PrePaint()`,
`s_ulFGPaintContentNs`). So the total is the real way of the content, whatever is held back or waited for in
it, and nothing counts twice: a frame that is held back does not also wait for the screen, and making a
picture is inside the way too. The way is then split so that **each part is what removing it would save**:
Waiting is what the game's own frames waited (measured on the first paint after each arrived,
`Paint::flOwnWaitMs`), Frame generation is what is left of the way beyond that. In steady state the total is
the pacer's delay `D` (`PacingStatus::delayMs`, content to refresh); a unit test checks it for five pairs of
rates. The number is therefore smaller than `D` plus the other parts, which is what the menu showed before.

**Frame generation's own timer** (`Cause::Extra`, 2026-12-26). Where the output can go past the refresh its pictures
are not painted on the refresh tick, so they have no target and the desktop's report held their wait for the refresh.
That wait is ours like everyone else's (`delaysave::kNextRefresh`, `HostSplit::flRest`, `Snapshot::flRest`, in Waiting).
`Why:` the bench found it: without it, switching Frame generation on looked about half a refresh cheaper than it is.
Behind the menu it is the one of the last play, and half a refresh if Frame generation was not on then.

**Motion blur** adds half its window in every combination: alone (it plans at the game's rate and holds nothing
back), with Frame generation, and while the menu pauses either (`Menu::Project()`). Until then the menu dropped it when it
paused the blur, or when it paused Frame generation with changed settings, which is why it was missing from the page.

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

Values are means over the last complete second in play (`Smooth::Window`). A value that stopped being
sampled more than 3 s before the last recorded frame is dropped.

## Stages

What Drawing (and Frame generation, Motion blur, Waiting) is made of: `Steps( breakdown, snapshot, cause )`.

- `vulkan_composite()` writes a timestamp after every stage (`paint_mark()`), up to 32 a paint, in the
  slots of the paint split; they are read a paint or more later and never waited for.
  `Why that is honest:` `insertBarrier()` puts a full barrier before every dispatch, so the stages do
  not overlap, and a timestamp changes nothing about that.
- In the order they run: getting ready (CPU), waiting for the graphics card (it is busy with the game: the
  submit until finished, minus our own work), the own ReShade file, what single effects do before the shared
  pass (measuring the brightness, Bloom, V2's local contrast, the Sharpener's edges), **all effects in one
  go**, Zoom, upscaling, HUD, the final picture, a copy for a recording, handing it on (CPU).
- **What shares one pass is not split.** Saturation, Vibrancy, Color Boost, Shadow Control and the rest of
  the effects are one dispatch, so they are one line with all their names. One effect alone gets the line
  to itself. FSR's sharpening is in the final pass, and that line says so.
- **The HUD's share** is the one difference of two measurements: the final pass is drawn with and without
  its layer, one after the other, only while the menu is open. In play it is "Final picture with the HUD".
  HUD and crosshair are one layer and one line.
- The own ReShade file is timed on the CPU, from handing it over until it is finished, because the paint
  really stands still for it; Frame generation's buffer runs in the same wait and is taken out.
- Stages are sampled ten times a second, Drawing is measured for every picture: `FitTo()` makes the sampled
  ones add up to it, and the wait for the graphics card, the one that varies, gives.
- `RoundTo()`: also the printed tenths add up, stage to cause to total.

## While the menu is open

Every number is **what Gamescope-Ritz adds while you play, without this menu** (`DelayMenu.h`). The menu forces
a redraw, holds pictures to the refresh, draws itself, a blurred game and live pictures. Until 2026-12-26 the
values froze when it opened; the user: *"how much would it be without the GUI open would be the more
informative number"*, *"the added delay doesn't update live"*. So the menu's pictures are measured and worked
out for play:

- **The menu's work is taken out**: its CPU time before and inside the composite, and its passes. What is
  taken out is the line **This menu**. Its drawing on the general queue holds no picture up
  ([fps-display](fps-display.md#drawing-off-the-paints-path-2026-12-22)).
- **The passes it changes are measured as play has them.** `FrameInfo_t::pPlay` is the picture without the menu
  and with the HUD it hides. At most ten times a second `record_play_passes()` draws scaling and final pass for it
  into images of its own and times them. The images are freed when the menu closes; the pipelines are compiled
  in the background and until they are there nothing is shown.
- **If nothing would be drawn without the menu** (`DelayProfile_Drawn()`, the backends' own rule), only the
  CPU's way to the desktop is left as Drawing, and the text says "nothing is drawn over the game".
- **When a picture would go out**: with VRR or real tearing on arrival, so without waiting and head start.
  On the refresh the wake-up lead is the one `MeasuredLead()` would have for play's drawing time; the wait
  stays, since a frame arrives whenever it does.
- **Frame generation** runs behind the menu and is measured. If only the menu pauses it (Pause while cursor
  visible, Pause at refresh rate), its part, the wait and the blur are the ones of the last second of play, and
  the line says so (`bPausedByMenu`). If its settings were changed meanwhile, both are worked out from the new ones
  and the game's rate (`FrameGenAsPlayed()`: `SteadyHoldMs()`, half the blur's window), and the words say that
  (`bFgUnknown`). Leaving it out would show too little.
- What only play can tell stays from play: the desktop's reports (its own time, late pictures).
- **Two speeds.** The page reads `InMenu().Live()` five times a second, gliding. General, the top bar and the
  lines under the switches read `Steady()`: one mean every 2 s, unchanged below 0.08 ms. A change of a setting the
  delay depends on starts both anew (`Changed()`): the old samples go, the next five calm numbers come every 0.35 s,
  then every 2 s again. Until the first one the old number stands; then it glides to the new one. No sign tells
  about it (the user: *"just do a fast measurement after such a change instead of showing that symbol because it also
  shifts around stuff"*); after a second without a number the head line says so.
- **Beside the profiler's page the top bar shows the page's live number**, not the calm one: two totals side by side must
  not contradict each other. The line under the page's name has no number for the same reason.
- **Nothing beside the number moves** (the user: *"the different values shift it around"*): the room for a second digit
  before the point is kept, with digits of one width: in the top bar before the number (`Number()`), on the cards behind
  "ms" (`Head()`), because there the number has to begin where the heading does. Whether a value is worked out is said in
  words, in the head line and on the card at the pointer (`Now::Note()`), never with a sign before it.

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

**Ultra low latency** (`UltraSaves()`): the total without the effects, HUD, Frame generation and Motion blur,
with the head start `MeasuredLead()` gives for what is left; if then nothing is drawn, without the whole pass,
and without waiting where pictures go out at once. While it is on, its line keeps the value from before.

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

## The pacer's own hold

`delayprofile::HoldNow()` (`src/DelayLive.h`, arithmetic in `LiveHold`) is how far the pacer runs behind the
game, `D`, live. The Pacing picture uses it to find the pictures that were on the screen and for the width of its
box. **Every number that is printed** on the Frame generation page is `panetime::FrameGenAdds( bSmoothness )`
(`PaneTime.h`): the profiler's Frame generation part, and for the Pacing that is not chosen that part moved by the
difference of the two holds. So the page, General, the top bar and the profiler agree.

## Checking it

`gamescopectl ritz_status 1` logs `status: delay ...` every second: now with its parts, without, the
desktop, the lead, each switch's position, saving (wake-up signed) and reason, the late, VSYNC and
arrival shares, what is held back, the pacer's own hold, the menu's part and every stage. While the menu is
open a second line `status: delay behind the menu ...` has what the menu shows. `scripts/latency-bench` reads it (`delay` in
`results.jsonl`) and has the modifiers `+nowake` and `+noout`.

**Against the bench, 2026-12-26** (one run of 80 samples each; ms; bench = sent until shown, which starts a hair before our
total and, passed through, contains the host's latch; "adds" = over the row "nothing on", in brackets the bench corrected as
named below):

| Case | 60 on 144: bench / profiler | adds | 120 on 280: bench / profiler | adds |
|---|---|---|---|---|
| nothing on | 5.33 / 4.95 | | 3.66 / 3.29 | |
| Motion blur alone | 5.75 / 9.43 | 0.4 / 4.5 | 3.74 / 5.81 | 0.1 / 2.5 |
| Frame generation, Low latency | 10.83 / 15.03 | 5.5 (10.4) / 10.1 | 6.10 / 7.92 | 2.4 (4.8) / 4.6 |
| ... with Motion blur | 14.40 / 17.05 | 9.1 (13.9) / 12.1 | 9.54 / 9.31 | 5.9 (8.3) / 6.0 |
| Frame generation, Smoothness | 16.45 / 22.89 | 11.1 (16.0) / 17.9 | 10.16 / 12.91 | 6.5 (8.9) / 9.6 |

Without made pictures, a run before: FSR + HUD + three effects 4.97 / 4.99 and 3.52 / 3.29, the same with Ultra low latency
5.16 / 4.96 and 3.66 / 3.30, all of that with Frame generation and Ultra 5.35 / 4.97 and 3.50 / 3.31.

- **With made pictures the two are not the same measure.** The bench's marker flips as soon as a picture is half new, so it
  reads early (estimated 4.85 and 2.4 ms: the numbers in brackets).
- **Motion blur**: the bench sees the first trace of a new frame, the profiler counts the average age of the mix. The
  bench cannot confirm it.
- **The wait of Frame generation's own timer for the refresh** is counted only where the host says that it shows on the
  refresh. A private headless sway shows pictures at once: 3 to 4 ms less there than in the bench.
- **Ask for the status before the first sample** (`bench.py` does): after one slow picture at the start
  (probably the first reading) the wake-up lead is wide for a second. That looked like 1 to 2 ms the profiler did not see.
- **Menu open against closed** (60 on 144): nothing on 4.90 / 4.91 to 5.09, FSR + HUD + three effects 4.95 / 4.92 to 5.08,
  Low latency with Motion blur 14.08 / 14.35 to 14.49. Motion blur alone read 0.5 to 1.0 too much (9.47 / 9.95 to 10.49):
  its wait grew by how much earlier the menu's picture starts than play's. Fixed afterwards in `Menu::Project()`, tested, not
  yet run live.
- **Motion blur behind the menu** is counted at once after switching it on there, alone (+4.7) and with Frame generation
  (+1.6), and stays with a moving pointer. Not run live: a game that shows a cursor, with "Pause while cursor visible" on
  (the bench client has none, so nothing was paused); only `tests/test_delay_menu.cpp` covers that.
- **Ultra low latency** saves what Frame generation and Motion blur add. FSR, HUD and effects cost about half a ms of
  drawing on a fast card, which is done in time for the refresh anyway: 0.0 to 0.1 ms, and the switch says so.

Known gap: behind the menu, an HDR game on a host without colour management counts as passed through although it is
drawn (`DelayProfile_Drawn()` does not ask the backend for it).

## Cost

With the menu closed: per new picture a few clock reads, the reason flags, about 40 plain stores and a
few subtractions for the savings, and a mutex; per host presented event one more; per wake-up the second
lead's formula; and on at most ten composites a second (`kGpuEvery`) one timestamp per stage, read back a
paint later without waiting. With frame generation on, its paint split already timed every composite (status-line
statistics are kept apart). Nothing is added when a picture is passed through. The second draw for the HUD's
share, its images and pipelines exist only while the menu is open. Nothing a paint decides reads any of it.
Measured (2026-12-26, 120 fps, FSR, HUD, three effects) against the build before it: painting thread 2.1 against 2.2 % of a
core, longest drawing 0.78 to 0.81 against 0.74 to 0.76 ms. The seconds of more CPU time right after a first start are not
this: `cs_composite_blur.comp`, larger since the start animation blurs, is compiled in 33 variants (4.8 against 1.9 s of one
core, once per driver and build, then from the driver's cache).

## For other painters

`delayprofile::Explain( Snapshot, Switches )` returns all of the above as data: one entry per line with
its kind (added, off, outside, no data), its words and the setting it leads to, and the two savings; `Steps()` what a
cause is made of, `Summary()` the same in words ("Upscaling 0.6, Shaders 0.3, HUD 0.1"). A diagram cannot add what must
not be added. The game's frame times are a separate ring, `src/FrameTimes.h`, filled in
`commit_t::Signal()` with or without the HUD, also while the menu is open. Both:
[THEME-API.md](../ui/THEME-API.md).

## How the menu shows it

`src/Overlay/PaneDelay.cpp` (`DelayView.h`) draws every place from one `Explain()` per frame, so the
numbers agree everywhere:

- **Display > General, "Added delay"** (`CardPicture::DelayShort`): total, bar, a line with what Drawing is made of,
  the desktop in a line of its own, and "Breakdown" to the page. A click on a part of the bar opens the page with
  that cause open.
- **The page**: *Added delay* (`DelayProfiler`) with the total, the bar and the causes in the order in time, each
  bar right below its part of the large one and each with the way to its page. **A cause with more than one stage opens in place** (Drawing is open from
  the start): a waterfall, one bar per stage on one time scale that ends with the cause, each with its ms, one
  plain line and the way to its setting; a second click closes it. `Why no single link on the heading any more:`
  the user wants *"the individual stages and how much each takes instead of just the full thing and linking me to
  the option that introduces the most delay at the moment"*. *The last seconds* (`DelayHistory`): 20 s, the
  causes on top of each other, from before the menu was opened too (`Menu::Played()`: one point every 0.1 s in play, no
  graphics work). *What low latency saves* (`DelaySavings`): the three switches. *Not in the number*
  (`DelayOutside`): the desktop and this menu.
- **The top bar** (`DelayHeader()`): the total and its parts.
- **Under the three low-latency switches** (`DelaySavingLine()`): what the switch saves right now.
- No picture of its own: the right column shows the game, as the approved design does (2026-12-25). What a picture is
  drawn again for in words is the row **Picture** in Compatibility > Current state.
- **Sub-pixel movement** (2026-12-26, the user's wish): bars, waterfall and graph keep fractional positions and have
  soft edges (`Pen::Soft()`, `kit::Box()` with `flFree` 1); the graph is drawn 0.25 s behind the newest
  sample and moves with the time, not with the samples.

**The parts of a bar are shares of one fixed length** (`pictures::LayBar()`, 2026-12-26): the share of every cause glides by itself, and
at every moment their sum is made the whole bar. The user, of Frame generation being switched on: *"it quickly expands over
the designated length, and then it gets shorter again. It shouldn't do that, it should just redistribute"*. A new part grows
from nothing and fades in, one that goes shrinks and fades; `tests/test_pictures.cpp` checks every moment of every change.

Solid is measured, outlined is saved, and "~" stands before what a switch saves, which is always worked out. Turning one of the two switches in the menu gives a worked-out number (`Breakdown::bWorkedOut`).
The settings of the last play are noted by `Pictures_PlayEnded()` (`Profiler::Overlay()` returns true on the first
menu paint after play). A cause around half a tenth does not come and go (shown from 0.1, gone below 0.03 ms), and a
stage that is on keeps its line at 0.0: a list must not jump while it is read.
