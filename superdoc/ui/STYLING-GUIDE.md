# Styling guide

How the settings menu (the **Shell**, `src/Overlay/UI/`) looks, and what a new part of it must do.
The framework is on [../features/overlay-shell.md](../features/overlay-shell.md), the parts a new
setting can use on [THEME-API.md](THEME-API.md). The look is the approved design of 2026-12-25; the
notes on earlier looks (`superdoc/planning/ui-design-guide.md`, `planning/redesign/`) are history, not
a reference.

**The idea.** A calm list of cards in the middle, one line per setting, and beside it a picture that
shows what the page or the selected setting does. Grounds separate things, not lines or frames.
Colour means state. Nothing is written twice on one screen.

**The rule behind all rules:** ask for a colour by `Role`, for text by `TypeRole`, for a time by a
`tok::kDur...` through `MotionDuration()`, and pass every size through `u()` / `Px()`. `Why:` hue,
UI scale, compact mode and Animations then work by themselves, and a fix is one edit.

## Adding a setting

Declare it once in its area's `*_RegisterArea()`. The row, the right column and the search all come
from that. Nothing else is needed; everything marked optional only makes it nicer.

```cpp
ui::Area &a = reg.Add( "system.example", "Example", ui::Section::System );
a.Group( "Look" );
a.Slider( "example.opacity", "Opacity",
          ui::AnyBind::Of<float>( []{ return s_fOpacity; },
                                  []( float f ){ s_fOpacity = f; QueueSave(); } ) )
    .Range( 0.0f, 1.0f ).Step( 0.05f ).Unit( "%" )
    .Key( "overlay.example.opacity" ).Default( 1.0f )
    .Help( "How opaque the example is." )                   // required
    .Keywords( "transparency alpha see-through" )           // optional, for the search
    .Brief( "How much shines through" )                     // optional: the line under the name
    .Picture( ui::PictureKind::Window );                    // optional: the picture for this row
a.Card( "Look", { "example.opacity" } );                    // optional: which card, in which order
```

- Without a card it lands in a card named after its group; without `.Brief()` the first sentence of
  the help stands under its name; without a picture the game is shown. Nothing can get lost.
- Do NOT draw from a panel file. If a kind of row is missing, extend `Registry.h`. `Why:` the escape
  hatch that existed once took keyboard, search and scale away from whatever used it.
- Do NOT omit `.Help()`, reuse an id, give a Param a dotted leaf or exceed `ParamBudget()` Params:
  each aborts at startup.
- A row that cannot be used **says why** (`.DisabledUnless( fn, "reason" )`; a second cause:
  `.AlsoDisabledUnless()`; a launch option: `.LockedByLaunchOption()`). A row that has **no meaning**
  in the current state is not there at all (`.ShownWhen( fn )`), with `.LeadsTo( fn )` so the search
  still finds it. `Why:` the owner wants no grey rows that belong to another choice.
- A setting that only refines another one is `.PartOf( id )` that one: it stands in the right column.
- `Note` is running text on the page, one or two sentences; `.Tone()` makes it orange. `Facts` is
  one short value. Neither is a setting.
- `.Confirm( "question" )` on everything that destroys something. `Why`, the user: *"There can be a
  button for it, but never delete configs automatically."*
- Every text in the menu says **Gamescope-Ritz**; paths, keys, commands and app ids keep their names.

## Words

- Name: what it is, 1 to 3 words, normal case. Line under it: what it does, at most about seven
  words, no full stop.
- Description (`.Help()`): one short, fluent text that tells the user why they would want the
  setting and whether they need it, about 300 characters at most. No mechanism, no measured
  times; details go to `superdoc/`. Leave `.Short()` out, so this one text is all there is.
  `Why:` the owner, 2026-12-29: the long ones were not worth reading.
- State the effect, not the mechanism. No sales words, no comparison that is not true everywhere
  (Motion version 3 is never "the most fluid").
- Reasons are whole sentences with a way out: "Works once Frame generation is on".
- Numbers: a multiplication sign for factors, a space before units, whole percent. `ValueTextOf()`
  formats every value everywhere; a row may add `.ValueText()`.

## Colour

```cpp
const ImU32 col = ui::Col( ui::Role::TextBody );   // a job, never "white at 76 %"
const ImU32 off = ui::Dim( col );                  // x0.55: cannot be used
```

- **Everything comes from one hue** (`overlay.accent_hue`): grounds, text and accent. `Colors.h`
  lists the roles, `Colors.cpp` the rules. The surfaces' hue moves a little away from the accent and
  their tint is halved around yellow, where a dark surface would look dirty.
- **The accent is state**: switch on, slider fill, chosen option, selected row, link, the filled part
  of a lit page icon. Never decoration.
- **Grounds**: window (its opacity is a setting) > card > field > hovered field. What floats
  (dropdown, dialog, search, explanation) is solid: text over moving text cannot be read.
