# The live game picture in the menu

The running game as a texture inside the settings overlay: without the menu, the HUD, the crosshair, the
blur and the darkening, before the scaling to the screen, and both without and with the Shaders effects
(2026-12-24, sharp and smooth since 2026-12-25). API and examples in
[THEME-API.md](../ui/THEME-API.md) section 9; `src/Overlay/LiveView.h`.

## What there is

| Picture | Holds | Size |
|---|---|---|
| whole | the frame, each pixel the exact mean of the game pixels under it | as large as the largest drawing that asks for it, at most 1600 x 1000, never more than the game has |
| region, up to 4 by name | any part of the frame, whole game pixels, one to one (or averaged down) | the same limit |
| frames, two strips of 6 | successive frames with the time of each: what the **game** drew, and what was **shown** (with effects and with the frames Frame generation made, marked `bMade`) | at most 480 x 300 |

It is the picture **before upscaling**, so FSR/NIS are not in it (for that, see [peek.md](peek.md)). ReShade
effects and generated frames are part of "before", as they come earlier in the frame.

**A comparison isolates one setting.** `LiveView_Compare( effect )`, called every frame, makes "before" the
picture with every effect that is on **except that one**, and "after" stays what the game is really shown
with. The Shaders picture does this for the selected effect ("Without Bloom" / "With Bloom"); with nothing
selected it compares with no effect at all, and an effect that is off has no second half ("Bloom is off":
the game as it is, so that the switch visibly does something). `Why:` the owner: against the raw picture
the left half "basically tells the user nothing". A ReShade file is in both halves, it has no row to select.
It is a second run of the same pre-pass (`record_menu_effects()` over `record_effects()` in
`src/rendervulkan.cpp`) with an output and an **adaptation history of its own**, because the adaptive
effects measure what the others left them. It only runs when a new picture is due, and its image is given
back when no picture is asked for. The two rows of frames of Frame generation use the same run, so that
both show the effects.

## How it works

- **Where:** `LiveView_Record()` (`src/Overlay/LiveView.cpp`), called in `vulkan_composite()` after the
  effects pass and before zoom, scaling and blur; `vulkan_live_copy()` in `src/rendervulkan.cpp` is one
  dispatch of `cs_fg_crop.comp`, the shader of the UI-protection box.
- **Straight from the composite to the menu, on the graphics card.** Each picture has two images: the overlay
  draws one, the composites that follow write the other, the next overlay frame turns them round. An overlay frame is
  made only when the last one is finished, and its draw waits for the newest composite, so nothing is added
  that waits. The frame strips have more images than they show: composites go on writing while the menu's
  draw is not finished (2026-12-26).
  `Why` not the copy through the CPU of the first version: ImGui's texture upload waited for the whole
  graphics queue at every change (`vkQueueWaitIdle` in its Vulkan backend, in use until 2026-12-26), which held it to
  ten small pictures a second. `Why` not the game's own texture: its buffer belongs to the game, and sharing it with
  the overlay's queue would need synchronisation on every game frame.
- **Rate:** the game's own, at most one picture per 13 ms. That gives every paint at 60 Hz and every n-th
  one above it (120: 60, 144: 72, 240: 60), so the steps stay even; a plain "60 a second" would stutter at
  144 Hz. A game frame that is already in the picture is not copied again, unless an effect is on.
- **When:** only while a call is made every frame; the request lapses after 0.25 s, the memory goes back
  after 10 s, both counted in painted time only (`live::PaintClock`). `Why`: over a paused game nothing is
  painted, and with real time the picture went blank at the first mouse move after a pause. While the menu is
  closed the cost is one comparison per composite.
- **A still game** gets no new frames, so the overlay asks for another paint until the picture is up to date
  (`LiveView_WantsFrame()`), and once more when the effects have changed; then it stops, also with an effect on.
- **Direct scanout** is off while a picture is wanted (`LiveView_Wanted()` in the DRM, Wayland and OpenVR
  backends), as the copy is part of the composite.
- **HDR and video formats** (since 2026-12-25) are converted to SDR in the copy: PQ/BT.2020 and scRGB with 203
  nits as white, nothing changed below three quarters of it, highlights above rolled off with their hue kept.
  It is a preview, not gamescope's own tone mapping. The Shaders effects do not run on such games, so before
  and after are the same. Video formats go through the sampler gamescope shows them with.
- Screenshots and DRM's partial composite are skipped. While a picture is wanted, the pre-emptively
  upscaled copy of a frame is not used (`paint_window_commit()`): the effects are already in it, and a
  paused game would never bring a raw frame.
- The arithmetic is in `LiveViewMath.h`, tested by `tests/test_live_view.cpp`.

## States

`LivePicture::eStatus`:

| State | Means | Draw |
|---|---|---|
| `Live` | what the game shows now, also if the game itself stands still | the picture |
| `Starting` | just asked for; normally one paint | the plain ground |
| `Still` | the game gives no picture at the moment, this is its last one | the picture, and say so |
| `Nothing` | no picture can be made here (no graphics memory for one) | `pszReason` |

An old picture from before the menu was closed stays readable during `Starting` (`Has()`).

## Cost

Measured 2026-12-25 with `ritz_live_view_log 1` (a line per second in the log: copies, GPU and CPU time,
memory) on a Radeon RX 7900 XTX (RADV), per picture, i.e. at most 75 times a second:

| | 1080p game, 508 x 286 | 4K game, 1016 x 572 |
|---|---|---|
| whole picture, GPU | 0.015 ms | 0.07 ms |
| with an effect on (before and after) | 0.03 ms | 0.14 ms |
| six effects on, one of them selected (second pre-pass) | 0.17 ms | 0.51 ms |
| whole, 3 regions and both strips, effects on | 0.06 ms | 0.25 ms |
| CPU, recording | 0.01 to 0.02 ms | the same |
| memory, whole picture (with effects) | 1.3 MiB (2.5) | 5 MiB (10) |

Two texels per axis are read with one linear sample placed by their weights; that is what brought a 4K frame
from 0.19 to 0.07 ms.

## Checked

2026-12-25: a moving SDR game at 1080p and 4K, a still one, PQ and scRGB swapchains with patches of known
brightness (exact below the roll-off), Frame generation on, and the validation layer with synchronisation
checks (nothing that is not reported without a picture too). NV12 only with an image made inside gamescope, not
with a real client; DRM and OpenVR not run.
