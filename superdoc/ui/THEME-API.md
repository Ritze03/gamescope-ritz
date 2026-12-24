# Theme API: what a redesign of the Shell builds on

The functions several designs of the settings overlay need, built once and theme-neutral
(2026-12-24, branch `dev-ui-base`). Each is visible in today's look. A design replaces the
painter or the table named here and keeps the rest. How to register a setting is unchanged
([overlay-shell.md](../features/overlay-shell.md)): one declaration, found by the search by
itself; every marker below is optional.

## Rules for every design branch

- **One config file, many builds.** The user opens the same `global.json` with several
  branches and with dev. No branch may change the meaning of a key or write a value an older
  build misreads. A new setting gets a new key.
- **Unknown keys are dropped.** `ConfigManager` writes only the keys it knows, so a build that
  does not know a key deletes it with its next save. Every new key must therefore be derivable
  when it is missing, and to the same result each time: nothing may grow or shrink by being
  loaded and saved in turns.
- **Colours are roles**: `ui::Col( Role )`, `ui::Accent( alpha )`. Sizes go through `ui::Px()`.
- **Nothing runs while the overlay is closed**, except the frame-time ring.

## 1. Automatic scale

`src/Overlay/UI/AutoScale.h`. `AutoScaleFor( w, h )` turns the output size into the base factor:
`clamp( min( h / 1080, w / 1440 ), 1, 2 )`; the width part keeps portrait and narrow windows
usable, and a 21:9 screen follows its height. The user's UI scale multiplies it.
`palette::DisplayScale()` is the product (what `ui::Px()` uses, 0.5 to 4),
`palette::AutoScale()` the factor alone. Fonts are baked at the product. During a live resize the
new size has to stand still for 0.4 s first (`ScaleSettler`).

```cpp
// A theme that wants a larger base on small screens replaces the one function:
inline float AutoScaleFor( uint32_t w, uint32_t h )
{
	return h ? std::clamp( h / 960.0f, 1.0f, 2.25f ) : 1.0f;
}
```

The stored `display_scale` / `notification_scale` are **read once and never written**: the
relative value goes to the new keys `ui_scale` / `toast_scale` (`ConvertStoredScale()`: old value
/ factor, 1.0 stays 1.0). `Why:` dev keeps its size with the same file. If dev drops the new key,
the next start derives the same value again; only a UI scale changed on the branch is lost.

## 2. Theme defaults

`src/Config/ThemeDefaults.h`. A stored value that equals the compiled default counts as not
chosen and reads as the theme's default. `Why:` every save writes every value, so a changed
`ConfigSchema.h` default would reach nobody. What the user sets by hand is listed in
`overlay.chosen` and stands, even when it equals the old default; the row's reset removes it.
**Do not change the defaults in `ConfigSchema.h`**; edit the table:

```cpp
	{ "window_opacity",  &OverlaySettings::window_opacity,  0.80f },   // was 0.95f
	{ "outside_margin",  &OverlaySettings::outside_margin,  3.0f  },
...
inline constexpr const char *kThemeCursorShape = "my_arrow";
// reading, anywhere:
const float f = config::ThemeValue( o, &config::OverlaySettings::window_opacity );
```

A further field: add a line to the table, read it through `ThemeValue()`, and let its row's setter
use `SetThemeValue()` / `ResetThemeValue()` (`ui::IsResetting()` tells which). The first unit
test in `tests/test_theme_api.cpp` states that the table equals the compiled defaults; a theme
drops that line.

## 3. Peek (the menu gets out of the way)

`src/Overlay/UI/Peek.h`, behaviour in [peek.md](../features/peek.md). A design needs three things:

```cpp
const peek::Row row( entry.Id(), peek::Host::Sheet, rc.Min, rc.Max, peek::CanDrag( entry ) );
... draw the row ...                       // everything drawn in row's lifetime stays
const float fl = peek::Amount();           // 0 menu .. 1 only the game and the row
const bool bMine = peek::RowKey() == peek::Row::Key( entry.Id(), peek::Host::Sheet );
a.SeenInGame();   entry.SeenInGame( false );   // registry markers: area, row
```

Create the `Row` after the row's own full-width button, or a press on the label counts as a drag.
Everything not inside a `Row` or `Keep` fades without knowing about it. The plate is
`DrawPlate()` in `Peek.cpp`. Value changes by key are reported with `peek::KeyStep()`.

## 4. Animations

`src/Overlay/UI/Tokens.h`. Appearance > Animations: Full, Reduced, Off. Every duration goes through
`MotionDuration( seconds, Motion::Move | Motion::Fade )`: Reduced keeps fades (at most 0.12 s) and
drops movement, Off drops both. `Approach()` does it by itself.

```cpp
s_flOpen = Approach( s_flOpen, bOpen ? 1.0f : 0.0f, io.DeltaTime, 0.18f );                // moves
s_flTint = Approach( s_flTint, bHover ? 1.0f : 0.0f, io.DeltaTime, 0.10f, Motion::Fade ); // fades
const float flT = MotionDuration( 0.35f, Motion::Move );   // 0 at Reduced and Off
if ( GetAnimations() == Animations::Full )
	DrawShimmer();                                         // decoration that never ends
```

## 5. Pointer shapes

`src/Overlay/CursorShapes.cpp`, one table for both renderers (the overlay's pointer and the bitmap
over the game), the Cursor page and the config. Any closed outline that does not cross itself, up
to 64 points, concave allowed; the user's size, outline width and two colours apply to it.

