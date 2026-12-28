# Frame generation: V4 and V4 Hybrid

Part of [Frame generation](frame-generation.md). Two experimental, opt-in entries in the **Motion version**
list (added 2026-12-22; library pin `2a8b094` since 2026-12-28 (the faster Quality), before it `6d15bd9` the same day ([Advanced edge detection](#advanced-edge-detection)), before that `af3a318` since 2026-12-23 (Mouse warp: ground beside a held weapon), before it `44eed4c` (calibration kept, thin HUD text), before that `4d906cb` (one speed for the scenery), before that `8e68498` (Mouse warp next to walls), before that `03552d5` (Mouse warp fix), before that `597966c` (Mouse warp), before that `b7232b0`, before that `45d672f`). The default stays V1 and no stored config is moved to V4.

- **V4**: the library's `MotionVersion::V4`: V3's frame with a new motion search. A motion version of its
  own in the library, not V3 with a flag.
- **V4 Hybrid**: V4 plus V3 Hybrid's learned blend (`framegen.v3_hybrid_variant`: Fluidity or
  Consistency). The nets were trained on V3.5's motion.

**State (2026-12-22): runs on a GPU, still experimental.** Its cost is measured ([Cost](#cost)) and it has been
used in play. Picture quality was judged only by eye, by one person, in play; there is no quality figure.
In real use, about 1,800 status-log lines of V4 Hybrid (1280x960, 8-bit, about 2.5 hours) show no fallback to
V3 and no GPU error logged.

All of the above was run on `45d672f`. **`b7232b0`, the crosshair fix ([below](#crosshair-v2)) and the Smear
change, has not run on a GPU**: it was built here and nothing more.

## Advanced edge detection

`framegen.v4_edge_detection`: `off` (default) / `performance` / `quality` / `quality_plus`, the row **Advanced
edge detection** directly below Motion version, shown while V4 or V4 Hybrid is selected, with Expert settings on
or off (2026-12-28, experimental). It is the library's `Settings::v4Edges` (the library's `gpu/V4-EDGES.md` has
the design and the measurements).

For fast camera turns in third-person games, where V4 gives parts of the player's own figure the scenery's
motion: the head dissolves, outlines turn blocky.

- **Performance**: V4's search and memory changed so that what moves with the camera keeps its motion. The
  figure stays whole much more often. Little more GPU time, V4's memory.
- **Quality** (recommended): beside V4's passes a second look at the pair, around the screen and around the
  turning camera, and a choice per spot. Also a cleaner background around the figure. About 1.5 times V4's GPU
  time at 1080p 2x, about 18 MB more memory at 1080p (32 MB at 1440p).
- **Quality+**: the same method in its original, slower passes (the library's `QualityPlus`; `quality` ran them
  until 2026-12-28). About twice V4's GPU time, the same memory. The picture is the same except in calm pairs,
  which Quality leaves to V4, and slightly in the few pairs after them.

`Why Quality+ is there:` to compare the faster Quality with what was judged good in play, not as a better
picture. **To throw it out:** its value in `kV4EdgeKeys` / `kV4EdgesMax` and the config loader, its menu option,
its row in `pictures::kEdgeCost` and its nine `v4q_*` shaders only the library's `QualityPlus` uses (the library
page says which).

**Who gets what:**

- **V4 Hybrid:** a dropdown with every choice.
- **V4:** an on/off switch, On = Performance. The switch **Quality with V4** beside it (in the row's inspector;
  `framegen.v4_quality_unlock`, default off) gives plain V4 the dropdown as well.
- **What runs** is one function of the Motion version, the stored value and the unlock
  (`fghost::V4EdgesEffective()`): under plain V4 without the unlock a stored `quality` or `quality_plus` runs as
  Performance. The menu, the host, the status line, the capture and the cost figures all use it. The stored value
  is not rewritten: back on V4 Hybrid it runs again. Only an edit of the row writes it (the switch: `off` or
  `performance`).
- **fp16 games** (scRGB and other 16-bit float frames): the library has no learned blend there, so V4 Hybrid
  runs V4's rule. The host then runs Quality and Quality+ as Performance (`ResolveMotion()`), with or without
  the unlock. The menu and the cost picture still show the choice; the status line and the capture header read
  `edges=quality(off)`, and the capture's `setting v4Edges=` line says `performance`. Plain V4 with the unlock
  runs Quality on such a game too. NV12 / P010 frames are not generated at all.

`Why plain V4 gets the switch (2026-12-28):` in play, **plain V4 can look weird with Quality** (and so with
Quality+) in the current version: in fast camera turns ghosts in the figure's colours stand beside it. On the
same captured frames Off and Performance ghost too, but less, and Quality with V4 Hybrid is almost clean. `Why
they appear` (the library's finding): the motion does not depend on the blend; beside the figure one of the two
frames' samples lies on it, neither counts as sure, and V4's rule blend mixes both about half and half, where the
learned blend picks the scenery.

It is **not** the `framegen.quality` row (Quality / Performance), which sets how finely motion is calculated
and applies to every choice.

`Why one setting and not versions of their own:` the owner compared three implementations as separate test
versions (2026-12-27), kept two, and wanted them as part of V4 with Off / Performance / Quality. Off is V4
exactly as before, so nothing changes for anyone by itself.

- **Older builds** ignore the key and run plain V4. The 2026-12-28 builds before Quality+ load `quality_plus` as
  `off` (an unknown value).
- **The test builds** stored `motion_version` `v4e`, `v4e_h`, `v4e_m` (and `v4e_hybrid...`) and `v4e_eh`,
  `v4e_hybrid_eh`. They load as `v4` / `v4_hybrid` with `performance`, and with `quality` for the `_eh` ones
  (`fghost::FromTestBuildMotion()`). A game profile with its own plain `v4` under such a parent gets `off`
  written down at the start, so it does not inherit the parent's choice (`KeepPlainV4InChildren()`).
- **Where it cannot be created** (the size limit, or pipelines or buffers), V4 runs without it, then V3 as
  [below](#the-failure-path). The status line and the capture header then read `edges=quality(off)`.
- **A change takes effect at once.** V4 starts without a memory of earlier pairs, and the host releases the
  choice left (one GPU wait), so only the selected one holds buffers.
- **Host:** `Config::v4Edges`, bits 58-59 of the V3 word (`PackV3()`); `DropV4Ignored()` clears it without V4.
- **Cost picture:** the second part of V4's and V4 Hybrid's bar is what the chosen edge detection adds
  (`pictures::kEdgeCost`, [measured](#time-in-the-product)). Motion blur's own Motion version has no V4.

`Why another faster method is not in (tried 2026-12-28, taken back the same day; not today's Quality, which
keeps Quality+'s picture):` it kept the background cleaner and
cost less (V4 Hybrid at 1080p 2x: 1.74 against 2.27 ms), but it broke limbs and shadows that move by themselves
into hard blocks. In play that is more annoying than a soft blur, most of all at a low game frame rate, where
most shown frames are generated. Still images of the midpoint did not show it. The lesson: judge over several
points in time and in motion ([how to show a comparison](frame-generation-compare.md)).

## Advanced edge detection: measurements

2026-12-27 / 28, RX 7900 XTX (RADV), 1920x1080, flow scale 2. Times are GPU ms per real frame pair, back to back,
median of 3 alternating runs. **Absolute times compare only within one table** (other pairs, other runs).

### Cost by choice

V4 Hybrid, 1080p 2x, the hardest of the pairs, RX 7900 XTX, ms per real pair (the library's run,
`gpu/V4-EDGES.md` section 10):

| | Off | Performance | Quality | Quality+ |
|---|---|---|---|---|
| fast camera turn | 1.18 | 1.24 | 1.80 | 2.38 |
| still picture | 0.72 | 0.72 | 0.81 | 1.68 |

The tables below are from before Quality got faster: what they call Quality+ here ran as Quality then.

### Independent comparison

By neither implementation's author, V4 Hybrid (Consistency), four recordings set aside, each choice as its own
test build. "Dropped" is a third implementation that is not in the product; it had tuned one constant on these
recordings.

| | Off | Performance | Quality+ | dropped |
|---|---|---|---|---|
| Time, one difficult pair, 2x | 1.13 | 1.21 (+6 %) | 2.34 (+106 %) | 1.47 (+30 %) |
| Time, same pair, 4x | 1.91 | 1.99 (+4 %) | 3.23 (+69 %) | 2.28 (+19 %) |
| Character, blind by eye, 8 pairs, 0-10 | 6.2 | 7.0 | 7.1 | 7.1 |
| Surroundings, same | 4.1 | 4.2 | 4.5 | 3.9 |
| Error in the box around the character, 23 left-out real frames | 34.80 | 34.49 | 34.14 | 33.56 |
| Error in the rest of the picture | 35.41 | 35.22 | 35.01 | 35.85 |

### Extra memory of Quality and Quality+ over Off

About 18.2 MB at 1080p, 32.4 MB at 1440p, 72.8 MB at 2160p (the implementation's own figures; in the host,
1080p, the process held 17.4 MiB more). Performance takes V4's memory.

### Time in the product

2026-12-28, this integration's own run, which the cost picture's figures come from: the library's `fgtest --bench 60`,
8-bit, default settings, one pair of consecutive real frames from a fast camera turn in a game recording, median of 3
alternating rounds (spread at most 3 %). "Perf" is the **Quality** row on Performance (flow scale 4).

| | 1080p 2x | 1080p 4x | 1080p 2x Perf |
|---|---|---|---|
| V4, Off | 1.03 | 1.71 | 0.61 |
| V4, Performance | 1.08 | 1.76 | 0.62 |
| V4, Quality+ | 2.20 | 2.98 | 1.16 |
| V4 Hybrid, Off | 1.11 | 1.94 | 0.69 |
| V4 Hybrid, Performance | 1.16 | 2.00 | 0.69 |
| V4 Hybrid, Quality+ | 2.27 | 3.20 | 1.23 |

The V4 rows with Off agree with [Cost](#cost)'s (1.00, 1.61, 0.64; V4 Hybrid 1.08, 1.82, 0.73) to within 7 %. The
picture therefore adds what a choice costs over Off (`pictures::kEdgeCost`) to the figures it already had.
Quality's own figures there come from the library's run: 0.62 ms at 2x, 0.035 ms per further picture, 0.26 ms
on the Performance row. Quality+'s
cost depends on the pair: where its camera fit finds no usable motion, the later passes return early (on such a pair
it added 0.35 ms instead of 1.17).

## Cost

Measured 2026-12-22 on library `45d672f` (**`b7232b0` is unmeasured**), with its `fgtest --bench 60`, RX 7900 XTX (RADV), 8-bit, library default
settings, one real pair of consecutive frames from a game recording, scaled to each size. GPU time per real
frame pair in ms (one estimate plus the generated frames), median of 3 alternating rounds; spread between
rounds at most about 4 %. "Perf" is Performance quality (flow scale 4), the other columns are Quality.

| Motion version | 1280x960 2x | 1080p 2x | 1440p 2x | 1080p 4x | 1080p 2x Perf |
|---|---|---|---|---|---|
| V1 | 0.26 | 0.36 | 0.52 | 0.52 | - |
| V2 | 0.23 | 0.34 | 0.53 | 0.59 | - |
| V3 | 0.75 | 1.13 | 1.90 | 1.66 | 0.60 |
| V3 Hybrid | 0.80 | 1.20 | 2.04 | 1.88 | 0.67 |
| V3.5 | 0.97 | 1.48 | 2.32 | 2.02 | 0.82 |
| V3.5 Hybrid | 1.02 | 1.56 | 2.44 | 2.24 | 0.89 |
| V4 | 0.65 | 1.00 | 1.58 | 1.61 | 0.64 |
| V4 Hybrid | 0.70 | 1.08 | 1.69 | 1.82 | 0.73 |

So on Quality V4 costs about a third less than V3.5 at 2x (about 20 % less at 4x) and about 12-17 % less
than V3 at 2x; on Performance it is slightly dearer than V3. The earlier estimate from the driver compiler's
report (about 0.6 ms at 1080p, 2x) was too low: it is 1.00 ms.

Limits: the bench repeats the same pair, so V4's memory of the last pair is not exercised; 10-bit and Motion
blur were not measured.

## Config and mapping

`framegen.motion_version` accepts two more strings, **`v4`** and **`v4_hybrid`**. The one key of V4's own is
[`framegen.v4_edge_detection`](#advanced-edge-detection).
`motion_blur.motion_version` rejects them like any unknown string (it keeps `v1`).

| `motion_version` | variant | `fghost::Motion` | `Config::v3Blend` | `Config::v4` |
|---|---|---|---|---|
| `v4` | any | `V3` | 0 | true |
| `v4_hybrid` | fluidity / consistency (other: Fluidity) | `V3` | 1 / 2 | true |

`Config::v3Motion` is 0 for both. `ToLibrarySettings()` turns `Motion::V3` + `v4` into
`framegen::MotionVersion::V4`.

`Why no fifth Motion value:` `fghost::Motion` is packed into bits 28-29 of the main config word, and that
word has no free bit (bits 30 and 31 are taken). V4 reads V3's settings and follows V3's host rules (flow
scale from the Quality row, the V3 rows), so it is `Motion::V3` plus `Config::v4`, as V3 Hybrid and
[V3.5](frame-generation-v3-5.md) are `Motion::V3` plus a value. `v4` is bit 57 of the V3 word (`PackV3()`),
which is part of the applied key, so a switch among V3, V3.5, V4 and their Hybrids is always noticed.
Motion blur's own V3 (own settings on) clears it, like the blend.

Settings V4 reads: the blend, `v3Smear`, `v3OcclSoft`, `v3Unsure`, `v3SceneCut`, Static HUD protection,
Artifact safety's Off (`globalFallback`), flow scale (Quality 2, Performance 4), UI protection and Motion
blur. It ignores Motion guard, Colour-weighted matching and Detail from one frame.

The four values, as read from the library at `b7232b0` (from the source; their effect has not been tested by running):

- `v3SceneCut` and `v3Smear`, `v3OcclSoft`, `v3Unsure` all travel in `V3PC` (`framegen.cpp:2642`).
- Scene cut: `recordV4Estimate()` runs V3's `v3_hist` and `v3_decide` with it; the cut is `v3_decide.comp:78`.
- Occlusion softness and Unsure sensitivity: `v3_project.comp:69-70` (also 88, 103), in the `-DV4=1` build.
- Smear: `v3_synth.comp:559-571`. On the failed spots it means **less** than under V3: it acts only on clear
  failures (ramp from `V4_SM0` = 0.6). It also scales the length of V4's own blur along the position error
  (`v3_project.comp:153-169`): 0.35, the default, is the blur as designed, 0 is no blur, higher is longer (8 px at
  most).

With Expert settings off the four take their defaults, as under V3. Each is in the V3 word, so a change
applies live.

## Overlay

**V4** and **V4 Hybrid** follow V3.5 Hybrid in the list (`kMotionKeys` indices 7 and 8). With Expert
settings on, the group **Motion version 3 and 4** shows Smear, Occlusion softness, Unsure sensitivity and
Scene cut threshold. **Motion guard**, **Colour-weighted matching** and **Detail from one frame** are hidden
(`V4InForce()`), with Expert on or off, and so are the Motion search rows (no guard, so nothing reads them).
When Motion blur has its own V3, those rows act and show. The **Hybrid variant** row shows for `v4_hybrid`.
From the command line: `gamescopectl overlay_e2_set "framegen.motion_version 7"` (V4) / `8` (V4 Hybrid).

## Crosshair V2

Since `b7232b0`, with [Crosshair V2](frame-generation-ui-protection.md) and a box, V4 and V4 Hybrid hide
the pasted crosshair from their motion search by themselves (the library's pass `v4_ui`), whatever
`uiEstimateFill` says (the host leaves it off). The pixels of the crosshair and right beside it are filled from
their surroundings for the estimate only; the real crosshair is still pasted back as before.

`Why:` V4's motion search used to see the crosshair. On a smooth wall the crosshair is the only structure
there, so the wall around it could be taken as standing still, and V4's own blur could pick up the
crosshair's colours. Both were found by reading the code and never reproduced, and **the fix is untested on a
GPU**.

- Not in Whole screen V2, nor for any box whose work rectangle is higher than half the frame (while the camera
  stands still most of the picture would count as UI). Crosshair box sizes end at 20 %, so they always qualify.
- A crosshair stays unprotected until Crosshair V2 has confirmed it: its first 8 real frames, 2 when it comes
  back.
- The middle of a large solid piece of UI can stay in the estimate (the library fills from at most 4 flow pixels
  away).
- V1 to V3.5 are unchanged: their shaders are byte-identical to those of `45d672f` (the library's statement).
- With a box, V4's output is therefore no longer bit-identical to UI protection Off outside the box and the
  motion reach.

## Mouse warp

V4 and V4 Hybrid are the only versions [Mouse warp](frame-generation-mouse-warp.md) acts on.

## The failure path

This fallback has never been triggered on a GPU.

V3 (or V3 Hybrid, same blend, same settings) runs where V4 cannot:

- `ResolveMotion()`: `settingsError()` refuses V4 (the format's V4 shaders are not built, or the size limit)
  and the request becomes V3, which then gets V3's own checks. One warning (`V4 refused, running Motion
  version 3: <reason>`).
- `EnsureReady()`: `setSettings()` or `reconfigure()` fails on V4 (its pipelines, created on first use, or
  its buffers), and it is retried once as V3, with one error line.

`ToLibrarySettings()` sets the Motion guard, Colour-weighted matching and Detail from one frame to Off for a
V4 request (`fghost::DropV4Ignored()`); the stored config is not changed. `Why:` their rows are hidden
under V4, and the V3 fallback must not run on values nobody can see (the guard costs time and memory,
Detail from one frame also switches the Hybrid's blend off).

Nothing retries per frame; the next settings change asks for V4 again (and may hitch again if it fails again).

## Status text

| State | Status log line | Stats overlay line 1 | Capture header |
|---|---|---|---|
| V4 running | `motion=V4 edges=quality` | `V4 ...` | `motion_wanted=V4 motion_effective=V4 ... edges=quality` |
| asked, V3 running | `motion=V4(off) edges=quality` | `V4(off) ...` | `motion_wanted=V4 motion_effective=V3 fallback_v1=0 ... edges=quality` |
| edge detection not created | `motion=V4 edges=quality(off)` | `V4 ...` | `motion_wanted=V4 motion_effective=V4 ... edges=quality(off)` |

`edges=` is there whenever V4 is selected, `off` included, so captures can be told apart. The capture's
`setting v4Edges=` line records what the library ran.

With the Hybrid the blend is named too (`blend=Fluidity`, `V4 Hybrid Fluidity`; `(off)` when the nets do not
run: they exist for 8-bit and 10-bit only). The row's Status line adds `· V4(off)` while generating, or
`· edges=quality(off)`. The host log also has `Motion version V4, edges=...` / `V4 requested but not active`.
`g_uV4Active` is read from the library's settings in effect (`fghost::V4Active()`, `V4EdgesActive()`).
`fallback_v1` is 1 only when V1 runs.

## Build

This repo lists the library's shaders itself (`src/meson.build`):

- Mandatory (included without a probe): `v4_pyr`, `v4_code`, `v4_check`, `v4_coarse`, `v4_search`, `v4_tree`,
  `v4_cam`, `v4_edge`, `v4_keep`, `v4_ui`; `v3_occl_4`, `v3_fill_4`, `v3_project_4`, `v3_synth_4` (`-DV4=1`);
  `v3_synth_4b` (`-DV4=1 -DV3B=1`).
- Mandatory for [Mouse warp](frame-generation-mouse-warp.md): `v4_hold`, `v4_turnfit`, `v4_sure`, `v4_turn`
  (14 `v4_*` passes in all; `v4_turn.glsl` is only included).
- Mandatory for [Advanced edge detection](#advanced-edge-detection): `v4_coarse`, `v4_search`, `v4_tree`,
  `v4_keep` with `-DV4_EDGES_PERF=1` (`*_perf`); `v4q_cells`, `v4q_peaks`, `v4q_vote`, `v4q_fit`,
  `v4q_match`, `v4q_reg`, `v4q_pix`, `v4q_ev`, `v4q_final`; `v4f_cells`, `v4f_peaks`, `v4f_vote`, `v4f_fit`,
  `v4f_match`, `v4f_fine`, `v4f_pix`, `v4f_gather`, `v4f_step`, `v4f_final`, `v4f_project` (Quality's fast
  passes); `v3_fill`, `v3_project` with `-DV4=1 -DV4_EDGES_QUAL=1` (`*_4q`).
- Probed with `__has_include`: `v3_synth_4_rgb10`, `v3_synth_4_f16`, `v3_synth_4b_rgb10`. A missing one still
  builds: V4 is then refused in that format, or V4 Hybrid silently runs the rule blend in 10-bit. Likewise
  `v4_turn_rgb10` and `v4_turn_f16`: without one Mouse warp is inactive in that format.
- NV12 / P010 are not built, as for every other version.

## Memory

The library's figures at flow scale 2, device memory: 73.3 MiB at 1080p (V3's 56.0 + 17.3), 130.2 MiB at
1440p, 292.9 MiB at 4K. A version that was used earlier keeps its own buffers until frame generation is torn
down, or until [Advanced edge detection](#advanced-edge-detection) is changed, which releases them.

## Tests

`tests/test_framegen_v3.cpp` (mapping, bits 57-59, distinct words, `V4Label()`, `V4EdgesLabel()`,
`DropV4Ignored()`, the test builds' strings), `tests/test_config.cpp` (round trip, Motion blur rejects, the
test builds' profiles, inherited ones included), `tests/test_framegen_capture.cpp` (header, settings dump),
`tests/test_pictures.cpp` (cost picture),
`tests/test_fps_counter.cpp` (stats line). No automated test needs a GPU, so none covers V4 running or the
fallback to V3.

Row visibility is not tested: `PanelFrameGen.cpp` is not in the test binary.
