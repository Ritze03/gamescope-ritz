# HUD styles: Number, Strip, Panel

`fps_display.style` (Overlay > HUD > **Style**, 2026-12-24): how the [HUD](fps-display.md) looks.

| Style | What it is |
|---|---|
| Number (default) | the frame rate only, exactly as before; [fps-display.md](fps-display.md) |
| Strip | one line on a dark plate: `144 FPS  LOW 98  6.9 ms  CPU 34% 61°  ...` |
| Panel | a small box: the number and the 1% low, a frame time graph, one row per subject |

`Why:` the user asked for a "nicer looking Overlay HUD for the FPS and possibly more options", with
sensors and CPU use, a nicer way to place it and "alignment options [that] are consistent". The
performance modules removed on 2026-09-03 as bloat come back as an opt-in: the default draws and
reads nothing new.

| File | Part |
|---|---|
| `src/Overlay/HudLayout.h` | placement, layout, graph scale; pure, measured through a `Metrics` |
| `src/Overlay/HudSensors.{h,cpp}` | sensor thread, frame ring, 1% low, graph columns |
| `src/Overlay/HudStyles.{h,cpp}` | text sizes, colours, content, drawing |
| `src/Overlay/FpsDisplay.cpp` | the hook in `DrawReadout()`, the rows, the preview |
| `tests/test_hud_layout.cpp` | `[hud_layout]` |

## The placement rule

The **box** is the outermost thing drawn: the plate, or the text with its outline if there is none.

1. Edge axis: the box edge is exactly the margin away from the screen edge.
2. Centred axis: the box centre is the screen centre, an odd pixel left over going right / below.
   The margin has no effect, so its row is greyed ("the HUD is centred left to right here").
3. The number and the 1% low sit on the anchored side of the box.
4. The box is computed from the widest text a cell can hold, with the ink of all ten digits, never
   from the value shown: a changing number moves nothing. A strip's unit follows its number inside
   the cell, so a short number stays next to its label.
5. A box that does not fit is pushed back onto the screen; one larger than the screen is cut
   at the right and bottom (seen with a 96 px Panel on a 320x200 output, 2026-12-24).

The test runs it over 9 positions x 2 styles x 3 fonts x 4 sizes x plate / outline / nothing x
720p / 1080p / 4K. **Number follows the same rule** since 2026-12-26 (`LayOutNumber()`). How the ink
is measured, the outline included: [margin](fps-display-margin.md).

## Look

- `font_size` is the height of the FPS number; values are 72 % of it, labels and units 56 % (at
  least 9 and 8 px), all spacing derives from it, everything in whole pixels. The slider goes to
  96 px (48 before). `Why:` a HUD set up at 1080p looks half as big at 4K.
- Pixel fonts: whole scales only, the small text at about half the number's scale; capitals only.
- Only the FPS number carries the accent (or Number colour). No traffic-light colours.
- Labels are a darker **opaque** grey. `Why:` see-through labels vanished over bright pictures.
- Texts share a baseline taken from a `1`. `Why:` a `0` dips below the line at some sizes.
- **Background** is how dark the plate *looks*: its alpha is `1 - (1 - b)^2.2`, because the
  composite blends in linear light, where 55 % black over white still looks 70 % bright. Default
  65 %, 0 = no plate. `Why a plate at all`, when the old backdrop was removed on 2026-09-09: it is
  opt-in with these styles and can be set to 0; small text needs it over a busy picture.
- **Inverted**: all text and the graph take the inverted colour, sampled at the box centre, without
  a plate (it would darken what is sampled).
- A lag spike flips the number as before; in the graph it is a full bar in the number's colour.

## Modules

Eleven switches, `fps_display.modules.*`. On by default: FPS, 1% low, Frametime, Frametime graph,
CPU load, GPU load. `Why:` the first look at Strip or Panel is then complete, and Number ignores them.

