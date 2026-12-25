# Peek: the menu gets out of the way

The whole menu, the background blur and the darkening fade away as long as you ask for it; while a
slider is dragged that way, its row stays on a small plate (2026-12-24, by the right button since
2026-12-25). `Why:` the open menu covers and blurs exactly the picture a slider is judged by, and
a blurred background also **replaces FSR/NIS** (`vulkan_composite()` runs one of FSR, NIS, blur or
plain), so sharpness could not be judged with the menu open at all.

`Why` only on demand: at first every drag of such a slider took the menu away. That is right for a
few of them and in the way for most, so the hand decides: left button, the menu stays and the picture
beside it shows the effect; right button, the game.

There is no setting. `overlay.peek` (one day old) is ignored and no longer written.

## When

| Trigger | Ends |
|---|---|
| Dragging a slider with the **right button**, in a row that is visible in the game | on release |
| Holding **V** | on release; the selected row stays |
| Pressing the picture, if the picture **is** the game (`fnGame` in `Pane.cpp`) | on release |

"Visible in the game" is `Area::SeenInGame()`, overridden per row by `Entry::SeenInGame( bool )`; a
parameter follows its row. Marked: Upscaling, HDR, Shaders, Motion blur, HUD, Crosshair. Not:
Frame generation (no single frame shows it), Zoom and the "hide" rows (only there while a key is held). The right column says so under such a slider. V needs no modifier and does nothing
while text is typed, a dropdown, the search or a dialog is open, or a hotkey is being recorded.

## How

`src/Overlay/UI/PeekState.h` decides (pure, `tests/test_theme_api.cpp`), `UI/Peek.{h,cpp}` draws.

- **The fade is done on the finished vertices.** The row that stays puts a `peek::Row` around its
  drawing, which remembers the row's range in the draw list. After `ImGui::Render()`,
  `FadeDrawData()` lowers the alpha of every vertex outside the kept ranges. `Why:` no painter has
  to know about it, so a new painter or a redesign cannot forget to fade.
- The pointer is kept (`peek::Keep`). Toasts are another layer and stay.
- **HUD and crosshair come back with it.** Behind the open menu they are not drawn
  (`shell::Covers()`, `FpsDisplay.cpp`): the menu's picture shows them already, and a live number
  shining through the window disturbed the text. A peek uncovers them; the Launcher alone never covers them.
- Blur radius and darkening are multiplied by `1 - Amount()` in `SettingsOverlay.cpp`; at radius 0
  the FSR/NIS flags are left alone, so the real filter runs.
- Fades: 0.2 s both ways, through `MotionDuration()` (at once with Animations off).
- With the menu closed it costs nothing; the state is reset.