```cpp
constexpr CursorPoint kDart[]  = { { 0, 0 }, { 16, 12 }, { 8, 12 }, { 4, 19 } };
constexpr CursorPoint kNotch[] = { { 4, 6 }, { 9, 10 }, { 5, 10 } };
constexpr CursorDetail kDartDetails[] = { { kNotch, CursorColour::Accent } };   // optional
	// in kShapes[], after "default" and "pointy":
	{ .pszId = "dart", .pszLabel = "Dart", .outline = kDart, .nTipVertex = 0, .details = kDartDetails },
```

`nTipVertex` is the hotspot's corner (the visible tip, thickness included); -1 uses `hot`, for a ring
or cross. `CursorArt_DrawShape()` draws any entry, for a picture of the choices. A new id is stored in
the new key `cursor_shape`; `cursor_style` keeps what dev understands.

## 6. Delay data and frame times

`src/DelayProfile.h`, rules in [delay-profiler.md](../features/delay-profiler.md).
`Explain( Snapshot )` gives one `Entry` per module with its `Kind`; **only `Measured` entries may be
added** (they are the total), `PartOf` lies inside `eParent`, `Estimate` comes on top,
`SharedPass` has no number.

```cpp
const auto b = delayprofile::Explain( delayprofile::Global().Read() );
for ( const auto &e : b.aEntries )
	if ( e.eKind == delayprofile::Kind::Measured )
		DrawPart( e.pszLabel, e.flMs / b.flTotal );       // the three parts of the bar
float afl[ delayprofile::kFrames ];  size_t n = delayprofile::Global().Frames( afl );   // last 240
float aft[ frametimes::kFrames ];    size_t m = frametimes::Global().Read( aft );       // frame times
```

`pszNote` is the text for an entry without a number, `pszArea` the area to jump to,
`bHostMissing` says "+ desktop". Before the first play everything is `NoData`. The delay values are
from the last second of play (they freeze while the menu is open). `src/FrameTimes.h` is live, runs
without the HUD, costs two atomic stores per game frame, and `Count()` says whether anything is new.

## 7. Areas: on or off

`Area::MainSwitch( id )` names the switch row that turns the area on; `Area::OnState( fn )` is for an
area without one. `State()` is `NoState`, `Off` or `On`.

```cpp
if ( area.State() != Area::OnOff::NoState )
	Lamp( rc, area.State() == Area::OnOff::On );
if ( bLampClicked && !area.ToggleMain() && area.MainEntry() )
	Tooltip( area.MainEntry()->DisabledReason() );   // greyed out or locked at launch
```

Main switch: Frame generation, Motion blur, HUD, Crosshair, Zoom, Null binds, Autoclicker, True Sens,
HDR, Steam Overlay. State only: Frame limiter (a limit is set), Shaders (an effect is on), Audio
effects (a preset is on).

## 8. Pictures

A row or area declares **which** picture belongs to it; `src/Overlay/Pictures.cpp` alone draws it,
into any rectangle. No draw callbacks from panel files (the [styling guide](STYLING-GUIDE.md)'s
rule). A new picture is an enumerator in `UI/Registry.h` and a case in both functions:

```cpp
enum class PictureKind : uint8_t { ..., Upscaling };           // Registry.h
case PictureKind::Upscaling: return ImVec2( flWidth, Px( 96.0f ) );   // Pictures_Size()
case PictureKind::Upscaling: DrawUpscaling( rc ); break;             // Pictures_Draw()
a.Choice( "display.filter", ... ).Picture( ui::PictureKind::Upscaling );   // the declaration
const ImVec2 sz = overlay::Pictures_Size( entry.PictureOf(), flWidth );    // a design's painter
```

Colour roles and `Px()` only; the size must not depend on whether there is data yet. Today's Shell
draws a row's picture above its VALUES; `Area::PictureOf()` has no place there yet.

## 9. The live game picture

`src/Overlay/LiveView.h`, behaviour in [live-picture.md](../features/live-picture.md).

```cpp
overlay::LiveView_DrawCompare( rc, 0.5f );      // left without, right with the Shaders effects
const auto &p = overlay::LiveView_Get( overlay::LiveSource::Crop, 0.5f, 0.5f );   // 1:1 middle
if ( p.bReady )
	pDl->AddImageRounded( p.texAfter, a, b, ImVec2( 0, 0 ), p.uvMax, IM_COL32_WHITE, Px( 10.0f ) );
else
	Label( rc, TypeRole::Meta, Col( Role::TextMeta ), p.pszReason );
```

Call it in every frame the picture is shown; when the calls stop, so does the copying.

## 10. The "loaded" moment

`src/Overlay/LoadedEvent.{h,cpp}`. Once per launch, after the warm-up, if the announcement is on.
`GetLoadedPainter()` is the one function a theme replaces; today's toast is the default.

```cpp
static void Paint( ImDrawList *pDl, const LoadedEvent &ev )   // each frame of it
{
	const float flIn = 1.0f - powf( 1.0f - ev.flIn, 3.0f ), flAlpha = flIn * ( 1.0f - ev.flOut );
	DrawMyMark( pDl, ev.vScreen, ev.flScale, ev.bMove ? flIn : 1.0f, flAlpha, ev.pszHotkey );
}
const LoadedPainter &GetLoadedPainter() { static const LoadedPainter p{ 0.5f, 2.0f, 0.4f, Paint, Warm }; return p; }
```

`ev.bMove` is false when nothing may travel. Every (font, size) used must also be drawn in
`WarmGlyphs`, or the first glyph costs a hitch mid-animation.

## 11. Search

Nothing to do: read-only rows (`Facts`, `Meter`, readout pages) are found like settings, ranked
below every setting the text matches, and choosing one jumps to it ([command-palette.md](../features/command-palette.md)).
