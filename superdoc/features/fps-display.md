# FPS display (the HUD)

One integer, drawn well, over the game; since 2026-12-24 optionally a strip or a panel with more
values ([hud-styles.md](hud-styles.md)). This page is about the number. `src/Overlay/FpsDisplay.cpp` /
`FpsDisplay.h`; config lives in `config::FpsDisplaySettings`
(`src/Config/ConfigSchema.h`); settings area `system.hud`
(`FpsDisplay_RegisterArea()`).

This is the **HUD** (see `superdoc/meta/TERMINOLOGY.md`) — distinct from the
**Shell**/**Click-UI** settings surface that hosts its settings tab, and from
the unrelated **Launcher**. It has its own visibility flag and its own
render pipeline (own ImGui context, two offscreen textures, timeline semaphore),
entirely independent of the settings panel, so it keeps drawing over the
game while the panel is closed. Behind the open Shell the whole layer, crosshair included, is not
drawn (2026-12-25, [peek.md](peek.md)): the menu's pictures show it already.

**The layer's texture is redrawn only when it changed** (2026-11-04). `FpsDisplay_AddLayer()`
hashes the draw data and skips the draw when it matches
what the newest picture holds. `Why:` a HUD that did not change needs no work on the card; when the draws
still went to the game's queue, one per paint put every paint behind the game's frame. See
[frame-generation](frame-generation-pacing.md#paints-behind-the-games-gpu-burst-2026-11-04).

## Drawing off the paint's path (2026-12-22)

The HUD (readout, crosshair, frame generation stats, True Sens hint: one layer), the messages and the
menu are each drawn in a submission of their own ([overlay-drawing](overlay-drawing.md)). **While the
game delivers frames, no paint waits for one**, whatever
[Low-latency output](display-general.md#low-latency-output-displaylow_latency_output) says.
`src/Overlay/OverlaySurface.{h,cpp}` is the one implementation (until 2026-12-26 three copies): two
textures, at most one draw in flight, the composite samples the newest **completed** one.
`src/Overlay/OverlayRotation.h` is the pure part: which texture to draw into, `OverlayStep()` (what a paint
does) and `MenuPace`; `tests/test_overlay_rotation.cpp` runs them against a card that is slow, and fails if
one of the three files gets a wait or a look at the Low-latency switch of its own.
Until later on 2026-12-26 the draws stood on the graphics queue, behind the game's work. That is over
([why](overlay-drawing.md#why-not-the-graphics-queue)): what follows removed the waits in here, but
the finished pictures still reached the screen late.

`Why:` the user, 2026-12-26: *"My FPS drop, when i open the GUI"*, *"Disabling the ingame HUD (FPS display)
removes the lag spikes"*, *"Enabling Low-latency Output doesnt fix it"*. Three waits, all as long as the
game's job on the card (5-20 ms on a full one):

- **One timeline for two queues.** Every submission signalled the next point of the device's one timeline,
  the overlays' draws too. In the kernel a point counts as reached only when all points
  submitted before it are (`dma_fence_chain_signaled()`), so the CPU's wait for a composite also waited for
  an overlay's draw submitted before it. The two textures of 2026-12-22 therefore saved nothing, switch on or off.
  Overlay draws now have no number (`CVulkanDevice::submitBeside()`), only semaphores of their own.
- **Low-latency output off** made every paint wait for the newest picture. Gone: the switch is there to
  show game frames sooner, not to bring spikes back.
- **The menu and the messages** had one texture: the paint waited on the CPU for the last draw and the
  composite for the new one, at every paint. It was kept because "a paint of extra lag costs more than the
  wait", which is wrong on a full card.

The rest:

- A changed picture appears when its draw has finished: normally the next paint. **Until the first one is finished there is none**: the layer is missing for that long after
  switching it on or a resize. If the set of elements changes, the old picture stays for as long.
- **Measured** (2026-12-26, a Vulkan game at 57 fps and 90 % GPU load, 9x Frame generation, 280 Hz, old build
  against new, one after the other): paints more than 8 ms apart, HUD on: 0.5 to 1.2 a second (longest 16 ms) → 0;
  menu open: 58 a second, 117 paints a second → 0 to 0.2, 293. The game must be Vulkan with real passes: beside a GL
  load every paint waits and both builds look alike.
- **While the game delivers no frame** (no commit for 100 ms) a paint waits for what it has just drawn, so a
  changed setting over a still game is current. `Why:` the pixel regression caught a screenshot with
  the outline that had just been switched off. The wait ends after 4 ms (twice at most: the draw before, the new
  one); then the last picture stays and a paint is asked for when the draw is done. `Why:` a long hitch of the
  game looks the same, and an endless wait made it longer. Only a paint that a screenshot is taken of waits
  until the end. The [repaint timer thread](#the-repaint-timer-thread-2026-12-15-109) asks for paints there.
- **A paint that an overlay asks for always comes** (`OverlaySurface::AskAt()`, `PaintAskedFor()`), unless one
  began after the asking. While Frame generation makes at least 100 pictures a second it only comes when none
  has for 20 ms: one between them would disturb their pacing. Until later on 2026-12-26 it was dropped then. `Why`
  that was wrong: "makes 100 a second" is what the last paint said, true for up to a second after it, so when
  the game stopped a message froze half-way and a click waited.
- **The HUD is looked at at most every 6 ms** while the game runs (its ImGui frame and the hash), not at
  every one of 300 paints; only a changed one is drawn.
- **The composite waits for a picture's semaphore once**, the first time it samples it, when it is already
  complete: that makes the pixels visible to it.
- **New glyphs**, and a whole new atlas, are copied in the overlay's own draw
  (`OverlaySurface::UploadTextures()`), nothing waits. The atlas starts with room (menu 1024x1024, the others 512x512,
  made at launch) so that it is seldom full: the menu's tests fill 0.2 of 1.05 million texels at 1080p.
- A resize waits for the draw in flight. A **ReShade file** of the user still waits for the general queue at
  every paint: its result is the picture.
- **VRAM:** one more output-sized texture per overlay while it is used: about 8 MB at 1080p, 15 MB
  at 1440p, 33 MB at 4K; double for the HUD with Inverted colour and the crosshair together (16-bit).
  `Why not a smaller region:` the one layer spans a corner readout and the centre crosshair.
- `status:` line: `overlay draws N/s late M`, the HUD pictures drawn and the paints that showed an
  older one than wanted (the paints that would have waited before).

**The menu's pace.** While the game runs the menu is looked at once per refresh, from 240 Hz on every second one
(`MenuPace`, 120 to 240 a second), not for every generated picture, and drawn only if something on it changed
([overlay-drawing](overlay-drawing.md#costs)). The work comes **after** the paint has handed its
picture over (`SettingsOverlay_AfterPaint()`) and is seen in the next one. Only while the card finishes the menu within
0.5 ms does it draw before, and is in the same picture. `Why:` at 60 Hz the pointer would otherwise be a
refresh later on a card with room. Input asks for a paint when the next menu picture is due, not per event (a mouse
sends up to 1000 a second). The opening fade begins with the first finished picture.
The blur behind the menu is part of every composite, as it has to follow the game; it is on the compute queue.

## History: two phases, both 2026-09-03

**Phase 1** stripped what used to be a small performance profiler (CPU/GPU
load, a frametime graph, a percentile row, Now Playing — see
`superdoc/meta/TERMINOLOGY.md`'s "profiler" entry) down to a single FPS
integer, positioned by a 9-point anchor plus pixel margins, at a
user-chosen font size. Those three settings (Placement, Font size) are
unchanged since Phase 1.

**Phase 2** (this page) added everything else, following the user's own
spec verbatim: hide-above-X, update modes (three then, two since 2026-09-05),
a plain backdrop (removed again 2026-09-09 — see [Backdrop: removed](fps-display-readout.md#backdrop-removed-2026-09-09)),
a two-way text-colour choice with lag-spike reactions, and a black outline
sized in pixels (a drop shadow until 2026-09-03, when the outline
replaced it).
The user's own framing: *"it is nice, instead of feature bloat"* — one
number, drawn well, not a second profiler.

## The settings, top to bottom

`system.hud` (`FpsDisplay_RegisterArea()`), cards since 2026-12-25 (the approved menu design); the main
switch **Show HUD** (`enabled`) stands beside the page's name and greys every row while off
(`Area::MainGreysRows()`):

| Column | Card | Rows |
| --- | --- | --- |
| 0 | Style | Style (`style`: Number / Strip / Panel) as three tiles |
| 0 | Placement | Placement (`anchor`, a picture of the screen), **Margin** (`hud.margin`, key `margin`, 0-128 px step 4): one distance to both edges, inactive in the middle of the screen |
| 0 | Visibility | Hide above X (`hide_above_enabled`) with its Threshold (`hud.hide_above_fps`, 30-300 fps step 5) as part and on the row, Lag spike detection (`lag_detection_enabled`, default on) |
| 1 | Modules | FPS shown (`fps_shown`: Game / Frame gen / Game + FG; parts: Leading zeros, Update mode) and the eleven modules in a grid, see [hud-styles.md](hud-styles.md#modules) |
| 1 | Appearance | Font (`font`, see [hud-pixel-font.md](hud-pixel-font.md)) with the size of the chosen font on its row (`font_size` 10-96 px, or the 1-4x of the pixel fonts), Text colour (`color_mode`; part: Text opacity), Number colour (`color_fps`, Fixed only), Outline size (0-4 px, 0 = off), Background (Strip and Panel) |

**Margin** (2026-12-25): one key, `fps_display.margin`. Missing: `margin_x`, or `margin_y` at Top and Bottom
(`config::FpsMargin()`). Setting it writes the two old keys too, so a build that knows only those places the
HUD about the same. `Why one:` the user's wish.

**Custom colour**: while Number colour follows the accent the user's own colour is kept in
`color_fps_own` and comes back with the switch.

**Leading zeros** (`hud.leading_zeros`, 2026-12-01; a part of FPS shown): when On, every
number is printed with `fpsmath::FormatFps` as `%03d`: 7 is `007`, 60 is `060`, 1000 stays `1000`; in a
"game > output" line each number is padded on its own (`060>120`). It changes the text only, so it
works the same in all three fonts. The box was already sized from a zero-padded reference of at
least three cells per number, so with up to three digits the drawn text is exactly as wide as the
box and the anchor-side offset comes out 0: the text sits where a three-digit number sits with the
switch Off. (Mixed `>`/`-` widths in Current can still leave a small offset, as before.) Off is
byte-for-byte the old text.
`Why:` the user asked on 2026-12-01 for a switch that keeps the number always three characters
wide; off by default at the user's request.

### Number colour and Text opacity (2026-09-07)

Both fields existed in the schema and were already read by the renderer
(`color_fps` since issue #29, `text_opacity` since Phase 2) but had no row
of their own — a static cross-check
caught this. They now sit right below "Text colour", in the shape their
siblings use:

- **Number colour** (`hud.color_fps`) is a `Composite(Color)` row with the
  same custom/accent-follow idiom as `PanelCursor.cpp`'s
  `cursor.outline_color`: the band shows and edits the UI's own accent
  colour whenever `color_fps` is unset, and a `custom` `.Param()` switch
  toggles between `std::nullopt` (follow the accent) and a captured literal
  — sharing the row's own `Key()` so a stored `null` reads as "the switch's
  own write", not a stale copy contradicting the band. `PackColorRgb()`
  (`FpsDisplay.cpp`) packs the accent's `ImU32` down to the same `0xRRGGBB`
  shape `UnpackColorRgb()` already read. Fixed 2026-12-24: it used to only mask
  the alpha off, and `ImU32` is R in the low byte, so the row showed `#F6DB78`
  (yellow) for a number drawn in `#78DBF6` (cyan), and switching Custom colour
  on turned the number yellow.
- **Text opacity** (`hud.text_opacity`) is a plain 0–1 `Slider`, the same
  shape as the crosshair's own opacity sliders. **Known:** below 1 the text is fainter than set, because
  the opacity counts twice for its colour (see [crosshair.md](crosshair.md#opacity) for the reason and why
  it stays).

**Both are gated to Fixed mode only**, sharing one predicate
(`FixedColorApplies` in `FpsDisplay.cpp`, `MonitorOn && color_mode !=
"inverted"`) and one disabled reason ("text colour is set to Inverted").
Neither has any effect in Inverted mode: that mode draws the digits as an
opaque magenta *marker* the compositor's shader replaces per-pixel (see
"Text colour: Fixed vs. Inverted" below) — an explicit colour override
would never be seen, and a partial alpha would only dilute the invert
(already documented, before this pass, in that section's "Opaque, not
`text_opacity`-scaled" note). Rather than silently doing nothing, both rows
grey out the moment Inverted is selected, the way every other conditionally-
irrelevant row in this codebase does.

Rendered proof (2026-09-07):
against a flat `#202020` background, `color_fps` unset measured the digit
fill at `(120, 219, 246)` (the UI accent); setting it to `0xFF3B30` over the
real `overlay_e2_set` path measured `(255, 70, 48)`, matching within
antialiasing tolerance. With that colour held fixed, `text_opacity 1.0`
measured the same `(255, 70, 48)` (fully opaque) and `text_opacity 0.4`
measured `(70, 30, 28)` — markedly pulled toward the background, proving
the slider reaches the render. (The exact blend arithmetic isn't
hand-verified against a formula here — like the Inverted-mode contrast
guard above, this compositor blends in linear light and re-encodes, which a
naive sRGB lerp doesn't reproduce — but the two opacities produce two
clearly different, correctly-ordered results.)

## What is measured — and why it counts instead of timing

The number is the **commit rate of the focused window**: how many frames
the game handed the compositor per second. `commit_t::Signal()`
(`src/commit.cpp`) increments `g_ulAppCommitCount` once per focused-window
commit (the same `m_bMangoNudge` gate that feeds mangoapp), and
`UpdateAndGetDisplayFps()` reads that counter at paint time and computes
`Δcount × 1e9 / Δns` over a window of its own. The pure arithmetic lives in
`FpsDisplay.h`'s `gamescope::fpsmath` and is unit-tested
(`tests/test_fps_counter.cpp`).

> **Why counting replaced timing (2026-09-05, the "999 FPS" bug).** Until
> then the rate came from the per-commit *frametime*
> (`g_ulLastAppFrametimeNs`, `now − last`), of which the HUD consumed at
> most one new sample per paint, clamped to `[0.1, 2000] ms`. steamcompmgr
> drains every finished commit in one loop, and when two or more land in a
> batch — the external layer presenting a real frame and a generated one back to
> back guarantees it, and any game briefly out-running the compositor can
> do it — the *last* `Signal()` in the batch measures `≈ 0 ms`, clamped to
> 0.1 ms, i.e. 10 000 fps. Because the HUD only ever saw that last write,
> every mode sat on the old 999 clamp, in Rust for one. A count is immune:
> two commits in a batch are two commits, whenever they arrived.
>
> The frametime is kept for the **lag-spike detector only** (below). Note
> that batching fools it too — a batch of two writes a ~0 ms sample and the
> next real frame then measures about twice the median. Accepted for now:
> it only reacts to that pattern under frame generation, where the
> frametime is already not the game's own.

**Inherent limit to tell the user:** with the external layer at ×2 the counter shows
the **generated** rate. The compositor only sees post-frame-gen presents —
the same thing MangoHud shows when loaded after the layer — so the
pre-frame-gen rate is not observable from here.


## The repaint timer thread (2026-12-15, #109)

`EnsureRepaintTimerThread()` in `FpsDisplay.cpp` wakes every 16 ms and forces a repaint
for an idle client: every wake while Smoothing's glide is moving (300 ms), else every
500 ms (also keeps the Crosshair and the True Sens hint's end reaching the screen). It
asks for **nothing** while the game is delivering frames, i.e. `g_ulAppCommitCount`
(bumped in `commit_t::Signal()` for focused-window commits) changed within the last
100 ms; the decision is `fpsmath::TimerShouldRepaint()`. A paused game (no commit for
100 ms) gets the old behaviour, so its number still falls and refreshes.

Why: while the game delivers frames, each of them repaints the HUD, so the number and
the glide advance with the game's frames. A forced repaint on top is an extra paint, and
under VRR steamcompmgr treats every loop iteration as a vblank, so each one becomes an
immediate extra scanout. Measured with a 120 fps cap on a 280 Hz screen: 139.6 Hz average
with one ~300 ms burst per second (the glide) with the HUD on, versus about 120 Hz and no
burst with it off. The timer's old comment claimed a game at 60 fps or more paints every
vblank anyway; that is false under VRR.

**Two animations ask for paints over a running game all the same**, and stay that way: the
[Zoom](zoom.md) fade (`Zoom_FillRequest()`: `force_repaint()` on every paint while it moves, no
limit) and the [crosshair](crosshair.md)'s hide animation (`FpsDisplay.cpp`: again after
`kLookEveryNs`, 6 ms). `Why:` the owner's decision (2026-12-27, looking at #109 again): in a game
at 60 fps they must not lag or move only at the game's rate; the short run of extra refreshes
under VRR while they move is accepted.

## The frame generation stats overlay (not the HUD)

A separate, off-by-default debug readout of frame generation (a small text block in the top left corner), NOT part of
the HUD: no HUD setting, no HUD config field, and the HUD stays a plain FPS integer. It shares this layer and its ImGui
draw list only so that it costs no extra layer (layers are limited to 6, another one forces a full composite):
`FpsDisplay_AddLayer()` lets the layer exist when `fgstats::Wanted()` and calls `fgstats::Draw()` after the readout,
starting below a top-left readout's bottom edge. Code: `src/Overlay/FgStats.{h,cpp}`; fields, switch and rationale:
[frame-generation-debug.md](frame-generation-debug.md#stats-overlay).

## The True Sens recording hint (not the HUD)

While a True Sens recording runs, the same layer also carries a two-line hint plate at the top centre (what is being
recorded, which key opens the settings): `FpsDisplay_AddLayer()` lets the layer exist while
`TrueSens_RecordingActive()` and calls `TrueSens_DrawHud()` after the readout, below a top-centre readout. No HUD
setting. Code `src/Overlay/TrueSensHud.cpp`; why and how: [true-sens.md](true-sens.md#recording-hint).

## Pages

This page is the hub; the detail lives in these sub-pages (sections moved verbatim, 2026-11-07 superdoc repair).

| Page | Covers |
|---|---|
| [fps-display-readout.md](fps-display-readout.md) | FPS shown, update modes, Hide-if-above hysteresis, the removed backdrop, outline, lag-spike detection, pinned digit width and warm-up. |
| [fps-display-text-colour.md](fps-display-text-colour.md) | Fixed vs. Inverted text colour: history, root cause, what is not inverted, and the pixel verification recipe. |
| [fps-display-margin.md](fps-display-margin.md) | Margin: measured from the pixels that can be seen, over all ten digits; its history. |
| [hud-styles.md](hud-styles.md) | Strip and Panel: placement rule, look, modules and sensors, the settings page's picture and preview. |
| [hud-pixel-font.md](hud-pixel-font.md) | The 3x5 and 5x7 pixel fonts: two bitmap faces, whole-number scales, layout and outline rules, glyph tables. |

## History

- **HUD** (glossary detail): **HUD** — the on-screen readout drawn over the game: a single FPS integer (`src/Overlay/FpsDisplay.cpp`'s `DrawReadout()`), positioned by a 9-point anchor plus pixel margins. Its settings-panel area is `system.hud` ("HUD" in the rail), renamed from `system.monitor`/"Monitor" (HUD layouts Phase 1, 2026-09-02) because "Monitor" read as ambiguous against this project's own "Overlay" naming, which **Shell**/**Click-UI** (see [overlay-shell.md](overlay-shell.md)) already claims. Distinct from both the **Shell** (the settings surface that hosts the HUD's own settings tab) and the **Launcher** (an unrelated command-palette feature). Used to carry a small **profiler** (see the **Profiler** bullet below) and a named per-module layout system; both were removed 2026-09-03 as a deliberate scope reduction, and the current minimal `system.hud` area (Show HUD / anchor / margins / font size) is a placeholder a later phase rebuilds properly. Its "FPS shown" choice (2026-10-04; Game by default) picks the game's own frame rate, the output rate actually sent to the display (frames made by Frame generation included; "Frame gen"), or "Game + FG", drawn as two numbers while the Frame generation switch is on, `120 > 280` (game > output) while it is generating and `340 - 340` (game - output) while it passes frames through, and as the lone game number with the switch off (the output number is the game's own rate except while generating); it replaced the short-lived "Count generated frames" switch. Since 2026-09-27, the Inverted text-colour mode samples one pixel of the game underneath the number each frame and shows its plain inverse, so the readout keeps changing with the scene instead of staying white — per the user's "capture a single pixel of the color below it and just invert it".
- **Profiler** (glossary detail): **Profiler** — the user's own term for the perf-stats modules the **HUD** used to carry on top of the plain FPS number: CPU load, GPU load, a frametime readout, a frametime graph, a 1%/0.1%-low percentile row, and a Now Playing (MPRIS) module. Removed 2026-09-03 at the user's explicit request as feature bloat — the HUD is a single FPS integer now. The underlying frame-rate counting/timing and lag-spike detection (the raw per-frame frametime history, `FpsDisplay.cpp`'s `s_flFrametimeHistoryMs`) were kept, since a later phase builds on them; the CPU/GPU/media sampling (`src/Metrics/SystemStats.{h,cpp}`, the only consumer of which was the profiler) was deleted along with it.
