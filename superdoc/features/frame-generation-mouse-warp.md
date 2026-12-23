# Mouse warp

*2026-12-22. Experimental, off by default, Motion versions V4.0 and V4.0 Hybrid only. Part of
[Frame generation](frame-generation.md). The library calls it "mouse turn". What was and was not
run is under [Tests](#tests). Dynamic added 2026-12-23; the handling of HUD and weapon replaced the same day (library `4d906cb`); since library `44eed4c` thin HUD text is
found at coarse flow too and the calibration survives frame generation off and on; since `af3a318` ground beside a held
weapon turns with the scenery.*

## What it does

The library makes V4.0's normal in-between picture, then turns the whole finished picture, as one
camera rotation, by what the mouse has done since. No picture is drawn ahead of the newest real
frame. The scenery turns at one speed everywhere; what stands on the screen (HUD, the player's own
weapon or figure) stays. See [What stands](#what-stands).

`Why this way` (the reasons the first attempt was replaced; the library's measurements):

- it extended the motion field per pixel past the newest frame, which tore the middle of the screen;
- unchanged real frames between warped ones stepped the view back;
- the mouse-to-camera factor, taken from an affine fit, was wrong by -32 % to +56 %;
- extrapolating a field multiplies its errors.

One rotation of a finished picture has none of these: it cannot tear, it applies to every shown
picture alike, and the factor comes from a camera fit of its own.

## What stands

The library learns, per cell of the screen (about 8 px at 1440x1080), what stays in place while the
mouse turns the camera. For that the host passes each pair's own turn to the estimate. Only a part
learned to stand is kept in place; scenery is stretched only right beside such a part, on the side
where it comes out from under it. Standing is also checked on the two real frames pixel by pixel,
because a coarse flow (flow scale 4) gives thin or see-through HUD text the motion of what is behind
it.

The same coarse flow also gives the scenery right beside a standing part that part's motion (none), so a
strip around it would stand too. Where the two real frames show that such a cell's pixels moved with the
turn, it goes along, whatever the flow says (library `af3a318`). `Why:` in CS2 a strip of ground around
the hands and knife stood still with the weapon and was cut off hard. The library's rules:
`subprojects/FrameGen/gpu/V4.md` section 11.

`Why:` the user, from playing CS2: *"Top and bottom parts of the screen shift in a different speed,
than the middle (major eye sore). This is because of static elements, like a radar, guns on the
screen or HUD in general."* The earlier method blended the turn down softly around standing things,
so whole bands of scenery near them turned slower.

## Settings

| key (`framegen.`) | row | values |
|---|---|---|
| `mouse_warp` | Mouse warp | Off (default) / On. Greyed unless V4.0 / V4.0 Hybrid is in force |
| `mouse_dynamic` | Dynamic Catch-up | `off` (default) / `catch_up` / `whole`: Off, Catch-up only, Whole effect |
| `mouse_catch_up` | Catch-up | 0..100 %, default **100**. Shown only while Dynamic Catch-up is Off |
| `mouse_fov` | Field of view | 30..150, default 90; horizontal at 4:3, the Source convention |

The rows (Mouse warp, Dynamic Catch-up, Catch-up, Field of view, Mouse warp status) are a group of their own,
**Mouse warp (EXPERIMENTAL)**, in column 1 after "Motion search" and directly above "Debug". All are
shown, except Catch-up while Dynamic Catch-up is not Off (`ShownWhen`), because its value then does not
count. All but the switch are greyed with "Mouse warp is off" while
the switch is off (the status then reads `Off`); while frame generation is off or the Motion version
does not fit, the reason is the Motion version one instead (`Entry::AlsoDisabledUnless()`).
`Why:` the user: *"it's just sitting in the middle of nowhere and then it shows more options when
it's enabled and that's kind of hard to understand as a new user."*

The four settings are saved, inherited, exported with the Frame generation group and are not Expert
values.

`Why Catch-up defaults to 100 %:` when the game already runs fast, frame generation adds only a few
ms, so at 0 % switching Mouse warp on would change nothing you can feel. 100 % means the view
follows the hand directly; lower values are for people who mind that moving enemies then sit
slightly behind the crosshair. 0 % only removes the delay frame generation adds.

`Why 30..150:` the library takes `mouseFocal` in [0.1, 10]; `mouseFocal = 0.5 / (0.75 tan(fov/2))`
(90 gives 2/3) is 2.49 at 30 and 0.18 at 150, while 170 would already fall below 0.1.

### Dynamic Catch-up

Fades part of Mouse warp out as the game gets slower:
`fade = clamp((fps - 60) / 35, 0, 1)`, so all of it from 95 FPS, nothing at 60 and below, linear in
between. `fps` is the **game's** real frame rate, never the output rate. A fade under 2 % counts as
0, so a game capped at 60 reads as paused while its measured rate wobbles around 60.

| value | `Inputs::mouseAmount` (the whole turn) | `Inputs::mouseCatchUp` |
|---|---|---|
| `off` | 1 | the slider |
| `catch_up` | 1 | fade |
| `whole` | fade | 1 |

The slider counts only with `off`. In the other two Catch-up is 100 % before fading; the stored value
is kept for when it is `off` again. `catch_up` never removes the turn that only makes up for frame
generation's own delay. The capture header's `catch_up=` then says 100, the maximum in force.

`Why the slider is replaced and hidden:` it used to be the maximum in every mode. The user: *"With
"Dynamic" on anything else than Off, does it even use the slider above anymore? If not, rename it to
"Dynamic Catch-up". If its set to off, show the slider below"*. A slider that silently was a maximum
was easy to miss, and at 0 % `catch_up` did nothing.

`Why the two fades both exist:` the user asked for a Dynamic mode that stays at 100 % from 95 FPS
and reaches 0 % at 60, and, offered a fade of Catch-up alone or of the whole effect: *"Can we expose
both as settings? So i can play around with them and test it"*. Which one stays is open.

**The rate** (`GameRate` in `src/FrameGen/MouseWarp.h`), fed by every real frame's arrival: an
exponential mean of the frame intervals with a 0.5 s time constant, weighted per frame, each interval
first clamped to half .. twice the mean.

- One 50 ms hitch at 120 FPS reads 118 FPS, so the fade stays full.
- Simulated noise: about 0.9 FPS (standard deviation) at 80 FPS with 10 % frame-time jitter, 2.2 FPS
  with 25 %. The value handed to the pacer moves with every game frame by about 0.005 (fade), which
  at a 50 ms lag shifts the turn's content time by about 0.2 ms; no quantising is needed. The pacer
  never lets that time run backwards, so a step larger than one paint would hold it for a paint.
- Intervals over 500 ms (a pause, a loading screen) are not counted. Another window starts over.
- Before two frames have arrived there is no rate and the fade is 1 (as with Dynamic Catch-up off).

`Why not the pacer's` `Report::gameFps` (the status line's "game 79.9 fps"): it is the median of 8
intervals published every 250 ms, about 3 to 4 times noisier (same simulation).

A change of mode applies at once. The library fades a change of the amount (150 ms in, 100 ms out);
a change of Catch-up is not ramped.

**UI protection is Crosshair V2 while Mouse warp is in force**, whatever the row says, else the
crosshair would turn with the picture. The stored value is not changed and is back when Mouse warp
is off; the box size applies (and its row is usable). A stored Whole screen V2 keeps its
whole-frame box (it is Crosshair V2's method on the whole picture and works with the turn).

**The crosshair box must cover the whole crosshair.** Only pixels inside the box are protected, so
what sticks out turns with the picture and shows as faint displaced copies of the crosshair's tips.
The row's help says so, and selecting **Crosshair box size** shows the box. The default 2.5 % is
18 px at 720p: a crosshair longer than that needs a larger box.

## Host side

- **Events** (`src/FrameGen/MouseEvents.h`): `wlserver_mousemotion()` pushes exactly the counts the
  game is sent (after `--mouse-sensitivity`, True Sens, Zoom and the whole-count carry; nothing while
  the overlay takes the mouse), stamped with `get_time_in_nanos()` **at receipt**, the pacer's clock.
  `FrameGen_PrePaint()` drains them once per paint into `Pacer::Inputs::mouse`.
- **Captured** (`Inputs::pointerCaptured`): the game hides its cursor (no cursor image, or a pointer
  lock of its own) and the overlay (shell or launcher) is closed. The host's pointer lock is NOT
  asked: with that condition the first attempt almost always read "waiting for mouse capture".
- **Pair turn:** `Decision::pairTurnX/Y` go through `FrameRequest` to `recordEstimate()` of the same
  pair; without it the library learns nothing and nothing turns. It travels in the request with
  `prevId` / `currId`, and the pacer computes it anew at every paint from that pair's arrivals, so a
  repeated paint cannot hand over another pair's value. (0, 0) = unknown (no pair, turn not in
  play, nothing calibrated yet, or Dynamic **Whole effect** at 60 FPS or less, so nothing is
  learned meanwhile).
- **Turn:** `Decision::turnX/Y` go through `FrameRequest` to `recordSynthBlur()`. The output cache
  treats another turn as another picture. The 24-synths-per-pair cap is lifted while turning: a
  late game frame goes on being turned, and an old output would be an old view.
- **Calibration:** after `recordEstimate` the host notes `lastEstimateSerial()` with the pair's frame
  ids; once that command buffer has finished (the device's completed sequence number) it reads the
  camera fits (`readCameraFit(fit, after)`), queues them (8, oldest dropped) and the pacer's thread
  passes each, once and in order, to `Pacer::OnCameraFit()`. A serial that goes backwards, a
  restarted renderer, a size or format change or a gap drops whatever is still in the hand-over. The
  pacer learns the pixels per count and the game's lag from these, and takes a factor into use only
  once the lag is settled (the very first time this can take up to about 1 s longer).
- **Kept:** what the pacer has learned survives frame generation (and motion blur and the lag spike
  buffer) being switched off and on: `Pacer::Reset()` keeps it while the game's window, size and
  format stay the same, and another one forgets it. The turn then fades in from 0. Fits still queued
  from before name frames the pacer no longer knows, so they are ignored, and no mouse motion is
  stored in between. Nothing is saved across a restart. A sensitivity changed meanwhile is noticed
  like one changed during play.
- **Refusal:** if the library refuses the settings with the turn, the same request is retried without
  it first, so V4.0 keeps running (logged once per change).
- **Off:** the library settings, pacer inputs, requests, commands and UI mode are those of before;
  the mouse path costs one relaxed atomic load.

## Status

The "Mouse warp status" line, the Stats overlay and the status log line: `learning, move the mouse`,
`active` (the pacer's strength, 0..1, is above 0: pictures are being turned now),
`paused: a menu or the overlay is open` (with `(learned)` once a factor is learned, since the panel
is only read with the overlay open), `ready, no generated pictures right now` (learned, but nothing
is being generated), `paused: not generating frames`, `paused: the picture does not follow the
mouse` (learned, but not turning), `Not active: ...`.

"Learned" is `gain != 0`. The pacer's numbers, as shown in the Stats overlay and log: `in use`
(`mouseReady`: false while spectating or when the picture follows clearly less than expected; the
learned factor stays), strength (0 up to Dynamic's amount), gain (px per count; 0 before calibration, then **negative**: mouse
right moves the content left), lag (before anything is learned one frame interval of the
game, 10 ms while that is not known), match (of what is being
learned; falls to 0 when that restarts), turn (px) and fits. The log's state word changes the line at
once, the numbers every 5 s.

While Dynamic Catch-up is not Off the state words are followed by its fade, `, dynamic catch-up 57 %` or
`, dynamic 57 %` (status line, Stats overlay, log; the log writes a new line for changed words, not
for a changed percentage). With Whole effect at 60 FPS or less the strength is 0 by design and the
state reads `paused: the game runs at 60 FPS or less (Dynamic Catch-up)`, without a percentage; before
anything is learned it still reads `learning, move the mouse`, because learning goes on.

When no new game frame arrives for 500 ms (a loading screen, a freeze) the turn fades out, the pacer
stops asking for ticks and the loop goes idle until the next frame.

For testing: Debug view **Held areas** marks in red what stays still instead of turning (all of the
picture until that is learned);
[`ritz_mouse_log`](mouse-motion-log.md) records the raw mouse and frame times;
`ritz_fg_capture` records the settings and each turn
([capture](frame-generation-capture.md)).

## Limits (from the library's spec)

- Dynamic follows the average rate: after a sudden drop or rise it takes about half a second.

- While the game is as fast as the display nothing is generated, so nothing is turned.
- After a start or a size change nothing turns until about 0.1 to 0.18 picture widths of turning have
  been seen.
- A new HUD part or a newly held weapon turns along until it is learned, after about 0.12 widths of
  turning; a new weapon wobbles for about a second of play.
- Nothing is learned from a pair while the picture does not move as the mouse says (next to a wall,
  or something else moving the camera).
- The sides stretch in quick turns.
- Beside a standing part, on the side where scenery comes out from under it, the scenery is stretched
  (over up to three turn lengths).
- A part the camera keeps in place for long (something the player circles) stands for a moment
  afterwards.
- Long bars lying along the turn are learned only once the turn has some part across them.
- Very quick flicks are only partly caught up (at most about 38 px at the centre at 1280x960).
- Enemies are as old as today while the view is new: they sit a little behind the crosshair when
  tracking.
- A sight or mark close to the centre (within 0.06 widths) that touches nothing farther out turns
  with the picture, and so may thin lines such as a sniper scope's outside the crosshair box; a larger
  Crosshair box size keeps them in place (the library's box goes up to 512 x 512 px; the row's own
  maximum is a share of the game's height).
- A crosshair larger than the crosshair box leaves faint copies of its tips beside it.
- A see-through crosshair is not found by Crosshair V2 and turns with the picture.

## Played in a real game

The user has played CS2 with it (2026-12-22, library `03552d5`). Two findings, both addressed in the
library since:

- **The top and bottom of the screen turned slower than the middle** around the HUD and the gun.
  Library `4d906cb` turns the scenery at one speed, `44eed4c` also finds thin HUD text (see
  [What stands](#what-stands)). **Not yet run
  on a GPU or in a game.**
- **A strip of ground around the hands and knife stood still** and was cut off hard. Library `af3a318`
  turns it where the two real frames show it moved. **Not yet run on a GPU or in a game**; the library
  tried it only as a prototype on an old third-person recording, where it also took see-through HUD
  letters for scenery in some cells.
- **It paused while walking close to a wall.** Library `8e68498` learns and judges from changes of
  speed for this; so far only simulated, not confirmed in the game.

## Tests

`tests/test_mouse_warp.cpp` (`[mouse_warp]`): event store, in-force rule, off leaves the library key
alone, packed word, fov to focal, captured, forced UI, retry order, camera-fit hand-over, status
texts, and Dynamic (curve, game rate, the three modes, texts). Dynamic has not been run in a live
session. The library's own check recorded its passes under the Vulkan validation layer without
submitting them.

**GPU smoke test (2026-12-22, AMD RADV, 1280x720, hidden nested run).** Made with the earlier
handling of HUD and weapon: what it says about held areas, rims and stretching no longer applies, and
libraries `44eed4c` and `af3a318` have not run on a GPU. A private headless
Wayland compositor hosted this build with a throwaway test game (hidden locked cursor, textured
sphere turned by relative motion, static HUD and crosshair, 30 fps; target 120 fps, V4.0,
Crosshair V2), fed by `gamescopectl wlserver_debug_mouse_motion`. (`--backend headless` cannot
test this: it never composites.)

First run (library `597966c`, default 2.5 % crosshair box):

- GPU time, median: "turn" 0.033 ms, "hold" 0.051 ms.
- **Faint marks** of the crosshair's arm ends beside it, about one turn away. Cause: the box was
  18 px and the test crosshair 26 px, so its tips were not protected and turned with the picture.
- The left and right sides were marked as held in Debug view Held areas, bending the picture there
  in fast turns (fixed in the library, `03552d5`).
- Validation layer with synchronisation validation requested: no hazard reported and no message
  type that the same run with Mouse warp off lacks. Both runs, and a run with frame generation
  off, do report errors (layouts, a null image view, a YCbCr sampler index, `rgba8` shaders on
  `BGRA` views).
- A frozen game with Mouse warp on: paints fall to 0/s, and resume with the game.

Repeat (library `03552d5`, 4 % box = 29 px, `ritz_mouse_log` running in the same run):

- Status went "learning, move the mouse" to "active" (strength 1.00, match 1.00, about 120 fps
  presented); 40 frames captured, none dropped; alive at the end, no device error.
- Crosshair at its place in all 40 captured frames, no copy of any part of it.
- Held areas: red only on the health bar, the minimap and a soft rim of about 130 px around them.
  The left side above that rim and the right side below the minimap's rim are clear.
- The sides still stretch in quick turns, and the picture kinks where a rim meets it.

Not repeated with `03552d5`: the validation layer, the frozen game, GPU times, and the runs with
Mouse warp or frame generation off.

Not tried in these runs: a real mouse, other resolutions, HDR/10-bit/fp16,
V4.0 Hybrid, motion blur, spectating, the DRM backend.
