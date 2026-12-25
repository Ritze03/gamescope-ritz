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
	{ "window_opacity",  &OverlaySettings::window_opacity,  0.94f },   // compiled: 0.95f
	{ "outside_margin",  &OverlaySettings::outside_margin,  5.0f  },   // compiled: 7.5f
...
inline constexpr const char *kThemeCursorShape = "my_arrow";
// reading, anywhere:
const float f = config::ThemeValue( o, &config::OverlaySettings::window_opacity );
```

A further field: add a line to the table, read it through `ThemeValue()`, and let its row's setter
use `SetThemeValue()` / `ResetThemeValue()` (`ui::IsResetting()` tells which).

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
area without one. `State()` is `NoState`, `Off` or `On`; with both, `State()` is the lamp
(`OnState`: something works) and `MainOn()` the switch, as on Shaders, which is on and unlit while
no effect is.

```cpp
if ( area.State() != Area::OnOff::NoState )
	Lamp( rc, area.State() == Area::OnOff::On );
if ( bLampClicked && !area.ToggleMain() && area.MainEntry() )
	Tooltip( area.MainEntry()->DisabledReason() );   // greyed out or locked at launch
```

Main switch: Frame generation, Motion blur, HUD, Crosshair, Zoom, Null binds, Autoclicker, True Sens,
HDR, Steam Overlay, Frame limiter, Cursor, Shaders. State only: Audio
effects (a preset is on).

`Area::MainGreysRows()`: while the main switch is off every other row that can be set is greyed
with "Works once <title of the main switch> is on"; no row needs its own condition for it.
`Area::Tag( fn )` is a short word for the navigation ("72 fps", "2 on", "" = none).

## 8. Pictures

A row or an area declares **which** picture belongs to it (`.Picture( ui::PictureKind::Thing )`);
`src/Overlay/Pane.{h,cpp}` draws it on top of the right column. The pane has one size per window
(480 x 270 base units at 1920x1080, always 16:9), so a picture is drawn for that one shape.
**One function per kind, one line in the table `kViews`.** To add or replace one:

```cpp
// src/Overlay/PaneMyThing.cpp (add it to src/meson.build), declared above kViews in Pane.cpp
void View_MyThing( Pane &p )                          // base units from the pane's top left
{
	const float x = p.Glide( "x", Value() * p.w );    // follows a setting in 0.24 s
	p.Rect( 0, 0, x, p.h * p.Seg( 0, .6f ), Col( Role::AccentBase ), 3 );   // appears
	p.Label( 10, 10, "What it shows" );
	p.Tip( 0, 0, x, p.h, "The blue part", "What it means." );   // named under the pointer, "?"
	if ( const auto d = p.Grab( "edge", x - 8, 0, 16, p.h, Value() ) )
		SetValue( d.v + d.dx / p.w );
}
{ PictureKind::MyThing, View_MyThing, /*bPlain*/ true },   // the line in kViews
```

- `bPlain`: a drawing on its own dark ground. Otherwise it stands on the running game:
  `p.Game( p.Cover() )`, `Whole()`, `Fit()`, or `Pixels()` for whole game pixels; it returns false,
  and has said why, when there is no picture.
- The fourth column `fnGame` says the picture **is** the game (so pressing it shows the game without
  the menu). `Why:` on a drawing that press would make no sense, so only the game itself has it.
- `p.sSel` is the selected row. A picture reads the settings each frame and never keeps a copy.
- `p.Now()` only for what moves by itself: it asks for the next frame and stands still unless
  Animations is Full.
- A kind without a line shows the game. `View_Old<Kind>` is the stand-in: the picture of the menu
  before this one (`Pictures.cpp`), until the kind has its own function. When the last user of a
  `Pictures*.cpp` painter is gone, delete the painter.

The pictures with the game or this menu in them (`src/Overlay/PaneGame.cpp`, `PaneMenu.cpp`):

| `PictureKind` | Shows | From |
| --- | --- | --- |
| `LiveCompare`, `SharpCompare`, `AdaptiveBrightness` | the game before and after the Shaders effects, line to drag, right click: middle; a "sharp" row shows whole game pixels | live picture |
| `SplitPreview` | the whole game as "Preview (split screen)" shows it | live picture |
| `Hud` | the HUD in its corner in real size (the plain number enlarged), drag it anywhere, margins while they are set | `HudPreview.h` |
| `Crosshair`, `CrosshairHide` | the real crosshair pixels over game pixels, one whole factor; five moments of hiding | `Crosshair_Pixels()` |
| `Zoom`, `Aim` | the lens in its shape, size and factor; how far the aim moves | `Zoom.h`'s sizes, live picture |
| `UiBox` | the UI protection box in game pixels, or stand-ins for a HUD (Whole screen, Static HUD protection) | `fghost::UiBoxPixels()` |
| `Pixels` | a small example game enlarged with the chosen filter | `PaneFx.h` |
| `Scaling` | the game inside the screen; dashed: its own size | `ComputeScalerRatios()` |
| `Cursor` | every shape in the chosen colours, a click takes one, real size below | `CursorArt.h` |
| `Menu` | this menu in small with its real measures | the Shell's constants, `RailOrder()` |
| `Window`, `ToastPlacement` | margin, blur, darkening, opacity; where a message goes, a click places it | theme values, `MessageOutline()` |

`p.GamePart( p.In( x, y, w, h ), ... )` puts the game into any rectangle of the picture. `PaneFx.h` draws
the game's picture through a filter or by its difference to what is below it (the Inverted HUD); its pipelines
are made on a thread of their own, until then `Begin()` is false and the plain picture is drawn. `Why` no
FSR or NIS in the live picture itself: it is taken before the scaling, so `Pixels` runs the filter on an example.
NIS there is a stand-in: edge-directed enlarging with a strong clamped sharpening, not the NIS code.

The older painters behind `Pictures_Size()` / `Pictures_Draw()` work in any rectangle:

| `PictureKind` | Shows | Data | Works from | Good at |
| --- | --- | --- | --- | --- |
| `Delay` | the latency monitor: measured total as a large number, bar of the measured parts, estimates hatched with "~", one line per module, the last 240 frames | `delayprofile::Explain()`, `Frames()` | 240 x 200 | 420 x 420, or 900 x 300 (modules and history side by side) |
| `DelayLine` | the same in one line: bar, total, estimate | same | 60 x 16 | a page's edge |
| `FrameGen` | timeline: game frames, real and generated frames on screen, the hold | settings; rate and hold from the pacer while it generates | 240 x 110 | 480 x 200 and wider |
| `FrameTiming` | game frames meeting refreshes with the limit, VRR, V-Sync or tearing; skipped frames hollow | settings, the game's median frame time | 240 x 100 | 480 x 180 and wider |
| `MotionBlur` | the averaged moments and their weights | settings, the game's rate | 240 x 100 | 480 x 180 |
| `AudioCurve` | loudness out for loudness in | settings (static, no live point) | 240 x 140 | 420 x 260 |
| `HdrCurve` | how bright regular and HDR content is shown, in nits | colour management | 240 x 150 | 420 x 260 |
| `NullBinds` | hand and game while two opposite keys are held; hatched: the random part | settings | 240 x 110 | 420 x 200 |
| `Autoclicker` | the click train | settings | 160 x 60 | 420 x 110 |
| `TrueSens` | mouse way for one turn: Low, High, this game without and with the multiplier | True Sens values | 240 x 110 | 420 x 160 |

Rules they follow, for a new one too:

- `src/Overlay/PicturesKit.h` has the shared strokes: ground, caption, legend box, hatching,
  dashes, arrow, large number. Its three constants (`kGround`, `kRound`, `kNumberScale`) and the
  colour roles are all a theme has to touch. The arithmetic is in `PictureMath.h`, with unit tests.
- **Hatching means estimate**, solid means measured. Nothing measured and estimated is added up;
  `Explain()` decides what is what.
- A picture computed from settings says **"Schematic"** in its caption, and an assumed rate says
  "e.g.". `Why:` evenly spaced marks look like a recording and would be taken for one.
- Delay values freeze when the menu opens. `Pictures_PlayEnded()` notes the settings of that
  moment; what was changed since is marked, and the total says it is from before the change.
- Something switched off is drawn dimmed with "Off." in front, not hidden.
- `config::LiveSettings()` is the settings to read every frame: a reference, rebuilt only after a
  write. Never write it back; panels keep using `ResolvedSettings()`.
- Nothing is computed, copied or allocated for a picture that is not drawn.

To look at them at any size: `gamescopectl overlay_e2_picture "<number>|all <w> <h>"` over the open
menu (numbers are the enumerators in order, `off` clears).

## 9. The live game picture

`src/Overlay/LiveView.h`, behaviour and cost in [live-picture.md](../features/live-picture.md). It runs at the
game's rate, is as sharp as it is drawn, and works for HDR games. Call it in every frame the picture is shown;
when the calls stop, so does the copying.

**One call draws it** and fades it in when it first arrives:

```cpp
const auto d = overlay::LiveView_Draw( pDl, rc, { .flRounding = Px( 12.0f ), .nRounding = ImDrawFlags_RoundCornersTop } );
if ( !d.bDrawn )
	PaintGround( rc );                                          // starting, or nothing (d.pPicture->pszReason)