| Module | Source |
|---|---|
| 1% low | mean of the slowest 1 % of the frame times of the last 30 s, as a frame rate; from 100 frames on |
| Frametime | mean of the last second |
| Frametime graph | last 5 s, Panel only; each bar is the slowest frame in its slice of time |
| CPU load / temperature | `/proc/stat`; hwmon `coretemp`, `k10temp`, `zenpower`, `cpu_thermal` |
| GPU load / temperature / power | `gpu_busy_percent`; hwmon `edge`; `power1_average`, else `power1_input` |
| VRAM, RAM | `mem_info_vram_*`; `MemTotal - MemAvailable`; in GiB, labelled GB as games do |

- The card is the one gamescope **renders on** (`g_device.primaryDevId()`), not "the first card".
  Hwmon numbers change between boots, so everything is found by name.
- A sensor this machine lacks: its row is greyed with the reason and nothing is drawn, never a 0. A
  read that starts failing is dropped after 3 s. The two values from the game's own frames show a
  dash while there are none, so the box keeps its size. Load and memory need amdgpu; other drivers do not
  put them in sysfs.
- One thread (`gs-hudsensors`) reads once a second, only the sources in use, and sleeps 5 s after
  the HUD last asked. The paint copies finished values. `Why:` a sysfs read can block.
- Frame times are recorded only while the HUD is on with Strip or Panel (`SetRecording()`), so
  Number records nothing and a newly picked style needs a moment before 1% low and graph fill.
  `Why not` the menu's own ring (`src/FrameTimes.h`, always on): it holds 240 frames without
  times of arrival; the 1% low needs 30 s and the graph fixed slices of time.
- A reading outside its plausible range (temperature 1-150 degrees, load 0-100 %, power
  0-2000 W) counts as a failed read. CPU load needs 200 ms between two looks at `/proc/stat`.
- **The thread's mutex, condition variable, frame ring and paths are never destroyed.** `Why:`
  the detached thread is still waiting when `main()` returns, and glibc's condition variable
  destructor waits for every waiter: gamescope would never exit (2026-12-24).
- The graph is renewed ten times a second at most. `Why:` a changed HUD is one more draw on the
  general queue, the game's own ([fps-display](fps-display.md)); so Panel with the graph costs up to
  10 such draws a second, the rest about one, and none delays a paint.
- **Limit:** frame times are taken when a frame is ready (`commit_t::Signal()`). Frames that arrive
  together measure as one short and one long, which lowers the 1% low.

## The settings page

- Under Number the modules and Background are greyed, not hidden, with "the Number style shows only
  the frame rate; pick Strip or Panel". `Why:` a hidden row cannot be found by the search.
- **Placement** is a picture of the screen (`Entry::AnchorPicture()`, `controls::AnchorPicture()`):
  a click goes to one of nine spots and keeps the margins; dragging the block picks the side by
  thirds and sets the margins in steps of 4 px. Left / Right walk the nine positions.
- **Picture** (`PictureKind::Hud`, `View_Hud` in `PaneGame.cpp`, `HudPreview.h`): the HUD over the running game,
  drawn by the same code, enlarged until it is easy to read (Strip and Panel up to 1.65 times, Number 2.75
  times, by a larger font; a pixel font only in whole steps). The game behind it is enlarged by the same factor,
  which a label names. In Placement's small screen the HUD is enlarged up to 4 times (27 % of the width, 42 % of the height), so that one can read and drag it. The rate in it is the real one also while the HUD
  is off: `MeasureForPreview()` measures it once for each paint of the menu, nothing with the menu closed. With
  the HUD off the style tiles and Placement are grey (`PaneFx.h`'s `Grey`) and the nine places stay. It can be dragged only while the
  **Placement** row is selected (2026-12-26). `Why:` the user: "I should only be able to drag it around if I'm
  actually on placement"; else a press on the picture shows the game. While it is dragged the whole
  screen is shown with its nine places; the third of the way decides the place, the nearer edge the margin, in
  steps of 4 px. Inverted text differs pixel by pixel here, in the game one sample decides for the whole text.
- `fps_display_force "<n>"` also replaces the other values and the graph by fixed samples, for
  screenshots.
