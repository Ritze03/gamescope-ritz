# Theme API: the parts of the menu behind its look

Scale, defaults, motion, delay data, pictures and what a page can declare. Built theme-neutral
(2026-12-24) for several designs; the menu of 2026-12-25 uses all of it. How to register a setting is unchanged
([overlay-shell.md](../features/overlay-shell.md)): one declaration, found by the search by
itself; every marker below is optional.

## Rules for every branch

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
const peek::Row row( sKey, rc.Min, rc.Max, vPad );   // everything drawn in its lifetime can stay
peek::Hold();                              // the right button drags a slider of that row
peek::Look();                              // nothing stays: V, or a pressed picture
const float fl = peek::Amount();           // 0 menu .. 1 only the game and the row
a.SeenInGame();   entry.SeenInGame( false );   // registry markers: area, row
entry.BigSlider();                             // a sub-row drawn with the large slider in the right column
```

Everything not inside a `Row` or `Keep` fades without knowing about it.

## 4. Animations

`src/Overlay/UI/Tokens.h`. Appearance > Animations: Full, Reduced, Off. Every duration goes through
`MotionDuration( seconds, Motion::Move | Motion::Fade )`: Reduced keeps fades (at most 0.09 s) and
drops movement, Off drops both. `kit::Glide()` does it by itself. What moves goes through `kit::Slide`
(STYLING-GUIDE, "Less than a pixel").

```cpp
const float flOpen = kit::Glide( id, bOpen ? 1.0f : 0.0f, tok::kDurGlide );                 // moves
const float flTint = kit::Glide( id2, bHover ? 1.0f : 0.0f, tok::kDurState, Motion::Fade ); // fades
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
`Explain( Snapshot, Switches )` gives one `Entry` per cause with its `Kind`; the `Added` ones are the
total, `Outside` (the desktop) stands beside every sum, `Off` and `NoData` have no number (`pszNote`).

```cpp
namespace dp = delayprofile;
const dp::Snapshot play = dp::Global().Read();                 // frozen while the menu is open
const dp::Snapshot s = dp::InMenu().Live( play );              // DelayMenu.h: gliding; Steady(): every 2 s
const dp::Switches now{ vblank_measured_lead, cv_ritz_low_latency_output };   // as set now
const dp::Breakdown b = dp::Explain( s, now );                 // b.flTotal < 0: nothing measured yet
for ( dp::Id id : dp::kCauses )                                // in the order in time
	if ( const dp::Entry &e = b[ id ]; e.nTenths > 0 )         // a cause of 0 is left out
		Part( e.flMs / b.flWithout, e.nTenths, e.pszShort );   // solid
for ( const dp::Saving &x : b.aSavings )                       // wake-up, output
	if ( x.bOn && x.nTenths > 0 )
		Gone( x.flMs / b.flWithout, x.nTenths );               // outlined: nTotal + nSaved = nWithout
dp::Step a[ dp::kSteps ];
const size_t n = dp::Steps( b, s, dp::Id::Draw, a );           // its stages; 0: nothing to open
for ( size_t i = 0; i < n; i++ )
	Bar( a[ i ].flAt, a[ i ].flMs, a[ i ].nTenths, a[ i ].szLabel, a[ i ].szText, a[ i ].pszGo );
std::string sIn = dp::Summary( a, n );                         // "Upscaling 0.6, Shaders 0.3, HUD 0.1"
dp::Menu::Point h[ dp::kHistory ];
size_t m = dp::InMenu().History( h );                          // the last seconds, a value per cause
```

- **Print `nTenths`** (tenths of a ms: `%d.%d`), not `flMs`: stages add up to their cause, the causes to
  `nTotal`, and `nTotal + nSaved = nWithout`, in every switch position. Separately rounded numbers would not.
  **Draw with `flMs`**: a bar glides by fractions of a pixel, tenths would make it jump.
- An `Entry` also has a word for inside a bar (`pszShort`), one line of what happens there (`szText`,
  changes with the state), the row or area that changes it (`pszGo`, `pszGoLabel`) and a tooltip (`pszTip`).
- A `Saving` says what to print in `eNumber`: `Saves` ("~1.4 ms", or "would save" if `!bOn`;
  `bAtLeast`: a lower bound), `Nothing` ("0 ms"), `WordsOnly` and `Unknown` (no number). `szWhy` always has
  the reason, also for `Unknown`: "unknown until switched on", or, if the host does not report how it shows
  pictures (`Snapshot::eShown`, headless hosts), "your desktop does not report when pictures show". Print `szWhy` as it
  is; Waiting's `szText` uses the same words then. `UltraSaves( s )` is the number for Ultra low latency.
- `b.bWorkedOut`: a switch differs from what was measured, so every number carries "~". `s.bFgUnknown`: Frame
  generation was changed and is paused by the menu, so it is not in the total: say so.
