# How the overlays are drawn

The HUD with the crosshair, the messages and the menu are ImGui frames. Since 2026-12-26 a **compute shader** draws
them, on the queue the composites run on. ImGui's Vulkan backend and with it every use of the graphics queue by an
overlay are gone. When an overlay is drawn and which picture a paint shows is on another page:
[fps-display](fps-display.md#drawing-off-the-paints-path-2026-12-22).

| Part | What it does |
| --- | --- |
| `src/Overlay/OverlayRaster.{h,cpp}` | ImGui's draw data → triangles, and for each tile of 16x16 pixels the ones that touch it, in drawing order. CPU only, no Vulkan |
| `src/shaders/cs_overlay.comp` | per pixel: which of the tile's triangles cover it, their colour and texture, blended one after the other, written once |
| `src/Overlay/OverlaySurface.{h,cpp}` | the ImGui renderer: font textures, one buffer for uploads and triangles, one submission per picture |
| `src/shaders/pane_fx.h`, `src/Overlay/PaneFx.{h,cpp}` | the effects in the menu's pictures, a second variant of the same shader (specialization constant), made on a thread when first needed |

## Why not the graphics queue

`Why:` the user, 2026-12-26: *"The HUD is still causing hickups"*, *"Only disabling the HUD fixes it"*. The paints
themselves were on time; their pictures were shown late.

1. The game keeps the graphics queue busy for a whole frame, 15-20 ms on a full card. A draw of ours on it waits behind
   that, however small it is.
2. The kernel notes, for every buffer a submission **may** use, that the submission writes to it. RADV hands over the
   list of all buffers of the device with every submission, so also our output images, which the HUD's draw never touched.
3. The host shows our window directly (direct scanout). Without explicit sync the kernel takes from the buffer what
   the flip has to wait for: all of these notes. A finished picture so waited for the game's frame.

One HUD draw a second was therefore one hitch a second, a message or the open menu one after the other. Hashing the
HUD, two textures and semaphores of our own could not help: nobody here waited, the kernel did.

Shown with an empty job on the graphics queue every 300 ms and the HUD off: the same late pictures.

Measured on a real 280 Hz screen, tearing on, in a game at 50-60 fps and 100 % card, with Frame generation to 311 pictures a
second. Stretches of 20 s, six per build with the HUD, two or three with a message and with the menu. Delay is from handing the
picture to the host until it is shown (`wp_presentation`):

| | Shown per second, old → new | Longest delay | Pictures more than 8 ms later than usual, per minute |
| --- | --- | --- | --- |
| nothing on screen | 311 → 311 | 3-5 ms → 2-4 | 0 → 0 |
| HUD, about one change a second | 307 → 310 | **20-24 → 3-6** | **40-75 → 0** |
| a message | 126 → 308 | 22 → 3-4 | 2930-2990 → 0 |
| the menu | 172-201 → 294 | 16 → 3-4 | 2380-2930 → 0 |

Without tearing (a synthetic load): longest delay with the HUD 18-21 → 11 ms, the same as without it.

### Rejected

- **Marking the output images as the window system's** (`wsi_memory_allocate_info`), which takes them off the
  list: that is what caused a GPU page fault in the past ([backend-wayland](backend-wayland.md)).
- **Explicit sync with the host**: with it the flip would look at our own fence only. It helps only where the desktop
  offers it, and some have it switched off because of GPU hangs.
- **A second Vulkan device, or a helper process**: a device in the same process shares its address space and its
  buffer list; a process of its own means sharing every texture, for three small pictures.
- **Drawing just after a game frame began or ended**: the queue is never empty on a full card.
- **ImGui's backend on the compute queue**: it needs a graphics pipeline, which that queue does not have.

## The same picture as before

The result is meant to equal what the graphics card's fixed hardware drew, measured on an RX 7900 XTX by drawing the
recorded frames both ways:

- **Coverage** is exact: corners rounded to 1/256 pixel as the hardware does, whole-number edges, the top-left rule.
- **Blending** is exact for 8 bits: the hardware cuts the incoming colour to 11 significant bits and rounds the stored one
  to 12; the shader does the same (129 of 16.7 million cases differ by 1). For the 16-bit texture of an Inverted HUD
  with crosshair the plain arithmetic is.
- **HUD and crosshair**: 99 recorded pictures, all styles, fonts and colour modes: not one pixel differs. In the 16-bit
  texture 18 pixels of 9 pictures differ, by 1 of 65535.
- **Messages**: 69 recorded pictures of all four kinds: 1 to 91 pixels of a picture differ, by 1 of 255.
- **The menu**: on most pages 0.01 to 0.03 % of the pixels differ, by 1 of 255; on the Log page, nearly all text, 0.55 %,
  by up to 2.
- **Zoomed game pictures in the menu**: single pixels differ by more, up to 24 of 255 with a test pattern as the game.

Two causes, found by sorting the differing pixels by what covers them:

- **Text.** Its rows sit exactly on a 1/256 step of the texture's filter. The filter cuts, and the hardware's own interpolation
  is off by a hair there, so it takes step k-1 where the shader takes k. In messages that is 91 % of the differing pixels, in
  the menu nearly all; the rest are soft edges.
- **Pictures with hard pixels** (the nearest filter, only in zoomed ones). Where a sample point is exactly between two game
  pixels each way takes another neighbour. A real game can differ by more than the test pattern did, along one line of screen
  pixels at the edge of an enlarged one.

`Why` left so: it cannot be seen, and copying the hardware's interpolation would need its undocumented fixed-point format.

Another vendor's blending may differ in the last bit; it is not visible either way.

## Costs

On an RX 7900 XTX and a desktop CPU of 2020, per draw:

| | Shapes | CPU | GPU (before) |
| --- | --- | --- | --- |
| HUD, number | 2-30 | 5 µs | 18-37 µs (9) |
| HUD, panel with every module | 1150 | 60 µs | 48 µs (14) |
| The menu, a full page at 1080p | 3000-8000 | 0.45-0.85 ms, single ones 2.3 | 0.1-0.14 ms (0.05) |
| The same beside a game that fills card and CPU | 4000-5500 | 0.85-1.2 ms, single ones 3.0 | 0.07-0.1 ms |
| A full page at 4K, quiet machine | | 0.9-1.25 ms, single ones 3.6 | |

The GPU times are on an otherwise idle card. The menu's CPU time, on the paint thread, is the price of the compute shader
(ImGui's backend needed less there and more on the card). Hence:

- **An open menu is only drawn when something on it changed** (since 2026-12-26), as the HUD is: `BuildPicture()` in
  `SettingsOverlay.cpp` compares `raster::HashDrawData()` with the picture before. ImGui's frame is still made at the menu's
  own pace, so a hover, the caret, an animation or a graph is seen at once.
- **What counts as a change**: anything in the draw data (shapes, colours and with them the effects' parameters, clip
  rectangles, samplers, which image a picture shows), a font texture that waits for its upload (`raster::TexturesWait()`), and a
  surface without a picture (`OverlaySurface::Empty()`: opened again, or a new size). The "loaded" animation is always drawn.
- **A live picture counts by its image's name.** Its two images are written in turn and the strips' in a ring, so a new picture
  is always in another image than the menu frame before drew (`LiveView.cpp`). Whoever adds a texture that gets new content
  under its old name has to put a counter into the hash's seed, as the HUD does.
- Most pages show the running game in the right column, so there the menu is drawn once for each of the game's frames, no
  longer 120 to 240 times a second. `ponytail:` for that one picture all shapes are made again; if it matters, keep the
  triangles and change only the texture when nothing but the names differs.

Measured in a game at about 50 fps, 280 Hz, some 300 generated pictures a second (share of the paint thread = draws x CPU):

| Open menu | Before the skip | Now |
| --- | --- | --- |
| Page without a live picture | 150 draws/s, 13 % | 3-6 draws/s, under 1 % (a number in the header) |
| Page with the game in it | 150 draws/s, 15 % | 73 draws/s, 8 % |

`ritz_status 1` shows how often the menu was looked at and drawn, and what a draw took ([status-line](status-line.md)).

## Things to know

- **What `ImTextureID` is:** the address of a `CVulkanTexture` in the GENERAL layout (`OverlayTextureID()`). It has to live
  until the frame that names it is drawn; the draw holds it from there on. At most 64 different ones in one frame
  (`raster::kMaxTextures`), the rest is left out with an error in the log.
- **Callbacks are recognised, not run:** `raster::Linear`, `Nearest`, `Effect`, `Reset` as the callback of an ImGui command
  switch the state. Any other callback is run when the frame is read, before anything is drawn.
- **Two triangles that make a rectangle in one colour** (every letter, every plain fill) are one shape with the
  rectangle as its sides, which halves the work. A tile a shape covers wholly is marked, and its edges are not tested.
- **What the device must have:** storage images written without a format and a texture array indexed at run time. Every
  desktop GPU of the last ten years has both; in Mesa only the driver of the Raspberry Pi lacks one. Without them there are no
  overlays, the log says so, and nothing opens the menu or the launcher: `Why:` it would take the game's input with nothing to
  see (`s_bCannotDraw` in `SettingsOverlay.cpp`, asked by the ConVar every way of opening goes through).
- **Where everything shares the graphics queue this fix gives nothing**: on Intel, where gamescope takes that queue for its
  composites too, on cards without a compute queue of their own, and with `GAMESCOPE_FORCE_GENERAL_QUEUE=1`. The composites
  themselves are then behind the game, with or without an overlay.
- **Before the shapes** the crosshair's raster may be copied into the texture (`OverlaySurface::Before`); the shader then
  reads what is there instead of starting from nothing.
- **A ReShade file** of the user still runs on the graphics queue, and its result is the picture: hitches with one are
  not covered by this.

## Tests

`tests/test_overlay_raster.cpp` compares the tiles with a pixel-by-pixel evaluation of the same triangles, for random ones,
and checks order, clipping and that rectangles are recognised. It also holds a page still and changes one thing at a time (an
animation, a graph, an image, hover, the caret, a new letter): only then may the hash change. `scripts/pixel-regression.sh` looks at
the result. No test runs the shader's blending and filtering by itself.