else if ( d.eStatus == overlay::LiveStatus::Still )
	Caption( "A still from when the menu opened." );
```

| `LiveDraw` field | Does |
|---|---|
| `bCover` | true (default): fill `rc`, cut what is over; false: the whole game, centred, `d.rc` is where |
| `flZoom`, `vCenter` | output pixels per game pixel around a point (0..1 of the game): the enlarged views. Hard squares, on whole game pixels; `bSmooth` for soft ones. `1.0f` = real pixels |
| `flSplit` | left of it without the Shaders effects; `d.pPicture->bEffects` says whether they differ |
| `flRounding`, `nRounding`, `col` | corners, tint and opacity |
| `pszId` | a name for each enlarged view if one window has several (4 at most) |

`d.ToScreen( gamePixel )` places a drawing on the picture (crosshair, box, pixel grid: every `d.flZoom` pixels
from `d.rc.Min` on), `d.rcGame` are the game pixels seen.

**Successive frames**, for Frame generation and Motion blur:

```cpp
for ( const auto &f : overlay::LiveView_Frames( overlay::LiveFrames::Shown, 6, ImVec2( w, h ) ) )
	pDl->AddImage( f.tex, a, b, ImVec2( 0, 0 ), f.uvMax, f.bMade ? kMadeTint : IM_COL32_WHITE );   // f.ulNs: when
