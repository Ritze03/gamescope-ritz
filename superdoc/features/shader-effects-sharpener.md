# Shader effects: Sharpener

The Shaders effect `image.shaders.sharpener` (2026-12-24): anti-aliasing, sharpening and
texture detail in one. Part of [shader-effects](shader-effects.md).

The user's request, verbatim: *"implement a really good FSR grade style sharpener. Write it
custom. It should handle anti-aliasing, while increasing sharpness and adding detail. It
should be properly configurable and land in the "Shaders" tab."*

## Where the code is

| Piece | File |
|---|---|
| Scalar maths, shared by GLSL and the unit tests | `src/shaders/effects_sharpen.h` |
| Pass 1: find and measure stair-steps | `src/shaders/cs_effects_sharp_edges.comp` |
| Pass 2: resolve the colour, sharpen | `sharpener_pixel()` in `src/shaders/cs_effects_layer0.comp` |
| Recording, `effectsSharp` buffer, uniforms (`u_sh*`) | `vulkan_composite()` and `EffectsPushData_t`, `src/rendervulkan.cpp` |
| Row, exclusion with Pre-Sharpen | `src/Overlay/PanelShaders.cpp` |
| Config `reshade.sharpener.*` | `ReshadeSharpenerSettings`, `src/Config/ConfigSchema.h` |
| Tests | `tests/test_effects_sharpen.cpp`, round-trip in `tests/test_config.cpp` |

It is the first effect applied: on the game's raw picture, before `grade()`, Bloom and the
adaptive effects, and before scaling. `Why:` the grain and contrast tests are in code values
of the game's own picture; after Shadow Control the same grain would look like texture.
Generated frames are sharpened like real ones.

## Settings (all 0..1)

| Setting | Default | Meaning |
|---|---|---|
| `strength` | 0.5 | Sharpening. 0 leaves only the anti-aliasing. |
| `antialiasing` | 1.0 | Share of the measured edge coverage that is blended in. 0 skips the search. |
| `detail` | 0.5 | Extra lift for fine and mid-scale texture, scaled by Strength. |
| `halo_protection` | 0.8 | 1 = never past the neighbours at an outline. |
| `noise_protection` | 0.5 | How much film grain is left out. |

Off by default; off records no dispatch and allocates nothing.

## Algorithm

**1. Stair-steps (pass 1).** For each pixel with a hard step to a neighbour (in whichever
colour channel it is strongest, so red on black counts), walk along the edge both ways, up
to 28 pixels, two per `textureGather`, until it steps to the next row. The two ends say
which straight line the staircase stands for, and `es_coverage()` gives the exact area of
this pixel on the far side of that line. Three tests keep texture and text out:
- *Continuation:* an end counts only if the edge goes on in the next row. A corner does not.
- *Hardness:* if the values keep changing on either side of the step, the game has already
  smoothed the edge.
- *Shape:* up at one end and down at the other is a slanted edge. The same way at both ends,
  or one end only, is trusted from 6 to 14 pixels length on (a gentle curve), not below
  (a serif, a pixel-art bump).

**2. What pass 1 writes** is not a colour but the anti-aliased luma, how much of the two
neighbours to blend in, and `jag`, "a smoothed step". `Why:` no colour goes through an
8-bit buffer, so a 10-bit game keeps its bits, and pass 2 sharpens from a neighbourhood
that is already smooth. The blend is on squared values, close to linear light, because that
is how a half-covered pixel looks.

**3. Sharpening (pass 2)**, luma only, from the 5x5 around the pixel: two bands (pixel minus
3x3 blur, 3x3 minus 5x5 blur). Both are switched off by `jag`, so a removed step is never
sharpened back. The detail part is also faded out where the 5x5 contrast is that of an
outline (18..55 %).

**4. Bounds.** The result may use the room inside the 3x3 range, and go past it only by the
pixel's *two-sided prominence*: how far it stands out from **both** of two opposite
neighbours. A ridge or a peak of a texture does; the foot of an edge does not, since its
outer neighbour is level with it. That is what separates lifted texture from a halo. The
limit is smooth, never reaches white, and keeps 40 % of a dark pixel's value.

**5. Grain.** Grain has no correlation between neighbours, a surface has. The lag-1
autocorrelation of the 5x5 (40 pairs) together with its loudness decides how far the
sharpening is turned down. A quiet texture that really is random per pixel is treated as grain.