- `b[ Id::Host ]`: "Then your desktop, ~x ms". `NoData`: "not reported" (`bHostMissing`); `Off`: no
  desktop (DRM), leave the line out. `s.flMenu`: what the open menu costs, beside every sum too.
- Frame generation's own page prints `panetime::FrameGenAdds()` and nothing else.

Before the first picture everything is `NoData`. `src/FrameTimes.h` is live, runs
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
`Area::AlsoUsedBy( fn, help, { ids } )`: these rows stay usable while `fn` says something else uses
them (Frame generation's rows while Motion blur is on); `help` is added to their help text.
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
- The "?" stands at the bottom right and moves to a free corner (top right, bottom left, top left) when
  a text, a label or a named part (`p.Tip`) lies there; what fills half of the pane does not count. A
  picture calls `p.Keep( x, y, w, h )` for anything else that must stay visible. It moves only after
  0.3 s, so a glide past it does nothing, never during a drag, and stays where it is while that corner
  is free (`pictures::HelpCorner()`).
- `p.Now()` only for what moves by itself: it asks for the next frame and stands still unless
  Animations is Full.
- A kind without a line shows the game. `Area::AtRest( kind )` is what the page shows while nothing is
  selected, if that differs from its rows' picture.

Pictures about input, sound and colour (`PaneInput.cpp`, `PaneOther.cpp`):

| Kind | Shows | Note |
| --- | --- | --- |
| `Keyboard` | keyboard and mouse, used keys lit, the selected action's keys strong; the held keys while a chord is recorded | [keybinds.md](../features/keybinds.md) |
| `Autoclicker`, `NullBinds` | one second of clicks; what is pressed and what the game gets | the selected pair (W/S) switches the keys |
| `TrueSens`, `RecordSteps` | the hand movement of one turn, three bars; the three steps of a recording, animated | |
| `AudioCurve`, `Envelope` | loudness in and out, with the game's level now as a point; the volume while a loud sound plays | [audio-dynamics.md](../features/audio-dynamics.md) |
| `HdrCurve`, `Gamut` | brightness in nits; the colour triangle of normal content beside the real one of the screen | the compositor's own colour arithmetic |
| `Ramp` | from which error on Frame generation shows the real frame, every level thin, the chosen one bold | V3 and V4 have no levels: one line |
| `About` | icon, name, version | |
| `ColorPicker` | the picker's field or sliders | |

The pictures about frames and time. `PaneTime.h` has what they share: `GameRate()` (the median of the
last frames, "e.g." without one), `FreeRunning()` (frame times from when no limit held the game),
`LimitFps()`, `RefreshHz()`, `FrameGenNow()` and `HeldNow()` (smoothed like the HUD's number), and `SetRow()` for a click that changes a setting.

| `PictureKind` | File | Shows | Real, and what is only an example |
| --- | --- | --- | --- |
| `FrameGen` | `PaneFrames.cpp` | what the game draws, what you see and when; the case of the selected row (cursor, refresh, GPU limit) | `LiveView_Frames( Game )` above; below, the last six pictures that were on the screen (`Shown`), each put where the measured hold says, and which of them are made says `pictures::ShownAt()`; further ones, and a case that is not happening, are mixed from the two game frames around them. With Smoothness all of them are made |
| `Cost` | same | graphics card time per Motion version, a click picks one | the documented table (RX 7900 XTX, 1080p, 2x); this card's own time in the pointer's card |
| `DebugViews` | same | the test views on the game | game picture; map, health bar and count are a stand-in HUD |
| `MouseTurn` | same | how far Mouse warp turns the picture | game picture, the pacer's own Dynamic rule and the game's rate; the mouse way is an example |
| `MotionBlur` | same | the moments that are mixed, with their weights | game picture mixed with itself, moved sideways as in a turn |
| `FrameTiming` | `PaneTiming.cpp` | ready, waiting, drawing, head start, on the screen | the paint loop's rules at the measured refresh, rate, lead and drawing time; for Auto V-Sync a game faster than the screen |
| `Rate` | same | the screen's refresh and the one the game is told | both real |
| `Pace` | same | frames without and with the limit, frame budget | the game's own frame times; what it needs only once it ran without a limit, or is slower than it |
| `NumberTrace` | same | the HUD's number against the real rate | the last three seconds, the number worked out by `fpsmath`; without a game an example that says so |

`DelayView.h` draws the delay outside the pane ([delay-profiler.md](../features/delay-profiler.md)):
`DelayCard()` for `CardPicture::DelayShort`, the page's `DelayProfiler`, `DelayHistory`, `DelaySavings` and
`DelayOutside`, and `FrameGenCost`, `DelayHeader()` for the top bar, `DelaySavingLine()` under the three
low-latency switches. All return their size when `bDraw` is
false.

The pictures with the game or this menu in them (`src/Overlay/PaneGame.cpp`, `PaneMenu.cpp`):

| `PictureKind` | Shows | From |
| --- | --- | --- |
| `LiveCompare`, `SharpCompare`, `AdaptiveBrightness` | the game before and after the Shaders effects, line to drag, right click: middle; a "sharp" row shows whole game pixels | live picture |
| `SplitPreview` | the whole game as "Preview (split screen)" shows it | live picture |
| `Hud` | the HUD in its corner enlarged to be readable, to drag while Placement is selected, margins while they are set | `HudPreview.h` |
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
`Blend` mixes a see-through crosshair with the game as the composite does it, measured in the game at opacity
0.5: in linear light, the opacity counted once. `Unsharp` is stronger than the zoom's own filter: `Why:` the lens is a few times smaller
here and the same amount would not be seen; both raise the finest contrast about twofold at most.

Rules they follow, for a new one too:

- Strokes and text come from `Pane` itself; the arithmetic is in `PictureMath.h`, with unit tests.
- **Hatching means estimate**, solid means measured. Nothing measured and estimated is added up;
  `Explain()` decides what is what.
- An assumed rate says "e.g.", and the pointer's card says what is an example. `Why:` evenly spaced
  marks look like a recording and would be taken for one.
- Delay values freeze when the menu opens. `Pictures_PlayEnded()` notes the settings of that
  moment; what was changed since is marked, and the total says it is from before the change.
- Something switched off is drawn dimmed with "Off." in front, not hidden.
- `config::LiveSettings()` is the settings to read every frame: a reference, rebuilt only after a
  write. Never write it back; panels keep using `ResolvedSettings()`.
- Nothing is computed, copied or allocated for a picture that is not drawn.

To look at them at any size: `gamescopectl overlay_e2_picture "<number>|all <w> <h>"` over the open
menu (numbers are the enumerators in order, `off` clears). A fourth word is the selected row
(`"11 508 286 framegen.gpu_limit"`), and `"card <1..3> <w>"` draws a delay card.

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

`d.rcGame` are the game pixels seen, one of them every `d.flZoom` pixels from `d.rc.Min` on: enough to place a
crosshair, a box or a pixel grid.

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

## 10. The "loaded" moment

`src/Overlay/LoadedEvent.{h,cpp}`; what it shows and why:
[notifications.md](../features/notifications.md). `GetLoadedPainter()` returns length, `Paint` and
`WarmGlyphs`; a theme replaces that file only. `ev.bMove` is false when nothing may travel. Every
(font, size) `Paint` uses must also be drawn in `WarmGlyphs`, or the first glyph costs a hitch.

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
    .Brief( "Few words under the name" )
    .TextsWhen( fn, "Other few words", "Other plain words." );   // instead of both while fn() is true
a.Slider( "framegen.ui_box_height", "Box size", bind )
    .PartOf( "framegen.ui_protection" )                  // not on the page: under that row, right column
    .OnRow( " box" );                                    // and as text beside that row's control
a.Card( "Smoothing", { "framegen.mode", "framegen.multiplier" }, 0 )
    .Caption( "one short line" ).Head( "a.switch" ).Folds( /*bStartsOpen*/ false ).Wide()
    .Draws( CardPicture::FrameGenCost ).Grid( "hud.module_" ).SaysWhy().CountsOn();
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
- **`SaysWhy()`** on a card: it says once why rows of it are greyed (`CardView::sReason`, the first reason).
  Only for a card that waits for something on another card (the HUD's Modules). `Why:` elsewhere the greyed
  rows sit right below the switch that is off, and the right column gives the reason anyway.
  **`CountsOn()`**: "2 on" in its heading (`CardView::sCount`; the effects of Shaders, not Preview). Both
  are empty while the page's main switch is off.
- **`DefaultFrom( fn )`**: a default that is not fixed (the accent of a colour that follows it, the screen's
  size). A reset calls the setter with it; a setter that must store "follow" instead asks `ui::IsResetting()`.
- **`FromSettings( fn )`**: this row's value in other settings, for "Default has 72 fps". Only needed where the
  file does not simply hold the row's value (a percentage of a raw level, a switch kept in a word); the rest is
  read from the stored key (`Registry::ParentValue()`, `ValueFromRaw()`).
- **`Alpha( id )`** on a colour: that row is the colour picker's last slider and is in no list.
- **`NoEffectWhen( fn )`**: one line why a row that can be changed does nothing right now, or that something else decides 
  (Auto V-Sync under Adaptive sync, Filter while the game fills the screen).
- **`VerbText( fn )`** and **`NextStepWhen( fn )`** on an Action: the button's text when it changes with the
  state ("Record" / "Record again"), and whether it is what the user does next (filled with the accent).
- **`Fact::sNote`**: the sentence below a `Live()` line, for `RowStyle::Ways`. A fact without a label is not
  drawn.
- **`Style( RowStyle )`**: a row that wants more than a line (tiles, a wide bar, a small screen, the
  delay profiler). A painter that does not know a style draws the plain row.
