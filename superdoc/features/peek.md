# Peek: the menu gets out of the way

While a value whose effect is visible in the game is being changed, the whole menu, the background
blur and the darkening fade away and only the row being changed stays, on a small plate
(2026-12-24). `Why:` the open menu covers and blurs exactly the picture a slider is judged by, and
a blurred background also **replaces FSR/NIS** (`vulkan_composite()` runs one of FSR, NIS, blur or
plain), so sharpness could not be judged with the menu open at all.

Setting: `overlay.peek`, Appearance > *See the game while adjusting*, default on, global.

## When

| Trigger | Starts | Ends |
|---|---|---|
| Dragging a slider or a composite (colour, anchor) | the pointer moved 3 px, or the button was held 0.15 s | on release |
| Changing a value by key, also in the Launcher | the third step in a run (the press and two repeats, each within 0.35 s); holding on at the end of the range counts | 0.6 s after the last step |
| Holding **V** | at once; keeps the selected row | on release |

The first two only in rows **marked as visible in the game**: `Area::SeenInGame()`, overridden per row
by `Entry::SeenInGame( bool )`; a parameter follows its row. Marked: Upscaling, HDR, Shaders, Frame
generation, Motion blur, HUD, Crosshair, Zoom. A plain click on a slider does not peek. V needs no
modifier and does nothing while text is typed, a dropdown, the palette or a dialog is open, or a
hotkey is being recorded.

## How

`src/Overlay/UI/PeekState.h` decides (pure, `tests/test_theme_api.cpp`), `UI/Peek.{h,cpp}` draws.

- **The fade is done on the finished vertices.** Every row painter puts a `peek::Row` around its
  drawing, which remembers the row's range in the draw list. After `ImGui::Render()`,
  `FadeDrawData()` lowers the alpha of every vertex outside the kept ranges. `Why:` no painter has
  to know about it, so a new painter or a redesign cannot forget to fade.
- The pointer is kept (`peek::Keep`). HUD, crosshair and toasts are other layers and stay.
- Blur radius and darkening are multiplied by `1 - Amount()` in `SettingsOverlay.cpp`; at radius 0
  the FSR/NIS flags are left alone, so the real filter runs.
- Fades: 0.12 s out, 0.18 s back, through `MotionDuration()` (at once with Animations off).
- With the menu closed it costs nothing; the state is reset.
