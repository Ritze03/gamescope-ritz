# Frame generation: settings and status

Part of [Frame generation](frame-generation.md). The settings area, config keys, the status line and logging.

## Settings and status

Area `image.framegen` ("Frame generation"), per profile (game profiles inherit), no
keybind, config section `framegen` (schema stays 5; additive).

| Key | Values | Meaning |
| --- | --- | --- |
| `framegen.enabled` | `false` (default) / `true` | the master switch, the row "Frame generation" (split out of `mode` 2026-10-04) |
| `framegen.mode` | `fixed` / `target` (default) | which kind of multiplier, the row "Multiplier": Dynamic (`target`) / 2x..8x. Never `off` any more |
| `framegen.multiplier` | 2..8 (default 2) | fixed mode's multiplier; normalised to 2..8 on load (below 2 -> 2, above 8 -> 8) |
| `framegen.target_fps` | 0, 30..1000 | target mode: 0 = the display's refresh; below 30 clamps to 30, above 1000 to 1000 |
| `framegen.priority` | `low_latency` / `smoothness` (default) | what pacing trades under jittery frame times |
| `framegen.extra_pictures` | `false` (default) / `true` | the switch "Extra pictures (Legacy)", a part of the row "Pacing" (right column): at the refresh rate 0.9 refreshes from one picture to the next, as everybody had until 2026-12-27, instead of one picture per refresh ([why](frame-generation-pacing.md#one-picture-per-refresh-2026-12-27)); additive, absent loads `false`, also for older profiles; schema stays 5. Shown only where it can act, whatever Frame generation's own switch says (`steamcompmgr_framegen_pace_counts()`): Multiplier Dynamic with Target fps at the refresh rate (or 0), or a fixed multiplier with Pause at refresh rate off, and an output that may pass the refresh (nested Wayland unless Auto V-Sync holds it there; DRM with tearing). While hidden the search leads to Pacing |
| `framegen.pause_at_refresh` | `true` (default) / `false` | stop generating once the game reaches the refresh (on), or keep generating above it (off); additive, an older config loads `true` |
| `framegen.pause_when_cursor_visible` | `false` (default) / `true` | the row "Pause while cursor visible": real frames pass through while the game's cursor shows (see [its section](frame-generation-pacing.md#pause-while-cursor-visible-framegenpause_when_cursor_visible)); additive, absent loads `false`, schema stays 5 |
| `framegen.gpu_limit` | `false` (default) / `true` | the row "Limit to GPU speed": the cost guard (see "Cost guard" in the pacing section) on (lower the output rate, then pass through) or off (always generate at the chosen rate); additive, absent loads `false`, schema stays 5 |
| `framegen.quality` | `quality` / `performance` | the one Quality row for [both motion versions](frame-generation-motion-v2.md#motion-version-2). On V2 it picks V2's Quality / Performance mode. On V1: Performance = flow scale 4, sub-pixel off: roughly 35-50% cheaper, can miss thin fast detail. Measured GPU ms per game frame on the development GPU (estimate + generated frames; Quality / Performance): 1080p 0.35 / 0.42 / 0.49 vs 0.19 / 0.26 / 0.31 at 2x / 3x / 4x, 1440p 0.50 / 0.62 / 0.71 vs 0.25 / 0.36 / 0.46; PSNR at 2x 29.15 vs 28.33 dB. Asked for 2026-10-04: *"actually show how much faster / slower quality to performance mode roughly is"* |
| `framegen.safety` | `off` / `very_low` / `low` / `default` (default since 2026-10-28) / `high` | trust ramp (40,68) / (16,56) / (12,40) / (8,28) in 8-bit levels on the 7x7-averaged mismatch of the two warped frames (below `trustLow` interpolated, above `trustHigh` the nearer real frame, blended between); all four also have the 15% whole-frame and scene-cut fallbacks. The V3 family and V4 have no ramps (Smear and Unsure sensitivity instead): for them only `off` matters, which stops their failed-estimate fallback. `off` disables every fallback: trust (254,255), `globalFallback` 1.0, `sceneCutSad` 255 -- never the real frame, not on fast flicks or scene cuts (smoothest, visible smearing and blended cuts). The others keep the library's 0.15 / 30. `very_low` (2026-10-28, packed as safety value 4 with its third bit in bit 30 of the main config word) `Why:` ml-fg measured the ramp with Learned e2v5 + zero test at x2: (12,40) gave 0.16% ghost pixels and 1.3% whole-frame fallbacks; (40,68) gave +0.28 dB on game clips and +0.30 dB on video clips, 0.28% ghost pixels and ~0 fallbacks. A later ramp is smoother and holds the real frame far less often, but ghosts more where the motion is wrong |
| `framegen.hud_protection` | `off` / `normal` / `strong` (default) | zero-vector bonus 0 / 1 / 2.5 (honoured by V1 and, since 2026-11-19, V3; V2 and Learned ignore it): a soft "prefer still" bias for see-through HUD. It cannot make a HUD pixel-exact (UI protection does), and on V1 Strong can hold back really slow motion near the HUD. Its effect under V4 is untested. It no longer gates anything else (until 2026-10-04 it also switched the crosshair protection on) |
| `framegen.ui_protection` | `off` / `crosshair` (default) / `crosshair_v2` / `whole_screen` / `whole_screen_v2` (2026-11-23, see [UI protection](frame-generation-ui-protection.md#whole-screen-v2)) | the library's [UI protection](frame-generation-ui-protection.md#ui-protection); additive (schema stays 5), an older config loads `crosshair`, an unknown string keeps it (`crosshair_v2` added 2026-10-05) |
| `framegen.motion_version` | `v1` (default) / `v2` / `learned` / `v3` / `v3_hybrid` / `v3_5` / `v3_5_hybrid` / `v4` / `v4_hybrid` | the row "Motion version": the library's [Motion version 2](frame-generation-motion-v2.md#motion-version-2) on (any built format, capable GPU) or the original V1; additive, absent loads `v1` (2026-10-22); `learned` = [Learned motion](frame-generation-learned.md#learned-motion) (2026-10-26); `v3` = [Motion version 3](frame-generation-motion-v3.md) (2026-11-19), fills hidden areas, about three times V1's cost; `v3_hybrid` = [V3 Hybrid](frame-generation-v3-hybrid.md) (2026-11-23), V3 with a learned blend (counts as V3 everywhere); `v3_5` / `v3_5_hybrid` = [V3.5](frame-generation-v3-5.md) (2026-11-25, experimental), V3 with improved motion detection, plain or with the same learned blend (the Hybrid variant row serves both); `v4` / `v4_hybrid` = [V4](frame-generation-v4.md) (2026-12-22, experimental), plain or with the learned blend |
| `framegen.learned_half` | `false` (default) / `true` | no row of its own since 2026-12-26: the same setting as `framegen.quality`, written in step for older builds ([Quality is the precision](frame-generation-learned.md#quality-is-the-precision)) |
| `framegen.learned_zero_test` | `true` (default) / `false` | the row "Zero-motion test", used only while Learned runs; additive (2026-10-26, round 2) |
| `framegen.learned_static_guard` | `false` (default) / `true` | the row "Static guard", used only while Learned runs; additive (2026-10-26, round 2) |
| `framegen.ui_box_height` | float percent of the game's height, `2.5` (default), clamped to 0.5-20 on load | the row "Crosshair box size" ([box size](frame-generation-ui-protection.md#crosshair-v2-and-the-box-size)); additive (schema stays 5), absent loads 2.5; written with 4 decimals since 2026-12-25; the row counts pixels of the game |
| `framegen.search_radius` | 1-12 (default 2), clamped on load | the row "Search radius" (whole-number slider, group "Motion search"). Runtime: `setSettings()`, no wait. Motion versions V1 and V2, and V3 while the Motion guard is on; Learned and V3 with the guard off ignore it (the row is hidden then). Additive (2026-11-19), absent loads 2 |
| `framegen.search_radius_top` | 1-12 (default 6), clamped on load | the row "Search radius (coarsest level)" (whole-number slider). Runtime, like `search_radius`; V1 and V2, and V3 with the Motion guard on; Learned and V3 with the guard off ignore it. Additive (2026-11-19) |
| `framegen.pyramid_min_side` | 16-256 (default 48), clamped on load | the row "Pyramid smallest level" (dropdown 16 / 24 / 32 / 48 / 64 / 96 / 128 / 256). **Structural**: a change goes through the library's `reconfigure()` (GPU wait, buffers re-created, the estimate is dropped), like a Quality change. Every motion version but V3, which builds its own pyramid, so the row is hidden under V3 with the guard Off (Learned: only its buffer layout). A stored value that is not in the list shows the nearest entry and is not rewritten until the user picks one. Additive (2026-11-19) |
| `framegen.search_penalty` | float 0-255 (default 0.5), clamped on load (non-finite: 0.5) | the row "Search penalty" (slider 0-4, step 0.05; a stored value above 4 is not clamped by being displayed). Runtime; V1, V2 and Learned, and V3 while the Motion guard is on (hidden under V3 with the guard off). Written rounded to hundredths. Additive (2026-11-19) |

| `framegen.v3_smear` | float 0-1 (default 0.35), clamped on load (non-finite or wrong type: default) | the row "Smear" (slider, step 0.05, group "Motion version 3 and 4"), used only while V3 or V4 runs. Runtime. Written rounded to hundredths. Additive (2026-11-19) |
| `framegen.v3_occl_soft` | float 0.25-4 (default 1.0), clamped on load | the row "Occlusion softness" (slider, step 0.05), V3 and V4. Runtime. Additive (2026-11-19) |
| `framegen.v3_unsure` | float 0.25-4 (default 1.0), clamped on load | the row "Unsure sensitivity" (slider, step 0.05), V3 and V4. Runtime. Additive (2026-11-19) |
| `framegen.v3_scene_cut` | float 0-4 (default 0 = Never since 2026-11-19), clamped on load; a stored 0.45 (the old default) loads as 0, see [motion-v3](frame-generation-motion-v3.md#scene-cut-default-never) | the row "Scene cut threshold" (slider, step 0.05, 0 shown as "Never"), V3 and V4. Runtime, read by the estimate (applies from the next real pair). Additive (2026-11-19) |
| `framegen.v3_colour_window` | bool (default false; absent or wrong type: false) | the row "Colour-weighted matching" (switch), V3 only. Runtime, applies from the next real pair. Experiment: motion search weighted by colour similarity. Additive (2026-11-19) |
| `framegen.v3_guard` | string `"off"` / `"guard"` / `"v2_motion"` (default `"off"` again since 2026-11-23, it was `"guard"` for one day; absent, wrong type or unknown: `"off"`; the stored value always acts, also with Expert settings off) | the row "Motion guard" (segmented Choice Off / Guard / V2 motion, group "Artifact protection", directly above Artifact safety; shown while V3 is the version in force, V4 excluded, no Expert row since 2026-11-23), V3 only. Runtime, applies from the next real pair. Experiment: V2's motion search corrects (Guard) or replaces (V2 motion) V3's motion. While it is not Off the search rows act on it. Additive (2026-11-20). See [motion-v3](frame-generation-motion-v3.md#motion-guard) |
| `framegen.v3_hybrid_variant` | string `"fluidity"` (default) / `"consistency"`; absent, wrong type or unknown: `"fluidity"`; a stored `"a_c"` loads `"fluidity"` and `"ar4_c"` `"consistency"` (the fifteen strings `"a"` .. `"ar4_c"` of 2026-11-23/24, all others load the default; the next save writes the new string) | the row "Hybrid variant" (segmented Choice Fluidity / Consistency, directly under Motion version), shown while V3 Hybrid is selected, also with Expert settings off (not one of the 14 tuning values, never reset by `FrameGenEffective()`). Runtime, applies at the next synthesis. Additive (2026-11-23), two values since 2026-11-24. See [V3 Hybrid](frame-generation-v3-hybrid.md) |
| `framegen.v4_edge_detection` | string `"off"` (default) / `"performance"` / `"quality"`; absent, wrong type or unknown: `"off"` | the row "Advanced edge detection" (directly below Motion version), not an Expert row: a dropdown under V4 Hybrid (as segments the name would be cut off), an on/off switch under V4 (`off` / `performance`; a stored `quality` shows on, runs as Performance and is not rewritten). Runtime. Older builds ignore the key. Additive (2026-12-28). See [V4](frame-generation-v4.md#advanced-edge-detection) |
| `framegen.v4_quality_unlock` | bool `false` | the switch "Quality with V4" in that row's inspector, shown while V4 (not V4 Hybrid) is selected: gives plain V4 the dropdown, so Quality runs with it. Additive (2026-12-28). `Why off:` [V4](frame-generation-v4.md#advanced-edge-detection) |
| `framegen.mouse_warp` / `mouse_catch_up` / `mouse_fov` / `mouse_dynamic` | bool `false` / 0..100 `100` / 30..150 `90` / `off`, `catch_up`, `whole` `off` | [Mouse warp](frame-generation-mouse-warp.md) (2026-12-22, experimental, V4 only): the group "Mouse warp (EXPERIMENTAL)" (all its rows always shown, greyed while unusable); while in force UI protection is Crosshair V2 |
| `framegen.expert` | bool (default false; wrong type: false; absent: false, also for an old profile with changed tuning values, see "Expert settings") | the row "Expert settings" (switch, last row of group "Frame generation"): shows the 15 tuning rows of the selected Motion version and puts their stored values in force; off hides them and the defaults act. Additive (2026-11-20), schema stays 5 |
| `framegen.debug` | bool (default false; absent or wrong type: false) | the row "Debug options" (switch, group "Frame generation", beside Expert settings): shows the group "Debug"; while off its children read false. Additive (2026-11-23). See [debug](frame-generation-debug.md) |
| `framegen.debug_only_generated` | bool (default false) | the row "Only generated frames" (group "Debug", shown while Debug options is on). Additive (2026-11-23) |
| `framegen.debug_stats` | bool (default false) | the row "Stats overlay" (group "Debug"). Additive (2026-11-23) |
| `framegen.debug_view` | string (default `off`; `ui_highlight`, `ui_removed`, `motion`) | the row "Debug view" (group "Debug", its first row); unknown or wrong-typed loads `off`; reads `off` through `FrameGenEffective()` while `framegen.debug` is off, stored value kept. Additive (2026-11-23) |
| `framegen.v3_detail_split` | bool (default false; absent or wrong type: false) | the row "Detail from one frame" (switch), V3 only. Runtime, applies from the next generated frame. Experiment: fine detail from one frame. Additive (2026-11-19) |

**Motion version 3 (2026-11-19).** The four `v3_*` rows and the two switches (the Motion guard is in "Artifact protection" since 2026-11-23) form the group "Motion version 3 and 4" (named "Motion version 3" until 2026-12-22; column 1,
after "Learned motion" until 2026-11-20), shown only with Expert settings on and V3 the version the interpolator runs
(see "Expert settings" below). Under V3 the
Search radius, Search radius (coarsest level), Pyramid smallest level and Search penalty rows are hidden
too while the Motion guard is Off (V3 ignores what they set; with the guard on they drive its V2 search; Static HUD protection works under V3 since 2026-11-19). The page
[frame-generation-motion-v3](frame-generation-motion-v3.md) has the host path, the rows' reasons,
the build and the cost.

**Motion search reach (2026-11-19; the group was called "Expert: motion search" until 2026-11-20).** The library's `searchRadius`, `searchRadiusTop`,
`pyramidMinSide` and `searchPenalty` (at library `185fdf5`), shown in a "Motion search"
group at the end of the area (column 1, last), changeable while a game runs. The defaults
(2 / 6 / 48 / 0.5) are the library's own and give byte-identical output to before; the rows exist
for the user to watch what more reach does. `Why a group of its own, against the old "only the
defaults were reviewed" rule:` the user asked for it (the library session's brief): longer motion
between two real frames needs a longer search, and only trying it shows what it costs.

- *Reach.* With n pyramid levels the longest vector at the finest level is
  `Rt * 2^(n-1) + R * (2^(n-1) - 1)` flow pixels (R = radius, Rt = coarsest-level radius). The
  defaults at 1080p, flowScale 2 give 4 levels: about 62 flow px, about 250 px between the two real
  frames. A smaller pyramid side adds levels (16 gives 6 levels at 1080p, flowScale 2).
- *Cost.* A radius above 6 switches to the library's wide search shader. Measured in the library
  (RX 7900 XTX, 1080p, flowScale 2) with 12 / 12 / 16: V1 1.29 ms per real pair against 0.29 ms at
  the defaults; this fork's V1 budget at 1080p is 0.33 ms, so large values make the pacer lower the
  output rate. The help of Search radius says so.
- *Build.* The library's wide variants (`search`, `v2_search` with `FG_MAXR=12`; `medhist`,
  `v2_medhist`, `v2_qown`, `v2_qcov` with `FG_WIDE=1`) are six more `custom_target()`s in
  `src/meson.build`'s FRAME GENERATION block, named `<name>_wide_spv.h`; the plain shaders carry
  no define and are untouched. `framegen.cpp` includes all six, so the build fails without them.
- *Host path.* Overlay row -> `config::FrameGenSettings` -> `fghost::Config` -> a **fifth atomic
  word** `g_uReach` (`FrameGen/FrameGenReach.h`: bits 0-3 radius, 4-7 coarsest radius, 8-16
  `pyramidMinSide`, 17-31 penalty in hundredths = 32 bits). `Why a new word:` the main, UI-box,
  Learned and blur words are full, and so is the 64-bit applied key. `Why hundredths:` 0.5 =
  50 / 100.0 round-trips exactly (the default must change nothing) and the overlay steps by 0.05.
  Pack and unpack clamp; an out-of-range field on unpack falls back to the default. The header
  is pure so `tests/test_framegen_reach.cpp` round-trips it.
- *Re-applying.* `EnsureReady()` compares the new word with `Host_t::uAppliedReach` next to the
  old 64-bit `uAppliedConfig` key, so a change of any of the four re-applies the settings. A
  `pyramidMinSide` change takes the same route as a flowScale change (`reconfigure()`, after a GPU
  wait); the error log names which one changed. `Why:` the library's `setSettings()` refuses a
  `pyramidMinSide` change. flowScale is forced to 2 for V2 and Learned, `pyramidMinSide` is not:
  it applies to every version. `FailKey()` includes `pyramidMinSide`, so a failed reconfigure is
  retried once the user picks another value (and not every frame).
- *Motion blur.* It shares the one interpolator; the reach values always come from Frame
  generation's config (`g_uReach`), also when only Motion blur is on. The rows are enabled while
  either is on; the two radii (and, since V3, the pyramid side and the penalty) are hidden under Learned (radii) or V3 with the guard Off (all four), the version the interpolator
  actually runs, Motion blur's own one included).

## The page (2026-12-25)

Cards, left: **Multiplier** (Multiplier, Target fps only with Dynamic), **Pacing** (two tiles with what
each holds back right now: one frame of the game, or half of one), **Motion** (Motion version with the
Hybrid variant on its row, Quality for every version), **Artifact protection**.
Right: **Cost** (a picture), **Advanced** (Expert settings, Debug options, each with its rows as parts),
**Pausing and limits**, **Mouse warp** (the switch heads the card, its rows are parts).

- **Artifact safety** and **Static HUD protection** are switches with a **Level** part
  (`framegen.safety.level`, `framegen.hud_protection.level`). The keys `framegen.safety` and
  `framegen.hud_protection` keep their old strings, `off` included; the level that comes back when the
  switch goes on is `framegen.safety_level` / `framegen.hud_protection_level` (missing: the current value,
  or the default). `Why two keys:` older builds read the first one as before. V3 and V4 have no levels of
  Artifact safety, so the level is hidden there and the row says so.
- The rows use `Area::MainGreysRows()`: while Frame generation is off all of them are inactive, except
  what Motion blur uses while it is on (`Area::AlsoUsedBy()` at the end of `PanelFrameGen_RegisterArea()`):
  the Artifact protection rows, Expert settings and its rows, Debug options and Debug view;
  Motion version, Hybrid variant and Quality only while Motion blur follows Frame generation. Their
  descriptions do not say so (the owner had the added sentence removed, 2026-12-29). `Why:` the blur runs on the same interpolator and has no copy of these settings, so they act
  and have to be settable. Debug view is among them because one left on could not be turned off.

- **Which pictures are the game's own** (2026-12-26): the tiles, their tint and line, the sentence and
  the "?" texts of the picture all ask `pictures::ShownAt()` (`PictureMath.h`), which says what the pacer
  does with a steady game. `tests/test_framegen_pacing.cpp` runs the real pacer against it at six rates.
  **Smoothness:** every picture is made, at any rate: the hold is longer than one game frame, so the
  content never reaches the newest frame, and an older pair is clamped to 0.02..0.98
  (`gpu/pacing.h`, `kTMin`, `kRealSnapT`) instead of showing its frame. **Low latency:** each game frame is
  shown once, 3 of 7 pictures at 120 to 280; with an uneven game fewer (about 30 % at 15 % jitter).
  `Why a rule and not the live flags:` the picture used to mark a tile as real when its moment met a
  game frame exactly (1 of 7), while its sentence came from the live flags and said that all are made.
  The row keeps still while the rates only wobble (`pictures::CalmRatio()`, 3 %).
- **Numbers** (2026-12-26): one source, `panetime::FrameGenNow()`, `HeldNow()` and `FrameGenAdds()`, for the picture, the
  Pacing tiles, the Cost card, the subtitle and the Debug view picture. They move like the HUD's number in
  its Smoothing mode, with the same code (`fpsmath::RateWindows` in `FpsDisplay.h`, wrapped by
  `SmoothNumber`): a mean over one second, then a glide. Only what a click changes is there at once. The
  held-back box and the tiles glide with the menu's own easing (Reduced and Off respected).
- **What the Cost card shows.** *More delay*: `panetime::FrameGenAdds()`, the Frame generation part of
  the [added delay](delay-profiler.md#the-pacers-own-hold); the Pacing tiles and the box in the picture print the same.
  *Graphics card*: the last pair's GPU timestamps (`RenderStatus::lastPairGpuMs`), averaged, because a
  pair gets now one and now two or three made pictures; "last play" when nothing is made right now,
  "example" from the table `pictures::kMotionCost` before the first reading. *Fps on your screen*: counted
  by the pacer (`presentedFps`) while it works, else worked out from the settings. `Why counted:` near the
  screen's rate the pacer decides with its own hysteresis, and with Pause at refresh rate off it goes past
  the screen's rate, so the worked-out number was wrong in both cases.
  "Extra pictures (Legacy)" is in the worked-out number too (a ninth more than the refresh) and, through the same
  source, in the picture and the subtitle. What is held back does not depend on it (`FrameGenView::flPace`): the
  pacer's plan stays one picture per refresh, only the timer is quicker.

## Expert settings

*2026-11-20.* The row **Expert settings** (`framegen.expert`, a switch, default off, the last row
of group "Frame generation", never greyed) holds the 12 tuning rows (its parts since 2026-12-25) and decides whether their
stored values act. Help: *Shows the tuning settings of the selected Motion version. While it is
off they are hidden and their defaults are used; your own values are kept and apply again when you
turn it back on.* Keywords make the palette find it under "expert", "advanced" and "tuning".

**Which rows show.** A row shows (`Entry::ShownWhen()`, predicates `ShowLearnedRows()` etc. in
`PanelFrameGen.cpp`) only while the row acts on the *effective* motion
version (Motion blur's own version when the blur is on with its own settings, else Motion version).
The version rule only: while Expert settings is off a shown row is inactive ("Expert settings is
off"), while Frame generation is off every row of the page is. `Why shown:` the approved design; the
parts stand under their switch in the right column, so nobody meets them unasked.

| Rows | Shown under the effective version |
| --- | --- |
| Zero-motion test, Static guard | Learned |
| Smear, Occlusion softness, Unsure sensitivity, Scene cut threshold | V3, [V4](frame-generation-v4.md) |
| Colour-weighted matching, Detail from one frame | V3 (not V4; V3.5 greys Colour-weighted matching) |
| Search radius, Search radius (coarsest level) | V1, V2, and V3 while Motion guard is not Off |
| Pyramid smallest level, Search penalty | V1, V2, Learned, and V3 while Motion guard is not Off |

The Motion guard row is not an Expert row: it shows under V3 (not V4) with Expert settings on or off.

A hidden row is gone from the sheet (from the frame after the click that hides it, never in the middle of a draw pass), from keyboard navigation: a
row that does not act on this version. The search still finds it by name and opens the row that
decides about it (`LeadsTo( ExpertGate )`: Expert settings, or Motion version once that is on). A group whose rows are all hidden draws no heading and takes no space (the
Shell builds its bands from the shown rows only). If the selected row becomes hidden at run time
(Expert switched off, Motion version changed) the Shell selects nothing and the Inspector shows its
Overview, as for every other `ShownWhen` row; "differs N" and the changed-value markers walk
the shown rows only, so hidden rows are not counted.

**Defaults in effect while off.** `config::FrameGenEffective( f )` (`Config/ConfigManager.cpp`)
returns `f` unchanged when `f.expert`, else a copy whose 12 values (
`learned_zero_test`, `learned_static_guard`, `v3_smear`, `v3_occl_soft`, `v3_unsure`,
`v3_scene_cut`, `v3_colour_window`, `v3_detail_split`, `search_radius`,
`search_radius_top`, `pyramid_min_side`, `search_penalty`) are those of a default-constructed
`FrameGenSettings` (no default is written twice). It is applied at the one place the stored
settings become the host config, `PushToRenderer()` -> `ToHostConfig()` in `PanelFrameGen.cpp`;
everything downstream (`fghost::GetConfig()`, which `steamcompmgr.cpp` and the Motion blur panel
read, and the library's `setSettings()` / `reconfigure()`) therefore sees effective values. The
panel's own `V3GuardOn()` uses it too. The Motion guard is **not** among the 14 values since 2026-11-23 (it was the
15th; it was effectively Guard with Expert off for one day, 2026-11-22): its stored value always acts, so the search rows
under V3 follow the stored guard. The rows' getters and
setters keep reading and writing the **stored** values, and the switch never touches them: turning
Expert on again applies the user's own values again, at once (a switch is an ordinary
"setting changed" push). `Why:` the user: *"When expert settings is turned off, it should always
use the defaults, so there are no \"ghost settings\"."* A value you cannot see must not act.

**Old profiles.** `expert` loads from the file's `expert` key and is **false** when the key is
absent or wrong-typed, whatever tuning values the profile holds (an explicit `"expert": true` loads
on). A profile saved before the switch existed therefore opens with Expert settings off; its tuning
values are kept untouched but run at their defaults until Expert settings is turned on. A game
profile that inherits is resolved by merging the parent's file under the child's keys
(`ResolvedSectionsJson()`), so a child without its own `expert` key follows the parent's, or is off
if the parent has none. Nothing is rewritten on load. `Why:` the user's rule (2026-11-20): Expert
settings is off by default, also for a profile saved before the switch existed. An earlier rule
turned it on for such a profile with changed tuning values; it was removed the same day because it
showed the switch on to someone who had never touched it.

**Driving hidden rows.** `gamescopectl overlay_e2_set "framegen.v3_smear 0.5"` while the row is
hidden is refused: the console command looks the id up through the shown rows
(`Registry::FindEntry()`), so it logs `no such E2 id: framegen.v3_smear` and stores nothing; the same
holds for `overlay_e2_select`. Test scripts that drive these rows must first set `framegen.expert 1`
and a Motion version the row acts on (and `framegen.v3_guard` for the search rows under V3). Left
as is on purpose: the lookup is the one general path and a hidden row is declared not to exist.

**Export / import.** `expert` is a leaf of the `framegen` section, so it travels with the "Frame
generation" group in a [settings export](profile-export.md) and comes back with it (the Changes list
labels it "Expert settings"). An import of text without the key (an export from before the switch)
changes only the keys it carries, so the destination keeps its own `expert` (off for a new
profile): the values arrive but stay out of force until Expert settings is turned on.

**Order and name.** The groups were reordered the same day to what the user approved on a mockup:
column 0 "Frame generation", "Artifact protection"; column 1 "Pausing and limits", "Status",
"Learned motion", "Motion version 3 and 4", "Motion search" (until then "Expert: motion search", renamed
because the switch now says "expert"), then "Mouse warp (EXPERIMENTAL)" (since 2026-12-22; always
shown) and "Debug". Declaration order only decides placement, the palette's tie
order and keyboard order; nothing else depends on it.

**Migration** (on load; save writes `enabled`, `mode`, `multiplier`, `target_fps` and never
`"off"` again): `mode: "off"` -> `enabled = false`, `mode = "fixed"`, the stored
multiplier kept (normalised to 2..8); `mode: "fixed"` / `"target"` with no `enabled` ->
`enabled = true` (a `fixed` with multiplier below 2 stays disabled, as it used to load as
off); no `mode` and no `enabled` (written before Target fps) derives from the old
`multiplier`: 0 -> disabled, 2..8 -> enabled + `fixed`, so an old 3x profile stays 3x. An
explicit `enabled` always wins. Unknown strings keep the default. Since the mode default
became `target` (below): a section with **neither** `mode` nor `multiplier` keeps the
compiled-in `target`; only a legacy section that carries a `multiplier` (with no or an
unknown `mode`) loads as `fixed`, so what an existing user configured is unchanged.

**Defaults are the user's tuned values (2026-10-04).** Why: the user tuned Frame generation,
Motion blur and Lag spike buffer by hand in their `Test` profile and chose those as the
out-of-the-box values; the master switches stay off (*"All of them are off by default, but
the settings themselves are correct."*). Changed from before: `mode` `fixed` -> `target`,
`priority` `low_latency` -> `smoothness`, `safety` `default` -> `off`, `hud_protection`
`normal` -> `strong`; everything else already matched. Kept in step in `ConfigSchema.h`,
`fghost::Config` (also `multiplier` 0 -> 2) and each row's `.Default()` in
`PanelFrameGen.cpp`; Motion blur and Lag spike buffer already matched in all three places.

**Artifact safety default changed back to `default` (2026-10-28).** By user decision, to
match browser-frame-gen. `Why:` ml-fg measured that Off has no whole-frame or scene-cut
fallback, while Default (ramp 12,40) holds the real frame on bad motion. Changed in the same
three places (`ConfigSchema.h`, `fghost::Config`, the row's `.Default()` and its unknown-string
fallback). Saving writes every `framegen` key, so a profile saved earlier already stores its
`safety` explicitly and keeps it (a child profile only stores differences, and a missing key
inherits the parent's value); only a profile with no `safety` key loads the new default.
No migration.

**Layout** (2026-11-07): two columns (`a.Columns( 2 )`, every group pinned with `GroupColumn()`).
Column 0: group "Frame generation" (Frame generation, Multiplier, Target fps, Priority, Motion
version, Quality, Expert settings, Debug options), then "Artifact protection" (Motion guard, shown only while V3 is selected, 2026-11-23; Artifact safety, Static HUD
protection, UI protection, Crosshair box size). Column 1 (reordered 2026-11-20, see "Expert
settings" below): "Pausing and limits" (Pause at refresh rate, Pause while cursor visible, Limit to
GPU speed), "Status", then the three groups that only show with Expert settings on: "Learned
motion" (Zero-motion test, Static guard), "Motion version 3 and 4" (six rows, four under V4; the Motion guard moved out 2026-11-23) and
"Motion search" (Search radius, Search radius (coarsest level), Pyramid smallest level, Search
penalty; 2026-11-19), then "Mouse warp (EXPERIMENTAL)" (Mouse warp, Catch-up, Field of view, Mouse warp
status), then "Debug". Priority and Quality are `.Segmented()` buttons (as is Motion blur's Measured
against and Quality), because the user wanted them "like Motion version"; a row that cannot fit
falls back to a dropdown. `Why:` the user arranged this on a visual workbench.

Rows, in the order they appear (column 0, then column 1). **Frame generation** group: **Frame
generation** (a switch, `framegen.enabled`; help *Generates extra frames between the game's own
frames. Adds delay, so it is not suited to twitch shooters.*), **Multiplier** (2x / 3x / 4x / 5x /
6x / 7x / 8x / Target fps; it sets `mode`, and `multiplier` for a fixed choice, and is keyed to
`framegen.mode` -- the Shell's overridden-dot follows one key per row), **Target fps** (a slider, 0
shown as "Display refresh", disabled unless Multiplier is Target fps; a drag into 1..29 snaps to 0
or 30), **Pacing** (Low latency / Smoothness), **Motion version** (V1 / V2 / V3 / Learned; displayed in that order, the option values stay the
enum and `kMotionKeys` indices 0 / 1 / 3 / 2, so `overlay_e2_set` still means 2 = Learned, 3 = V3), **Quality**.
**Artifact protection** group: **Motion guard** (while V3 / V3 Hybrid is selected; Off / Guard / V2 motion, default Off), **Artifact safety** (Off / Very low / Low / Default / High),
**Static HUD protection**, **UI protection** (Off / Crosshair / Crosshair V2 / Whole screen),
**Crosshair box size** (a slider, `2.5% · 24 px`, disabled while UI protection is Off). Column 1,
**Pausing and limits** group: **Pause at refresh rate** (a switch; help: stops at the
refresh rate or the Target fps, whichever is lower), **Pause while cursor visible**, **Limit to GPU
speed**. **Status** group: the status line. Then **Learned motion** (**Zero-motion test**, **Static guard**), **Motion version 3** and **Motion search**,
which only show under Expert settings. Then
**Mouse warp (EXPERIMENTAL)**: [its four rows](frame-generation-mouse-warp.md#settings). Multiplier and the rows after it are disabled while the
switch is off. The rail summary reads "off", "N×" or "target N". Priority help: *Low latency adds the least
delay, but motion can stutter when the game's frame times jitter. Smoothness spaces the
frames perfectly evenly and adds about one game frame of delay.*

`Why two rows:` the user, after testing the single combined choice: *"There should be a
single toggle to enable and disable framegen in general, and then below that should just
be the multiplier. It shouldn't be combined into one."* Internally `fghost::Config` gained
`bool enabled` (packed word bit 26, `Enabled()`/the gate follow it) and `Mode::Off` stays
in the enum only because `pacing.h`'s `Mode` mirrors it (`steamcompmgr.cpp` static_asserts
the two match); the config never produces it.

`Why:` the library's expert dials (searchPenalty, smoothBonus, sceneCutSad, globalFallback)
are deliberately not exposed -- only the library's defaults were visually reviewed, and raw
sliders would invite settings nobody has looked at.

**Status line** (always one line):

- generating, target: `60->280 · target 280 (×4.6) · +13 ms` (game fps -> presented fps,
  the target, the effective multiplier to one decimal, the delay in whole ms);
- generating, fixed: `60->120 · 2× · +8 ms`; when the display cannot show N x the game the
  effective multiplier follows: `60->280 · 8× (×4.6) · +13 ms`;
- the FG / UI GPU times are **not** on the line any more (`Facts` rows have no details pane);
  they remain in the `framegen` debug log and `RenderStatus::lastPairGpuMs` / `lastUiMs`;
- while generating with V2 wanted but refused, ` · V1: <the library's reason>` is appended (see [Motion version 2](frame-generation-motion-v2.md#motion-version-2); the Motion blur Status line does the same for the blur);
- otherwise the reason (renderer's first, then pacing's), `Off`, or `Waiting for frames`.

It writes `->` and 1/2 in help text because the overlay font atlas is Latin-1 only (no
U+2192 or the vulgar-fraction glyphs); `·` and `×` are Latin-1 and render. `Why:` the line
was trimmed 2026-10-04 because the user found it overloaded: *"The Status line is pretty
overloaded at the moment. Reduce it to (example values): 60->280 * target 280 (x4.6) * +13ms"*.
**Status
semantics:** `presentedFps` counts output frames actually presented (generated frames plus
the real frames pacing decided to show) and **not** repaints of an already-shown output
(cursor, overlay) -- it used to be a paint count; `activeN` = the effective multiplier
rounded, at least 2 while generating and 0 when passing through, but that is the pacer's instantaneous
plan (it reads 2 at an effective 0.9x too); the steady "visibly generating" signal is
`generating` / `steadyMultiplier` (library PR #15, gate removed by PR #16), stamped with `publishedNs`, which the
HUD's *FPS shown* Both separator uses (see [fps-display](fps-display.md)); `chosenN` = the fixed N, 0 in target mode; `delayMs` = D.
A vblank that holds a real frame while the next one is still to come re-presents it and is
not counted, so under Low latency with a saturated display the distinct-frame rate is a
little below the refresh (Smoothness fills it).

### Logging

`framegen` (renderer) lines come from `FrameGenHost.cpp`; `framegen_pacing` (pacing/status)
lines from `steamcompmgr.cpp`:

- info, on every change of mode / multiplier / target / priority, of generating vs passing
  through, of the pass reason or of the renderer's reason: `frame generation: <mode>,
  <priority>, game .. fps, presented .. fps (x, generating|passing through), delay .. ms,
  pacing: "<reason>" (n), renderer: <text>`;
- the status lines also carry the motion blur part (`motion blur off` / `motion blur 4
  samples, 50% shown frame, gaussian, window 8.3 ms`) and are keyed on blur's settings and
  whether it is applied too;
- info on `frame generation: on, <mode>, <priority>, motion blur on|off` at start and
  `frame generation and motion blur: off` when both are off;
- info (since 2026-10-06; was debug), at most every 5 s while on: the same numbers (`frame generation status: ...`).
- The framegen status lines end with `draw mean/max` (wake to end of Present over the last 60 paints), `fg gpu: estimate/synth/pair/ui` (GPU timestamp queries, `n/a` if unsupported) and `missed K/N (>lead), L/N (>refresh)` (paints in that window that ended after their wake-up lead's vblank, and paints longer than one whole refresh; the second is comparable across builds, lead kinds and VRR states, the first is not), to tell raw FG GPU cost from queue-wait behind the game. The 5 s periodic line is info level too (2026-10-06), so a steady-state shortfall (e.g. 257-279 presented against a 280 target while still "generating") is visible; the longer state-change line is unchanged. The lead reads `(measured, max draw ...)` (non-VRR only), `(vrr)` or `(default)`.

Not keyed on the rounded multiplier: a game at a fractional ratio would flap between two
values and spam the log.