**6. Colour.** The luma change is one factor for all three channels, so the hue stays.

**Known ideas it builds on:** morphological anti-aliasing (edge runs to coverage), local
min/max limiting (contrast-adaptive sharpeners), the unsharp mask and band splits. No code
of RCAS, CAS, NIS, SMAA or FXAA is used.

## Numbers

Radeon RX 7900 XTX, 2026-12-24, the real shaders on synthetic pictures. RCAS and NIS are set
to the same texture gain (fabric 1.5x) as the Sharpener's defaults. The truth is the same scene
supersampled 8x8.

| | off | Sharpener | RCAS (con 0.8) | NIS (0.5) |
|---|---|---|---|---|
| Shallow edges, error to the truth (%) | 17.2 | **4.2** | 19.8 | 17.2 |
| Thin lines, error to the truth (%) | 13.4 | **8.6** | 16.0 | 16.6 |
| Rim at hard edges, mean (codes of 255) | 0 | **0.04** | 2.5 | 0.06 |
| Grain of 3 codes, gain | 1 | **1.30** | 2.63 | 1.32 |
| Colour shift in foliage, 95th percentile (%) | 0 | **2.5** | 21 | 18 |
| Pixels clipped to black or white | 0 | 0 | 0 | 3496 |
| Frame-to-frame jump, edges in a slow pan (codes) | 3.9 | **1.2** | 4.5 | 3.9 |
| Frame-to-frame jump, 3D scene in a slow pan | 5.6 | 8.0 | 10.1 | 12.0 |

A smooth gradient is unchanged to the bit.

**GPU time** of the whole pre-pass, `effects_timing` in a live session (moving picture):

| | 1080p | 1440p | 4K |
|---|---|---|---|
| Sharpener | 0.15 ms | 0.22 ms | 0.46 ms |
| Pre-Sharpen (RCAS), for comparison | 0.05 ms | 0.07 ms | 0.10 ms |

The edge search costs more the more edges there are: a 1440p picture of nothing but leaves
takes 0.27 ms. With the Sharpener off, the other effects cost under 0.001 ms more than before.

## Limits

- **Not sharper on already soft edges than NIS**: NIS steepens a blurred edge 1.66x, this
  1.27x. It costs about three times as much as RCAS.
- **Thin mid-contrast lines** (mortar, seams) are lifted about as far as RCAS does (19 codes
  at the 99.9th percentile against 18).
- **Aliased texture still shimmers**: only edges are anti-aliased, so sharpening a surface
  that flickers in the game makes it flicker more, though less than RCAS or NIS.
- **Hard-edged text and pixel art** are smoothed on their slanted strokes. Lower
  Anti-aliasing there. Ordinary smooth text is not touched by it (0.5 codes).
- An edge flatter than 1:28 is only partly smoothed.
- **SDR only**, like the whole pre-pass ([pipeline](shader-effects-pipeline.md)): on scRGB
  and PQ it is skipped and the row is greyed. The thresholds are in encoded SDR values and
  would be wrong there.
- Run live on 2026-12-24 without a crash or a changed flat colour: frame generation (V1,
  V4, V4 Hybrid), motion blur, each other effect, FSR, NIS and linear upscaling, output
  sizes from 640x360 to 3840x2160 while being switched, and a 10-bit swapchain (the
  screenshot is 8-bit, so the extra bits themselves were not measured). The validation
  layer reports only what it also reports without the Sharpener.
- Not tested: GPUs other than the one above, a real game.

## With the other sharpeners

- **Pre-Sharpen** (RCAS, same place): mutually exclusive, turning one on turns the other off;
  with both in a hand-edited config the Sharpener wins.
- **FSR / NIS** ([scaling-filters](scaling-filters.md)) sharpen again after scaling. They are not
  changed behind the user's back; the row shows the status "FSR sharpens too" / "NIS sharpens
  too" while it is on, and its help says to turn their Sharpness to 0 %. At 0 % RCAS
  still sharpens at a quarter of its strength.

## Testing it

The unit tests check the coverage area, the bounds, the grain gate and that every Strength step
does something. For pictures, show a still image in a private nested session and set values with
`gamescopectl overlay_e2_set "image.shaders.sharpener.strength 0.5"`; `effects_timing` prints the
GPU time. The shader is deterministic: a standalone compute run of the same SPIR-V and a live
screenshot were identical to the bit.
