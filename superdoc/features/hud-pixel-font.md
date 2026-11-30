# HUD pixel fonts

The HUD's **Font** setting (`fps_display.font`, area `system.hud`, a dropdown, added
2026-11-30) has three values: `current` (default; the overlay's Hero font, unchanged), `3x5` and `5x7`
(two separate pixel fonts, this page). Hub: [fps-display.md](fps-display.md).

Code: `src/Overlay/HudPixelFont.h` (tables, `PickScale`, `LineWidth`, UTF-8 decode, glyph lookup;
pure, no ImGui), the `bPixel` branch of `MeasureFpsModule()` and `DrawPixelLine()` in
`src/Overlay/FpsDisplay.cpp`. Test: `tests/test_hud_pixel_font.cpp` (`[hud_pixel_font]`).

## Spec

The fonts are two monospaced bitmap faces, one each. Every glyph, space included, takes one cell.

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

Each font uses only its own face at a whole-number scale, never scaled in between:
scale = `fps_display.font_size` / face height, rounded to nearest, at least 1, a tie to the
smaller scale (`PickScale( face, size )`). So 3x5 gives heights 5, 10, 15, 20, ... and 5x7 gives
7, 14, 21, 28, 35, .... No cap beyond the slider's own range (5-48): at the default 18, 3x5 picks
x4 (20 px) and 5x7 picks x3 (21 px); at 5, x1 and x1; at 48, x10 and x7. `font_size` is never
overwritten, so switching back to Current restores the old size. The Font size slider still shows
and steps the plain value; stepping the real heights needs new registry machinery and was
skipped. The Font row's help says the pixel fonts grow in whole steps.

`Why` (range 5-48, 2026-12-01): the user asked that both pixel fonts reach x1; 3x5 only got to x2
because the slider started at 10. The slider's minimum is now 5 for everyone (the registry has
only static ranges, so a per-font minimum would be new machinery). "Current" keeps its old
effective range: `VectorFontSize()` in `FpsDisplay.cpp` clamps its size to at least 10 at measure
and draw time, because its ink-extent and bearing corrections were only tuned from 10 up. A stored
`font_size` below 10 is kept as is (config load does not clamp).

`Why:` only whole multiples so every font pixel stays a square on whole screen pixels and edges
stay sharp. The user asked on 2026-11-30 for the two faces to be separate fonts (the first cut was one "Pixel"
font switching faces by size); the names "3x5" and "5x7" are provisional ("for now").

`Why` (5x7 is a redraw): the owner's first 5x7 drawing could not be recovered, so this face was
drawn again from the written spec.

## The Font row

A `Choice` with `.Dropdown()` forced. `Why:` the owner asked for a dropdown here. The styling
guide reserves `.Dropdown()` for unbounded option sets and leaves short Choices to the
measured segmented control, so this row (three options) is a deliberate exception. Storage is a string
(`current` | `3x5` | `5x7`; a stored `pixel`, which existed for one day, loads as `5x7`; anything else as `current`) bound to an int through
`FontToInt`/`FontFromInt`, like the neighbouring `update_mode`.