- **The rim** (`Role::Rim`, 1 px, 5 % white) is the only outline there is. `Role::Line` separates rows.
- `Danger` is for buttons that destroy, `Warn` for states that need a look.
- The colours of the delay (`Delay...`) mean one cause each, everywhere, and nothing else.
- `Col()` on a literal is allowed in two places: `glyph::kWarnDotColor` and what shows the user's own
  colours (crosshair, cursor, picker).
- Every colour that can be chosen uses the one picker (`ShellPicker.cpp`). Codes are monospaced, so
  they do not jump while dragging: `#RRGGBB`, `#RRGGBBAA` where there is an opacity.

## Type

Roles in `Tokens.h`, sizes in `Tokens.cpp`: two per role, the second for small windows
(`SetCompact()`). One sans family; Mono only for `Code` (colour codes, keys of the config, log lines)
and `Key` (keycaps).

- Weight 400 and 500. 600 is the program's name and nothing else.
- Values have even digits (`TypeSpec`'s last field), so a changing number does not tremble.
  They are the face's own digits of one width, cut into two small files
  (`fonts/Geist-*-Digits.ttf`, glyphs at U+E030) and merged into the menu's faces.
- Every text goes through `kit::Text()`, whose `pos.y` is the **base line**; `kit::Baseline()` gives
  it for a line centred at a height. It kerns (`fonts::Kern()`, the face's own pairs) and sizes in
  quarter pixels. `Why:` ImGui kerns nothing and rounds sizes and advances to whole pixels, which
  made text 3 to 5 % wider than designed and up to 2 px too low. So measure with
  `MeasureText()`/`kit::TextWidth()`, never with `CalcTextSizeA()`.
- `kit::WrapAt()` keeps a number and its unit (%, ms, fps, Hz, px) on one line.
- Normal case everywhere, no capitals for headings. `Why:` weight and place already say it.
- Smallest size 12.5 px at 1080p and UI scale 1.
- Text that does not fit ends in "..." (`DrawText`), a name may shrink first. Both show the whole
  text under the pointer.
- `Fonts.cpp` bakes Basic Latin, Latin-1 and the few signs listed there. Every other mark is drawn
  (`kit::ChevronDown`, `Cross`, `ArrowBack`, `Icons.cpp`). No icon font: it would be baked again at
  every scale.

## Sizes

- **Base units**: 1 = 1 px at 1080p and UI scale 1. `u( x )` converts, `ur( x )` rounds to whole px:
  use it for edges. A 1 px rule is `Hairline()`, never `Px( 1 )`.
- Where window, rail, list, right column and rows stand is decided in **one** place, `Frame.h`, tested
  without a window. Do NOT compute a second time how wide something is.
- Row heights are steps (roomy 64 to 56 with the short explanation, tight 44 to 40 without); the page
  takes the largest that fits (`PlanColumn()`). Text that wraps makes its row higher.
- **Sliders in one block have one width** (`SliderFor()`), and everything set in a row ends at the
  same right edge.
- Radii: window 16, card 12, dropdown 10, field 9, small things 7.
- Corners, gaps and paddings are literals at their one call site, in base units, as in the design's
  sheet; only what several files share is in `tok::`.
- It must work from 1280x720 to 3840x2160 and in 21:9, at UI scale 0.5 to 2. The **UI scale changes
  only the inside** of the window, never its size. Export and Import alone get smaller where they would not
  fit (`LargeModalScale()`).

## Parts

- **Everything that can be pressed is a `Press( id, rect )`**, or a control from `ShellControl.cpp`.
  What is drawn is what can be hit. `s_bInput` blocks presses under something that floats; do not
  test the mouse by hand.
- Switch for on and off. A checkbox only in the trees of the Export and Import dialogs: a switch cannot be half on.
- A `Choice` is drawn as segments if it has 2 to 5 options of at most 12 letters and there is room,
  else as a dropdown (`IsSegmented()`). A caller does not pick; `.Segmented()` / `.Dropdown()` only for
  a good reason. An option can explain itself: `Option{ value, label, "one line" }`.
- A number can be typed: press it, Enter takes it, Esc gives up. Typed numbers are clamped, not snapped.
  The colour picker's code and numbers too: 3, 4, 6 or 8 digits, with or without #.
- A value that is not the default has a small arrow in front, a press resets it. In a game profile an
  arrow up means "comes from the parent".
- **One scroll bar** (`shell::ScrollBar()`: page, Log, search and Launcher): 4 wide, thumb at least 32 long, but at
  least 14 to catch. The thumb is held where it was caught, the pointer may leave the bar; the track beside it pages
  towards the pointer, again and again while held. Never draw one that is only a picture. What scrolls without a bar
  (left and right column, dropdowns, boxes of a dialog) says so with its soft edges.
- **What opens scrolls into view** (`Scroll::Reveal`), and opens where the pointer is.
- The ground of a row of tiles or of a full-width control reaches equally far on all four sides of it (`Pad()`);
  with no name line above, it rises into the card's heading (`Opt::bRise`, `ShellList.cpp`).
- Lists in the middle have separator lines between rows (a setting); the right column has none.
- Anything that resizes the menu while it is dragged goes through `controls::DeferToRelease()`: or the
  slider moves away from under the pointer (the user: *"it is almost impossible, to adjust"*).
- **Dialogs** (`OpenModal()`, `Dialog.cpp`): width 440; Export and Import, with lists and text
  to read, are large (`bLarge`, most of the menu). The button says the verb
  ("Delete profile"), not "OK". `fnPrimaryEnabled` for "not yet", `fnValidate` for "no, because".
  The field the dialog is for has the keyboard at once. Names stand without quotes. A deletion says
  what will be lost, not "Are you sure?".
- **A click beside** what floats closes it, through `controls::ClickBeside()` only: never the click that
  opened it, nor the second one of a double click.
- **Pictures**: [THEME-API.md](THEME-API.md) section 8. Real data, or it says "e.g.". Hatched means
  estimated. If the design shows a game, it is the running game.
- **Icons** of pages: `Icons.cpp`, strokes 1.5 on a 24 grid, one filled part (`bHeart`) that takes the
  accent while the page is on.

## Motion

| Constant | s | For |
| --- | --- | --- |
| `kDurState` | .09 | hover |
| `kDurPopOut` | .13 | something floating goes |
| `kDurKnob` | .15 | a switch's knob |
| `kDurRegion` | .16 | the menu closes, a picture appears |
| `kDurGlide` | .18 | the rail's highlight, the field behind an option, what folds |
| `kDurPopIn` | .18 | something floating comes |
| `kDurSurface` | .24 | the menu opens, a value in a picture |

```cpp
const float x = kit::Glide( id, bOn ? 1.0f : 0.0f, tok::kDurKnob );   // from where it is, any time
const float h = kit::Hover( id, hit.bHover );
```

- One easing, `Ease()` = 1 - (1 - t)^3. `Glide()` starts from where it is, so a change of mind in the
  middle turns around instead of jumping.
- **What the hand moves follows at once**: a dragged slider, a scrollbar, a typed letter have no
  animation. Only what follows from it glides.
- `MotionDuration( s, Motion::Move | Fade )` is in `Glide()`: Reduced keeps fades of at most .09 s and
  drops movement, Off drops both. Test all three.
- Something that moves asks for the next frame (`kit::NoteMoving()`, done by `Glide()`), something that
  stands does not. A menu at rest over a still game draws nothing.
- Do NOT use a fixed step per frame: 240 Hz would be four times as fast as 60 Hz.

### Less than a pixel (2026-12-26)

The user: *"do everything with some nice subpixel moving, so it actually shifts around nicely and is as
precise as possible even though the screen resolution doesn't give that preciseness"*. The rule: **what
stands is on whole pixels, what moves is not.** One helper, `kit::Slide` (`UI/Kit.h`):

```cpp
const kit::Slide slide( ImVec2( 0.0f, kit::Glide( id, y, tok::kDurGlide ) - y ) );   // what is still missing
DrawCard( x, y );                                                                    // where it ENDS
```

- Lay a thing out where it ends, on whole pixels as ever, and slide it from there. Everything drawn while
  the Slide lives is moved, text included, and the movement ends exactly on the pixel. At rest the Slide
  does nothing at all, so nothing that stands looks different. Clip rectangles pushed meanwhile come along
  with a soft edge (`ApplyFades()` cuts it; the renderer can only cut whole pixels).
- Scrolling: content at `scroll.Pos()`, inside `kit::Slide slide( scroll.Rest() );`, and `slide.End()`
  before `FadeEdges()`. Never `std::round( scroll.flPos )` alone.
- Rectangles: `kit::Box()`, not `AddRectFilled()`. ImGui cuts a rectangle without rounding at whole pixels;
  Box makes its edges soft in a Slide. `flFree` 1: a value bar that has its true length also at rest.
  Rounded rectangles, circles and lines are exact anyway. Parts that touch each other: let them overlap or
  leave a gap, two soft edges on one pixel let the ground through.
- Pictures (`Pane`) do it by themselves: a rectangle or a line of text that is somewhere else than in the
  last frame while something glides stands between pixels, everything else stays crisp.
- `Why text slides too:` looked at in quarter pixels, a line is only a little softer half way between two
  pixels and does not shimmer, while a text that hops on a card that glides is plainly visible.
- Not for the HUD and the crosshair over the game: their pixels are chosen.

## Before you finish

1. Screenshots at 1280x720, 1920x1080, 3440x1440 and 3840x2160, UI scale 0.5, 1, 2, and once with a
   yellow hue (90): where contrast is weakest.
2. `scripts/gentle-build.sh --test`: `test_overlay_ui.cpp` pins the laws, the frame and the rail,
   `test_overlay_atoms.cpp` the behaviour of the controls.
3. Use it with the keyboard only: Tab, arrows, Space, Enter, Esc.
