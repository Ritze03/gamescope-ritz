# Frame generation: V4 and V4 Hybrid

Part of [Frame generation](frame-generation.md). Two experimental, opt-in entries in the **Motion version**
list (added 2026-12-22; library pin `fb55f66` since 2026-12-28 (a new Quality for [Advanced edge detection](#advanced-edge-detection)), before it `6d15bd9` (the setting itself), before that `af3a318` since 2026-12-23 (Mouse warp: ground beside a held weapon), before it `44eed4c` (calibration kept, thin HUD text), before that `4d906cb` (one speed for the scenery), before that `8e68498` (Mouse warp next to walls), before that `03552d5` (Mouse warp fix), before that `597966c` (Mouse warp), before that `b7232b0`, before that `45d672f`). The default stays V1 and no stored config is moved to V4.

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

`framegen.v4_edge_detection`: `off` (default) / `performance` / `quality`, the row **Advanced edge
detection**, a dropdown directly below Motion version, shown while V4 or V4 Hybrid is selected,
with Expert settings on or off (2026-12-28, experimental). It applies to both alike and is the library's
`Settings::v4Edges` (the library's `gpu/V4-EDGES.md` has the design and the measurements).

For fast camera turns in third-person games, where V4 gives parts of the player's own figure the scenery's
motion: the head dissolves, outlines turn blocky.

- **Performance**: V4's search and memory changed so that what moves with the camera keeps its motion. The
  figure stays whole much more often. Little more GPU time, V4's memory.
- **Quality**: the camera is found as a rigid motion; from it follow what the background can do and what moves
  in front of it. The figure stays whole and the background around it is much cleaner. In a fast turn about
  1.6 times V4's GPU time at 2x (1.5 times at 4x; provisional, see [Time in the product](#time-in-the-product);
  1.15 times in a calm scene), and V4's state buffer is
  33.5 MB instead of 18.8 at 1080p (about 15 MB more). A format without its own synthesis build (none of the
  formats this repo builds) would run V4's synthesis.
- **Limits** (with either choice the very fastest turns still break up; Quality's full list is the library's
  `gpu/V4-EDGES.md`, "Quality 11"): in a very fast turn a hand, the far arm or a shin can still go with the
  background, above all in the first pair after a start or a cut; above about 400 px of the frame per pair
  arms and bag show patches; foliage that hardly matches came out 1.3 % worse than V4 in one recording.
  Measured on one graphics card and, for third person, on captures of one game.

It is **not** the `framegen.quality` row (Quality / Performance), which sets how finely motion is calculated
and applies to every choice.

`Why Quality was replaced (2026-12-28):` a later implementation won the comparison [below](#advanced-edge-detection-measurements):
much cleaner surroundings for less GPU time. Off and Performance did not change.

`Why one setting and not versions of their own:` the owner compared three implementations as separate test
versions (2026-12-27), kept two, and wanted them as part of V4 with Off / Performance / Quality. Off is V4
exactly as before, so nothing changes for anyone by itself.

- **Older builds** ignore the key and run plain V4.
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

## Advanced edge detection: measurements

2026-12-27 / 28, RX 7900 XTX (RADV), 1920x1080, flow scale 2. Times are GPU ms per real frame pair, back to back,
median of 3 alternating runs. **Absolute times compare only within one table** (other pairs, other runs).

### Independent comparison

By none of the implementations' authors: V4 Hybrid (Consistency), recordings nobody tuned on, judged blind by eye
at 12 moments (0-10); time on one difficult pair.

| | Off | Performance | Quality |
|---|---|---|---|
| Time, 2x | 1.10 | 1.18 (+7 %) | 1.75 (+59 %) |
| Time, 4x | 1.87 | 1.94 (+4 %) | 2.77 (+48 %) |
| Character, blind by eye | 7.9 | 8.2 | 8.3 |
| Surroundings, same | 4.9 | 5.0 | 6.5 |

### Earlier version of Quality

The first Quality (library `6d15bd9`: a search around the screen and one around the camera, an arbiter per flow
pixel), replaced the same day. Kept so that the comparison is not lost.

| | Off | earlier Quality | Quality |
|---|---|---|---|
| Time, 2x / 4x, independent comparison | 1.10 / 1.87 | 2.30 / 3.17 | 1.75 / 2.77 |
| Character / surroundings, independent comparison | 7.9 / 4.9 | 8.2 / 5.0 | 8.3 / 6.5 |
| First round: character / surroundings, 8 pairs | 6.2 / 4.1 | 7.1 / 4.5 | not judged |
| State buffer at 1080p | 18.8 MB | +18.2 MB | +14.7 MB |
| V4: 1080p 2x / 4x / 2x Perf, [in the product](#time-in-the-product) | 1.03 / 1.71 / 0.61 | 2.20 / 2.98 / 1.16 | 1.68 / 2.61 / not measured (provisional) |
| V4 Hybrid: same | 1.11 / 1.94 / 0.69 | 2.27 / 3.20 / 1.23 | 1.76 / 2.84 / not measured (provisional) |

### Extra memory of Quality over Off

V4's state buffer is larger: 33.5 MB in place of 18.8 at 1080p (flow scale 2), 131.7 in place of 73.1 at flow scale
1, 8.9 in place of 5.2 at 4 (the library's figures; in the host, 1080p, the process held 14.1 MiB more). Performance
takes V4's memory.

### Time in the product

2026-12-28, this integration's own run, which the cost picture's figures for Off and Performance come from: the
library's `fgtest --bench 60`, 8-bit, default settings, one pair of consecutive real frames from a fast camera turn in a
game recording, median of 3 alternating rounds (spread at most 3 %). "Perf" is the **Quality** row on Performance (flow
scale 4). **The Quality rows are provisional**: they are the Off row plus what Quality cost over Off for V4 Hybrid in the
independent comparison (+0.65 ms at 2x, +0.90 ms at 4x, one hard pair), used for V4 too; 2x Perf was not measured. They
are to be replaced by a run of the same kind as the other rows.

| | 1080p 2x | 1080p 4x | 1080p 2x Perf |
|---|---|---|---|
| V4, Off | 1.03 | 1.71 | 0.61 |
| V4, Performance | 1.08 | 1.76 | 0.62 |
| V4, Quality (provisional) | 1.68 | 2.61 | not measured |
| V4 Hybrid, Off | 1.11 | 1.94 | 0.69 |
| V4 Hybrid, Performance | 1.16 | 2.00 | 0.69 |
| V4 Hybrid, Quality (provisional) | 1.76 | 2.84 | not measured |

The V4 rows with Off agree with [Cost](#cost)'s (1.00, 1.61, 0.64; V4 Hybrid 1.08, 1.82, 0.73) to within 7 %. The
picture therefore adds what a choice costs over Off (`pictures::kEdgeCost`) to the figures it already had; a figure
that was not measured is shown as "not measured" (Quality with the **Quality** row on Performance). Quality's cost
depends on the pair: where hardly anything moves it finds no camera to look for and most of its passes return early
(the library's figure for a calm scene: 1.15 times V4).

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
  `v4_keep` with `-DV4_EDGES_PERF=1` (`*_perf`); `v4_coarse`, `v4_search`, `v4_tree`, `v4_keep`, `v4_edge`,
  `v4q_cam`, `v4q_vote`, `v4q_pts`, `v4q_rans`, `v4q_rig`, `v4q_line`, `v4q_plane`, `v4q_back`, `v4q_two`,
  `v4q_splat` with `-DV4_EDGES_QUAL=1` (`*_q`); `v3_fill`, `v3_project`, `v3_synth` with
  `-DV4=1 -DV4_EDGES_QUAL=1` (`*_4q`) and `v3_synth` with `-DV3B=1` on top (`v3_synth_4qb`).
- Probed with `__has_include`: `v3_synth_4_rgb10`, `v3_synth_4_f16`, `v3_synth_4b_rgb10`, and Quality's
  `v3_synth_4q_rgb10`, `v3_synth_4q_f16`, `v3_synth_4qb_rgb10`. A missing one still builds: V4 is then refused in that
  format, or V4 Hybrid silently runs the rule blend in 10-bit, or Quality runs V4's synthesis there. Likewise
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
