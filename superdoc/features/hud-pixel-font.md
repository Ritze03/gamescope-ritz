# HUD pixel font

The HUD's **Font** setting (`fps_display.font`, area `system.hud`, a dropdown, added
2026-11-30) has two values: `current` (default; the overlay's Hero font, unchanged) and
`pixel` (this page). Hub: [fps-display.md](fps-display.md).

Code: `src/Overlay/HudPixelFont.h` (tables, `PickStep`, `LineWidth`, UTF-8 decode, glyph lookup;
pure, no ImGui), the `bPixel` branch of `MeasureFpsModule()` and `DrawPixelLine()` in
`src/Overlay/FpsDisplay.cpp`. Test: `tests/test_hud_pixel_font.cpp` (`[hud_pixel_font]`).

## Spec

Two monospaced bitmap faces. Every glyph, space included, takes one cell.

| | 3x5 face | 5x7 face |
|-|-|-|
| Glyph | 3 wide x 5 high | 5 wide x 7 high |
| Gap between glyphs | 1 px | 1 px |
| Advance | 4 px | 6 px |

Character set, the same 22 glyphs in both faces: digits 0-9, letters F P S G, separators
`>` `-` `·` (U+00B7) `|` `×` (U+00D7), icons `▸` `◆`, and space. Anything else has no glyph and
draws a blank cell. The tables hold all 22 although the readout today only produces digits, `>`
and `-`; the rest are for the HUD line that is coming.

### Sizes

Only whole multiples of a face, never scaled in between. Eight heights:

| Height | Face | Scale |
|-|-|-|
| 5 | 3x5 | x1 |
| 7 | 5x7 | x1 |
| 10 | 3x5 | x2 |
| 14 | 5x7 | x2 |
| 21 | 5x7 | x3 |
| 25 | 3x5 | x5 |
| 28 | 5x7 | x4 |
| 35 | 5x7 | x5 |

The step is the one nearest to the stored `fps_display.font_size`; a tie goes to the smaller
step. `font_size` is never overwritten: it is snapped at measure and draw time, so switching back
to Current restores the old size. The Font size slider still shows and steps the plain value
(10-48); making it step the eight heights needs new registry machinery and was skipped. Its
help text and the Font row's help say that the pixel font picks the nearest size.

`Why:` only whole multiples so every font pixel stays a square on whole screen pixels and edges
stay sharp. 15, 20 and 30 are skipped on purpose because they sit next to 14, 21 and 28. 35 uses
5x7 x5 (not 3x5 x7) for the extra detail.

### Layout

- Line width = cells x advance x scale - gap x scale (the gap after the last glyph is dropped).
  `120` in 3x5 at x2 = 3x4x2 - 2 = 22 px.
- Each number is padded to at least three digit cells, like the vector path
  (`fpsmath::PinnedDigitCount`), so the box does not jump between 99 and 100. With a monospaced
  face this is plain cell counting; the box is sized from the zero-padded reference string and
  the unpadded digits hug the side the anchor faces. `>` and `-` are one cell each, so the
  "game > output" box never changes width when the separator flips.
- Every lit font pixel is a scale x scale square on whole screen pixels, hard edges, origin
  rounded to whole pixels.
- Outline: black, whole screen pixels, independent of the scale (a 1 px outline stays 1 px at
  x5). It is the existing `outline_strength` rounded to a whole pixel (0 = none; 0.25 steps below
  0.5 round to none). Each lit pixel's square grown by the outline width is drawn in black, then
  all fills go on top.
- The vector font's ink-extent and bearing corrections do not apply: the ink box is exactly the
  cell grid, so `MeasureFpsModule()` returns early with bearing 0 into `fpsmath::EdgeShift` (the
  margin lands on the outline's outer edge, as in the vector path), and the bottom-anchor 1 px
  nudge (a vector-font artefact) is skipped. Placement runs through `ResolveAnchoredOrigin` as
  before.
- Colour: the same Fixed colour/opacity or Inverted marker colour as the vector path.

`Why` (opacity): outline rects are opaque black and fill rects never overlap each other, so no
piece of the line is blended twice with itself and overlapping outline pieces cannot look
darker. The fill's alpha is the text opacity, as in the vector path (which also lets the fill
blend over its own black outline); the HUD is not rendered to a separate layer with opacity
applied at composite, so this is the cheapest uniform result.

`Why` (outline in screen pixels): a 1 px outline at x5 would otherwise be five pixels thick and
no longer an outline.

### Glyph tables

`#` lit, `.` off. The digits of the 3x5 face are the owner's own drawing. S uses diagonals so it
is not mistaken for 5; G has no full middle bar so it is not mistaken for 6; ◆ is tall and filled
on purpose.

3x5 face
```
0    1    2    3    4    5    6    7    8    9
###  .#.  ###  ###  #.#  ###  ###  ###  ###  ###
#.#  ##.  ..#  ..#  #.#  #..  #..  ..#  #.#  #.#
#.#  .#.  ###  ###  ###  ###  ###  .#.  ###  ###
#.#  .#.  #..  ..#  ..#  ..#  #.#  .#.  #.#  ..#
###  ###  ###  ###  ..#  ###  ###  .#.  ###  ###

>    -    ·    |    ×    ▸    ◆    F    P    S    G
#..  ...  ...  .#.  ...  #..  .#.  ###  ###  .##  ###
.#.  ...  ...  .#.  #.#  ##.  ###  #..  #.#  #..  #..
..#  ###  .#.  .#.  .#.  ###  ###  ##.  ###  .#.  #.#
.#.  ...  ...  .#.  #.#  ##.  ###  #..  #..  ..#  #.#
#..  ...  ...  .#.  ...  #..  .#.  #..  #..  ##.  ###
```

5x7 face
```
0      1      2      3      4      5      6      7      8      9
.###.  ..#..  .###.  ####.  ...#.  #####  ..##.  #####  .###.  .###.
#...#  .##..  #...#  ....#  ..##.  #....  .#...  ....#  #...#  #...#
#..##  ..#..  ....#  ....#  .#.#.  ####.  #....  ...#.  #...#  #...#
#.#.#  ..#..  ...#.  .###.  #..#.  ....#  ####.  ..#..  .###.  .####
##..#  ..#..  ..#..  ....#  #####  ....#  #...#  .#...  #...#  ....#
#...#  ..#..  .#...  ....#  ...#.  #...#  #...#  .#...  #...#  ...#.
.###.  .###.  #####  ####.  ...#.  .###.  .###.  .#...  .###.  .##..

>      -      ·      |      ×      ▸      ◆
#....  .....  .....  ..#..  .....  #....  ..#..
.#...  .....  .....  ..#..  #...#  ##...  .###.
..#..  .....  .....  ..#..  .#.#.  ###..  #####
...#.  #####  ..#..  ..#..  ..#..  ####.  #####
..#..  .....  .....  ..#..  .#.#.  ###..  #####
.#...  .....  .....  ..#..  #...#  ##...  .###.
#....  .....  .....  ..#..  .....  #....  ..#..

F      P      S      G
#####  ####.  .####  .###.
#....  #...#  #....  #...#
#....  #...#  #....  #....
####.  ####.  .###.  #.###
#....  #....  ....#  #...#
#....  #....  ....#  #...#
#....  #....  ####.  .####
```
0 has a diagonal slash; ▸ is 4 columns wide, left-aligned in its 5-wide cell.

`Why` (5x7 is a redraw): the owner's first 5x7 drawing could not be recovered, so this face was
drawn again from the written spec.

## The Font row

A `Choice` with `.Dropdown()` forced. `Why:` the owner asked for a dropdown here. The styling
guide reserves `.Dropdown()` for unbounded option sets and leaves two-option Choices to the
measured segmented control, so this row is a deliberate exception. Storage is a string
(`current` | `pixel`, anything else loads as `current`) bound to an int through
`FontToInt`/`FontFromInt`, like the neighbouring `update_mode`.
