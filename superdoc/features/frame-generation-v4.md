# Frame generation: V4.0 and V4.0 Hybrid

Part of [Frame generation](frame-generation.md). Two experimental, opt-in entries in the **Motion version**
list (added 2026-12-22; library pin `af3a318` since 2026-12-23 (Mouse warp: ground beside a held weapon), before it `44eed4c` (calibration kept, thin HUD text), before that `4d906cb` (one speed for the scenery), before that `8e68498` (Mouse warp next to walls), before that `03552d5` (Mouse warp fix), before that `597966c` (Mouse warp), before that `b7232b0`, before that `45d672f`). The default stays V1 and no stored config is moved to V4.

- **V4.0**: the library's `MotionVersion::V4`: V3's frame with a new motion search. A motion version of its
  own in the library, not V3 with a flag.
- **V4.0 Hybrid**: V4.0 plus V3 Hybrid's learned blend (`framegen.v3_hybrid_variant`: Fluidity or
  Consistency). The nets were trained on V3.5's motion.

**State (2026-12-22): runs on a GPU, still experimental.** Its cost is measured ([Cost](#cost)) and it has been
used in play. Picture quality was judged only by eye, by one person, in play; there is no quality figure.
In real use, about 1,800 status-log lines of V4.0 Hybrid (1280x960, 8-bit, about 2.5 hours) show no fallback to
V3 and no GPU error logged.

All of the above was run on `45d672f`. **`b7232b0`, the crosshair fix ([below](#crosshair-v2)) and the Smear
change, has not run on a GPU**: it was built here and nothing more.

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
| V4.0 | 0.65 | 1.00 | 1.58 | 1.61 | 0.64 |
| V4.0 Hybrid | 0.70 | 1.08 | 1.69 | 1.82 | 0.73 |

So on Quality V4.0 costs about a third less than V3.5 at 2x (about 20 % less at 4x) and about 12-17 % less
than V3 at 2x; on Performance it is slightly dearer than V3. The earlier estimate from the driver compiler's
report (about 0.6 ms at 1080p, 2x) was too low: it is 1.00 ms.

Limits: the bench repeats the same pair, so V4's memory of the last pair is not exercised; 10-bit and Motion
blur were not measured.

## Config and mapping

`framegen.motion_version` accepts two more strings, **`v4`** and **`v4_hybrid`**. No new key.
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
which is part of the applied key, so a switch among V3, V3.5, V4.0 and their Hybrids is always noticed.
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

**V4.0** and **V4.0 Hybrid** follow V3.5 Hybrid in the list (`kMotionKeys` indices 7 and 8). With Expert
settings on, the group **Motion version 3 and 4** shows Smear, Occlusion softness, Unsure sensitivity and
Scene cut threshold. **Motion guard**, **Colour-weighted matching** and **Detail from one frame** are hidden
(`V4InForce()`), with Expert on or off, and so are the Motion search rows (no guard, so nothing reads them).
When Motion blur has its own V3, those rows act and show. The **Hybrid variant** row shows for `v4_hybrid`.
From the command line: `gamescopectl overlay_e2_set "framegen.motion_version 7"` (V4.0) / `8` (V4.0 Hybrid).

## Crosshair V2

Since `b7232b0`, with [Crosshair V2](frame-generation-ui-protection.md) and a box, V4.0 and V4.0 Hybrid hide
the pasted crosshair from their motion search by themselves (the library's pass `v4_ui`), whatever
`uiEstimateFill` says (the host leaves it off). The pixels of the crosshair and right beside it are filled from
their surroundings for the estimate only; the real crosshair is still pasted back as before.

`Why:` V4.0's motion search used to see the crosshair. On a smooth wall the crosshair is the only structure
there, so the wall around it could be taken as standing still, and V4.0's own blur could pick up the
crosshair's colours. Both were found by reading the code and never reproduced, and **the fix is untested on a
GPU**.

- Not in Whole screen V2, nor for any box whose work rectangle is higher than half the frame (while the camera
  stands still most of the picture would count as UI). Crosshair box sizes end at 20 %, so they always qualify.
- A crosshair stays unprotected until Crosshair V2 has confirmed it: its first 8 real frames, 2 when it comes
  back.
- The middle of a large solid piece of UI can stay in the estimate (the library fills from at most 4 flow pixels
  away).
- V1 to V3.5 are unchanged: their shaders are byte-identical to those of `45d672f` (the library's statement).
- With a box, V4.0's output is therefore no longer bit-identical to UI protection Off outside the box and the
  motion reach.

## Mouse warp

V4.0 and V4.0 Hybrid are the only versions [Mouse warp](frame-generation-mouse-warp.md) acts on.

## The failure path

This fallback has never been triggered on a GPU.

V3 (or V3 Hybrid, same blend, same settings) runs where V4 cannot:

- `ResolveMotion()`: `settingsError()` refuses V4 (the format's V4 shaders are not built, or the size limit)
  and the request becomes V3, which then gets V3's own checks. One warning (`V4.0 refused, running Motion
  version 3: <reason>`).
- `EnsureReady()`: `setSettings()` or `reconfigure()` fails on V4 (its pipelines, created on first use, or
  its buffers), and it is retried once as V3, with one error line.

`ToLibrarySettings()` sets the Motion guard, Colour-weighted matching and Detail from one frame to Off for a
V4.0 request (`fghost::DropV4Ignored()`); the stored config is not changed. `Why:` their rows are hidden
under V4.0, and the V3 fallback must not run on values nobody can see (the guard costs time and memory,
Detail from one frame also switches the Hybrid's blend off).

Nothing retries per frame; the next settings change asks for V4 again (and may hitch again if it fails again).

## Status text

| State | Status log line | Stats overlay line 1 | Capture header |
|---|---|---|---|
| V4.0 running | `motion=V4.0` | `V4.0 ...` | `motion_wanted=V4 motion_effective=V4` |
| asked, V3 running | `motion=V4.0(off)` | `V4.0(off) ...` | `motion_wanted=V4 motion_effective=V3 fallback_v1=0` |

With the Hybrid the blend is named too (`blend=Fluidity`, `V4.0 Hybrid Fluidity`; `(off)` when the nets do not
run: they exist for 8-bit and 10-bit only). The row's Status line adds `· V4.0(off)` while generating. The
host log also has `Motion version V4.0` / `V4.0 requested but not active`. `g_bV4Active` is read from the
library's settings in effect (`fghost::V4Active()`). `fallback_v1` is 1 only when V1 runs.

## Build

This repo lists the library's shaders itself (`src/meson.build`):

- Mandatory (included without a probe): `v4_pyr`, `v4_code`, `v4_check`, `v4_coarse`, `v4_search`, `v4_tree`,
  `v4_cam`, `v4_edge`, `v4_keep`, `v4_ui`; `v3_occl_4`, `v3_fill_4`, `v3_project_4`, `v3_synth_4` (`-DV4=1`);
  `v3_synth_4b` (`-DV4=1 -DV3B=1`).
- Mandatory for [Mouse warp](frame-generation-mouse-warp.md): `v4_hold`, `v4_turnfit`, `v4_sure`, `v4_turn`
  (14 `v4_*` passes in all; `v4_turn.glsl` is only included).
- Probed with `__has_include`: `v3_synth_4_rgb10`, `v3_synth_4_f16`, `v3_synth_4b_rgb10`. A missing one still
  builds: V4 is then refused in that format, or V4.0 Hybrid silently runs the rule blend in 10-bit. Likewise
  `v4_turn_rgb10` and `v4_turn_f16`: without one Mouse warp is inactive in that format.
- NV12 / P010 are not built, as for every other version.

## Memory

The library's figures at flow scale 2, device memory: 73.3 MiB at 1080p (V3's 56.0 + 17.3), 130.2 MiB at
1440p, 292.9 MiB at 4K. A version that was used earlier keeps its own buffers until frame generation is torn
down.

## Tests

`tests/test_framegen_v3.cpp` (mapping, bit 57, distinct words, `V4Label()`,
`DropV4Ignored()`), `tests/test_config.cpp` (round
trip, Motion blur rejects), `tests/test_framegen_capture.cpp` (header, settings dump),
`tests/test_fps_counter.cpp` (stats line). No automated test needs a GPU, so none covers V4 running or the
fallback to V3.

Row visibility is not tested: `PanelFrameGen.cpp` is not in the test binary.
