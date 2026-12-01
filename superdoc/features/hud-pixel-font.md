# HUD pixel fonts

The HUD's **Font** setting (`fps_display.font`, area `system.hud`, a dropdown, added
2026-11-30) has three values: `current` (default; the overlay's Hero font, unchanged), `3x5` and `5x7`
(two separate pixel fonts, this page). Hub: [fps-display.md](fps-display.md).

Code: `src/Overlay/HudPixelFont.h` (tables, `MakeStep`, `LineWidth`, UTF-8 decode, glyph lookup;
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

Each font uses only its own face at a whole-number scale (`hudpixel::MakeStep( face, scale )`),
never scaled in between. The scale is the font's own stored multiplier, 1 to 4:
`fps_display.font_scale_3x5` (default 4, 20 px high) and `fps_display.font_scale_5x7` (default 3,
21 px high); both clamp to 1..4 on load. So 3x5 gives heights 5, 10, 15, 20 and 5x7 gives 7, 14, 21,
28. Each of the three fonts keeps its own size (`font_size` in px is Current's only), so switching
fonts back and forth restores each one's setting.

In the Shell the "Font size" row depends on the Font dropdown, through `Entry::ShownWhen()` on
three rows (`hud.font_size` px slider 10-48 for Current; `hud.font_scale_3x5` and
`hud.font_scale_5x7`, integer sliders 1-4 shown with the unit "x"). The pixel fonts no longer read
`font_size`.

`Why:` the user asked on 2026-12-01 for a 1x to 4x multiplier slider for the pixel fonts and for a
separate size per font. The defaults 4 and 3 are what the old default `font_size` 18 produced
(20 and 21 px), so a default profile looks the same.

`Why` (history, reverted 2026-12-01): for one day the px slider reached 5 (so 3x5 could hit x1) and
Current clamped its size to at least 10 at draw time. The multiplier sliders made that
unnecessary: the px slider is back to 10-48, and config load raises a stored `font_size` below 10 to
10 (a pushed build could store 5-9) because Current's ink-extent and bearing corrections were only
tuned from 10 up.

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