```

`LiveFrames::Game` is what the game drew, `Shown` what the screen got. Oldest first, fewer while it fills.
`flEveryMs` spaces them, `bHold` stops filling and keeps what is there.

**For a painter of its own:** `LiveView_GetWhole( sizeDrawn )` and `LiveView_GetRegion( name, center, gamePixels )`
return a `LivePicture` with the two textures; `p.Uv( gamePixel )` finds a point in them. Test `p.Has()` and
`p.eStatus`, not only `bReady` (which is `Live`).

The older calls stay: `LiveView_Get( LiveSource )` and `LiveView_DrawCompare( rc, fl )`, which returns where the
picture landed, for a divider of your own; `PictureKind::LiveCompare` has one already.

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
A hidden row is found too when `Entry::LeadsTo( id )` (or `PartOf()`) names the row that decides
about it: the item's `sId` is that row, `PaletteItem::sHiddenId` the one searched for. A hidden
row without either is not found.

## 12. The page: cards, parts, short texts (2026-12-25)

All optional. A setting registered with one declaration and nothing else gets a card named after
its registry group, its first help sentence under its name, and its place in the search.

```cpp
a.Choice( "image.filter", "Filter", bind, kOpts, n )      // Option{ value, label, "one line about it" }
    .Help( "The whole explanation." )                    // behind "More" when Short() is set
    .Short( "The same in plain, few words." )
    .Brief( "Few words under the name" );
a.Slider( "framegen.ui_box_height", "Box size", bind )
    .PartOf( "framegen.ui_protection" )                  // not on the page: under that row, right column
    .OnRow( " box" );                                    // and as text beside that row's control
a.Card( "Smoothing", { "framegen.mode", "framegen.multiplier" }, 0 )
    .Caption( "one short line" ).Head( "a.switch" ).Folds( /*bStartsOpen*/ false ).Wide()
    .Draws( CardPicture::FrameGenCost ).Grid( "hud.module_" );
for ( const ui::CardView &c : a.Cards() ) ...             // what a page painter walks
```

- **`Area::Cards()`** is the page as it stands: declared cards, then one card per registry group
  for every row none of them names. The main switch and parts are left out, empty cards are not
  returned, a first card that only repeats the page's name has no name. Nothing can be lost by
  forgetting a row in a card. A test checks that declared ids exist (`UnknownCardId()`).
- **`PartOf( id )`** keeps the row's own id. `Why:` a Param's id is built from its parent's, so
  moving a setting under another row that way would rename it for the search, `ui_snapshot` and the
  docs. The parent lists them with `Parts()`; `RowPart()` / `RowParam()` is the one to show on the
  parent's row now. A part has no parts.
- **`Alpha( id )`** on a colour: that row is the colour picker's last slider and is in no list.
- **`NoEffectWhen( fn )`**: one line why a row that can be changed does nothing right now.
- **`VerbText( fn )`** and **`NextStepWhen( fn )`** on an Action: the button's text when it changes with the
  state ("Record" / "Record again"), and whether it is what the user does next (filled with the accent).
- **`Fact::sNote`**: the sentence below a `Live()` line, for `RowStyle::Ways`. A fact without a label is not
  drawn.
- **`Style( RowStyle )`**: a row that wants more than a line (tiles, a wide bar, a small screen, the
  delay profiler). A painter that does not know a style draws the plain row.
- New `PictureKind`s without a painter have size 0 (`Pictures.cpp`'s `default`), which means "show
  the game".
