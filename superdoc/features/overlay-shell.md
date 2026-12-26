# Overlay shell — the settings menu and its framework (`src/Overlay/UI/`)

The **Shell** (the user's "Click-UI") is the settings menu: a window with a top bar, a rail of pages
on the left, a list of cards in the middle and a right column with a picture. Every setting is
**declared once** in a registry; the row, what the right column says about it and the search all come
from that one declaration. This page is about the framework and the menu's behaviour. The look:
[../ui/STYLING-GUIDE.md](../ui/STYLING-GUIDE.md). Search and Launcher:
[command-palette.md](command-palette.md). What a setting can declare beyond the basics (cards, parts,
pictures, short texts): [../ui/THEME-API.md](../ui/THEME-API.md).

This is the design of 2026-12-25. It replaced a denser one (slab, sheet, Inspector with modes);
`superdoc/planning/ui-design-guide.md` and `superdoc/planning/redesign/` are the record of that time.

## Files

| File | Role |
| --- | --- |
| `Registry.{h,cpp}` | `Registry`, `Area`, `Entry`, `Parameter`, `Kind`, `AnyBind`, the laws, cards, the rail table. No ImGui. |
| `Frame.{h,cpp}` | Where everything stands, for any window size. No ImGui. |
| `Tokens.{h,cpp}`, `Colors.{h,cpp}` | Scale, type roles, durations; colour roles. |
| `Kit.{h,cpp}` | Text, shadows, small marks, numbers that glide, scrolling, the explanation at the pointer. |
| `Shell.{h,cpp}` | The list of areas (`RegisterAll()`), the keyboard, `Draw()`. `Shell.h` is all the rest of the program sees. |
| `ShellState.{h,cpp}` | What is selected, folded, opened; a setting as text; shared declarations of all `Shell*.cpp`. |
| `ShellFrame.cpp`, `ShellList.cpp`, `ShellSide.cpp` | Top bar, rail and page header; the cards; the right column. |
| `ShellKeys.cpp` | The keyboard. |
| `ShellControl.cpp`, `ShellPicker.cpp` | Every control, on rectangles; dropdowns; the colour picker. |
| `ShellSearch.cpp`, `CommandPalette.{h,cpp}` | Search and Launcher, drawn; finding and ranking. |
| `ShellCommands.cpp` | The `overlay_e2_*` console commands. |
| `Controls.{h,cpp}`, `Dialog.cpp` | Dialogs and their controls, clipboard, things put off until a drag ends. |
| `Peek.{h,cpp}`, `PeekState.h` | The menu gets out of the way ([peek.md](peek.md)). |
| `Icons.{h,cpp}` | The drawn page and group icons. |
| `../Pane*.cpp`, `../DelayView.h` | The pictures ([THEME-API.md](../ui/THEME-API.md) section 8). |
| `../Panel*.cpp`, `../Crosshair.cpp`, ... | One `*_RegisterArea( Registry & )` per page. |

`src/Overlay/Palette.{h,cpp}` is the colour palette (accent family, live hue), not the search.

## The registry: one declaration per setting

`Registry::Add( id, title, Section )` returns an `Area`: one page. Its factories are everything a row
can be:

```cpp
ui::Area &a = reg.Add( "input.general", "General", ui::Section::System );
a.Keywords( "input grab cursor keyboard mouse" );
a.Summary( []{ return std::string( "The game holds the pointer" ); } );   // the line under the page's name
a.Group( "Quick toggles" );
a.Switch( "input.force_grab_cursor", "Force grab cursor",
          ui::AnyBind::Of<bool>( []{ return g_bX; }, []( bool b ){ g_bX = b; QueueSave(); } ) )
    .Key( "gamescope.force_grab_cursor" )                 // config key, for "comes from the parent"
    .Help( "What it does, in one or two sentences." )     // REQUIRED
    .Default( false )
    .Keywords( "mouse pointer capture" );
```

| Factory | Notes |
| --- | --- |
| `Switch`, `Slider`, `Stepper` | `.Range()`, `.Step()`, `.Unit()`, `.ZeroMeans()`, `.ValueText()` shape the value. |
| `Choice` | Segments or dropdown, by measurement; an `Option` can carry a line about itself. |
| `Text` | `.Validate()`; `.Chord( action )` makes it a key capture. |
| `Bank` | A mask of chips. |
| `Action` | A button; `.Confirm( question )` makes it ask first. |
| `Meter`, `Facts` | Read-only; no setter exists. |
| `Note` | Running text, read-only: `a.Note( id, title, fnText ).Tone( fn )`. The text is asked for every frame, wraps to the card and makes the row as high as it needs; an empty text takes no room. Not in the search. |
| `Composite` | `Anchor` (nine positions, or `.AnchorPicture()` to drag on a small screen), `Hue`, `Strip`, `Graph`, `Color`, `List`. |
| `Content( fn )` | Lines of text (Log, About); the call site returns data and never draws. |

More per row: `.Param( leaf, title, bind )` (a value of that row, shown in the right column), `.Live(
leaf, fn )` (a read-only line there), `.DisabledUnless( fn, reason )`, `.AlsoDisabledUnless()`,
`.LockedByLaunchOption()` ([launch-option-lock.md](launch-option-lock.md)), `.ShownWhen()`,
`.WarnWhen()`, `.StatusWhen()`, `.InspectorVerb()`, `.InspectorSwitch()`, `.Items()` and list verbs.
Per page: `.MainSwitch( id )` / `.OnState( fn )`, `.Card()`, `.Picture()`, `.SeenInGame()`,
`.AvailableWhen()`, `.WarnWhen()`, `.Tag()`, `.FollowsTail()`, and `Area::Rebuilds()` for pages whose
rows come and go (the Mixer).

### The four laws (enforced at registration)

`RegisterAll()` runs once at startup; a violation prints and aborts (`ReportViolation()`), so a
broken registry cannot reach a user. Tests catch violations with a `LawRecorder` instead.

1. **Prefix law** — a `Param`'s id is synthesised as `<parent>.<leaf>`; a caller cannot name an
   unrelated setting.
2. **Param budget** — one row owns at most `ParamBudget()` params (`kParamBudget`, `Registry.cpp`,
   currently 10). The enum value is still `Law::SixBudget` and the header calls it "the six
   budget" for historical reasons: the ceiling was raised 6 → 7 → 8 → 10 (last for Adaptive
   Brightness V2's darkening params), the name was not. `Why:` it is a ceiling on "how much a row
   can hide", and the right column scrolls, so a full
   row costs nothing.
3. **Id uniqueness** — every Entry and Param id is unique registry-wide (`ClaimId()`).
4. **Help is required** — `.Help()` must be called with non-empty text (checked in `SelfTest()`,
   after the fluent chain is complete). A `DisabledUnless()` with an empty reason is its own
   violation (`Law::ReasonRequired`).

Two guarantees are enforced by the type system instead, which is stronger than a runtime check:
**one level** (`Parameter` is a different type from `Entry`, and its `Param()` is a *sibling*
factory forwarding to the owner, so a Param owning a Param is unsayable) and **live lines are
read-only** (`.Live()` takes a `std::function<Fact()>` and has no `Bind` overload, so nothing
there can be changed by accident). There is deliberately **no drawing callback** for a page. `Why:` an escape hatch that hands a call site the drawing takes
the layout away from the shell; the old `Area::Escape()` did that and was deleted once it reached
zero call sites. A new row kind means editing `Registry.h`, which shows up in a diff.
`Content()` is allowed because it hands the shell *data*; do not add an overload that takes a
draw callback.

The registry is ImGui-free on purpose: registrations are also reached from the console thread
(`overlay_e2_set`/`get`), where asking ImGui anything aborts. The pointer-drag flag
(`SetPointerDragActive()`) lives there for the same reason.

### Values, bindings, applying

`AnyBind::Of<T>( T* )` or `AnyBind::Of<T>( getter, setter )` type-erases a binding; `Value` is a
`std::variant<monostate, bool, int, float, std::string>`. `Applies` (`Live` / `NextFrame` /
`NeedsRestart`) is derived from the binding, never typed into a row. `Adjustable::Of( entry or
param )` plus `AdjustValue()` is the **one** stepping function used by the arrow keys on the
page, in the right column and in the search. `Why:` a slider must not step by 1 in one place
and by its whole range in another.

## The menu

**One window**, centred, not movable. The screen minus Outside margin (default 5 % per side, at most
25 %); on screens wider than 16:9 its width is capped, so 21:9 does not pull rows apart. `Why` one:
39 % of the old overlay's fixes were about managing floating windows. **UI scale changes only what is
inside**; `Frame::For()` turns "less room" into smaller steps instead of a smaller window:

| When (base units) | Then |
| --- | --- |
| narrower than 1200 or lower than 720 | compact: smaller type and steps |
| narrower than 616 | rail with icons only |
| less than 420 left for the list | the right column is a drawer over the list, only while something is selected |

**Top bar**: icon, "Gamescope-Ritz", the profile being edited, the added delay, search, close. A click on
the profile opens its page; the right button opens the page's own list there (2026-12-26), as a dropdown.
It is the entry `profiles.list` itself (`OpenDrop()` takes a List too), so its lines, its filter, what a pick
does and what a forced profile (`--profile`) means are the page's. The page one is on stays. The card at
the pointer says so; `Why no arrow:` it would make the button wider than in the approved design.

**Rail**: groups that open and fold, pages with icon, a filled part in the icon while the page's thing
is on, `.Tag()` words ("72 fps"), a yellow dot for `WarnWhen()`. Opening a page opens its group.
One open group at a time is a setting (`overlay.rail_one_open`), and what is open is kept until the
menu closes. `Why` a yellow dot: the user, about Diagnostics: *"if something is active in the
diagnostics, it should show a warning sign on the OTHER category and the Diagnostics tab name"*. `fn`
runs every frame: a cheap read, never a blocking call.

**Page**: name, one sentence, the main switch at the right. Then cards, in one column or two if there is
room (`Frame::bTwo`, `PlanColumn()`): the page tries the larger row heights with the short explanations
first, then without them, then two columns, then it scrolls. `Compact mode` in Appearance fixes that
choice. Cards with `.Folds()` open with a press on their caption.

**Rows**: name with its one line, a mark if the value is not the default, the control. A press selects
the row, and so does using its control. Unusable rows are grey and say why; rows that mean nothing now
are not there.

**Right column**: the picture on top, always 16:9, then the selected row: name, value, help, its
parameters and parts, what it reads live; at the bottom the default, a way back and the config key.
With nothing selected: what the page shows at rest, and what has been changed on it. It never
changes its width with the page or the selection. `Why:` the list must not jump because something
was clicked. A control there does exactly what the same control on the row does, off to on as well
as on to off, and takes no click only for the row's own `Reason()`, which is then written there and
the control is grey. `Why:` until 2026-12-26 a switch with a number of its own (every effect of
Shaders) was dead there while off, because the number was. The unit test "the right column does what
the row does" presses every control of the test pages in both places. **Every setting stays reachable without it**: with the column off, a row's
parameters stand under it.

**In a game profile** a value that is set for this game has a mark that takes it back to the parent's;
one that comes from the parent has an arrow up ([profiles.md](profiles.md)).

**Seeing the game**: dragging a slider with the right button, or holding V, takes the menu away while it
lasts; pressing a picture that is the game does too ([peek.md](peek.md)).

**Dialogs** (`OpenModal()`): one at a time, over a dark layer. Esc and Cancel close, Enter takes, also from a
field of one line; the key or
click that opened it does neither (`ClickBeside()`, also for dropdowns and the search). `fnPrimaryEnabled`
greys the button, `fnValidate` refuses with a reason in the body. Panes that scroll
(`ModalPaneRow()`, `ModalPaneBegin()`), checkboxes with a half state and a text field without length
limit exist for Export and Import. The clipboard is reached through hooks (`SetClipboardHooks()`), so the
tests link without the compositor; it only carries the desktop's text while `system.clipboard_sync` is on.

**Nothing runs while the menu is closed**, and an open menu over a still game draws only when something
moves (`kit::Moving()`, `RequestRepaint()`). So whatever starts a movement or waits for a time says so itself:
`kit::NoteMoving()` while it lasts, `force_repaint()` where it starts outside a drawn frame (a console
command, a message). `Why:` over a still game a change was drawn halfway and stayed so.

**It never holds a game frame up**: over a running game the menu is drawn beside the paint, at its own pace
([fps-display](fps-display.md#drawing-off-the-paints-path-2026-12-22)), and not at all while it stands still
([overlay-drawing](overlay-drawing.md#costs)).

**What opens comes into view**: a card that a click or a key just made taller scrolls until it is whole, or
until the line that was used is near the top (`RevealGrown()`, `ShellList.cpp`). A card that grows by
itself moves nothing. `Why:` a fold at the bottom of the page opened out of sight.

**What lies directly on the game** (the window's shadow, Launcher, the plate of a row alone over the game,
messages) takes its opacity through `ui::OverGame()`. `Why:` the compositor blends the menu's layer in linear light,
where half-covering black hides far less of a bright picture than it was drawn for; the text of a message
had the game showing through. Inside the window everything is blended before that and needs nothing.

### Input that arrives in one piece

A pointer move and a press can arrive between two frames. `DrainInputQueue()` in `SettingsOverlay.cpp`
then runs a frame that is not shown between them (`MicroFrame`). `Why:` ImGui lets an area with other
controls on it be pressed only if the pointer was there in the frame before, so quick clicks on rows
were lost.

## Rows and pages that come and go

**Row-level hide** — `Entry::ShownWhen( fn )` (2026-11-07): the row exists only while `fn()` is true.
`Area::EntryCount()` and `EntryAt()` return the shown rows only, so the page, the choice of one or
two columns, the keyboard and the search all treat a hidden row as undeclared; the
answer may change at run time, but **only between frames**: the shown set is a snapshot
(`Registry::SnapshotShown()`, called in `Shell.cpp`'s `Draw()` right after `SyncDynamicAreas()`, and in the
Launcher branch), and `EntryCount()`, `EntryAt()`, `GroupOf()` and `WantedColumns()` read it, so a click that flips
a predicate shows from the NEXT frame (a selected row that becomes hidden is no longer selected). An
area never snapshotted (tests, `SelfTest`) takes its first snapshot lazily; areas without a `ShownWhen` row skip
the machinery. `EntryAt( i )` / `GroupOf( i )` with `i >= EntryCount()` return the shared inert sink Entry (the
one a rejected registration returns), never a read past the entry list. `Registry::FindEntry()` / `FindParam()`
read the live predicates instead (the console thread calls them; a hidden row is not findable at once).
`Why:` a predicate may depend on a value a control on the same page changes (Frame generation's Motion guard,
Motion version, Expert settings); evaluated live, a click shrank the row set in the middle of a draw pass and the
pass indexed past the entry list, a crash seen 2026-11-20. `Why:` the Compatibility area's "Block direct scanout" is Wayland-only
([diagnostics.md](diagnostics.md#block-direct-scanout-switch-displayblock_direct_scanout)) and must be neither visible nor findable on other
backends. Area-level hiding stays `Area::AvailableWhen()`.

**`AvailableWhen( fn )`** hides an area entirely when it is false: no rail entry, no palette rows
(`Build()` skips unavailable areas), and `RequestArea()` ignores it. `Why:` a palette route to a row
the rail deliberately hides is the "reachable but not present" state. If the selected area becomes
unavailable the shell falls back to the first available one, so honouring a request for it would
silently drop the user elsewhere; `wlserver.cpp` declines to send the request in that state too
(two guards, not one).

## Rail groups

A fixed table, not registration order: `RailGroup` and `kRailOrder` in `Registry.cpp`, walked by
`RailAreas()`. An id that is not in it falls to **Other**; an id nobody registered is skipped, so table
and page can land separately. `Section`, still an argument of `Add()`, decides nothing.

| Group | Pages, in order |
| --- | --- |
| **Display** | General, Resolution, Upscaling, Frame limiter, HDR, Shaders |
| **Motion** | Frame generation, Motion blur (Lag spike buffer: not registered) |
| **Overlay** | HUD, Crosshair, Zoom, Cursor |
| **Input** | General, Autoclicker, Null binds, True Sens |
| **Audio** | Mixer, Effects |
| **Misc** | Steam Overlay |
| **Settings** | Profiles, System, Appearance, Keybinds |
| **Other** | Compatibility, Delay profiler, Log, About |

`system.changelog` is "About" and `system.diagnostics` "Compatibility"; the ids stayed. `RailGroup::Nothing`
is not called `None` because X11 defines that word.

The membership is the user's own; how it came about (names in capitals in the older notes):

- **Origin (2026-09-06, requests item 4).** A three-way DISPLAY / SYSTEM / SETUP grouping keyed off
  each area's `Section` became four fixed groups: DISPLAY, MISC (HUD, Mixer, Crosshair), SETTINGS
  (Profiles, System, Appearance, Cursor), OTHER (Log, Changelog).
- **I7 regroup to six (2026-09-27).** `Why:` the user's own table (lightly reflowed from its
  bulleted form): *"lets reorder some of the categories: Display: General, Resolution, Upscaling.
  Overlay: HUD, Crosshair, Zoom, Cursor. Input: General (Force grab cursor [remove from Display >
  General], Force grab keyboard), Autoclicker, Null binds. Misc: Friends, Mixer."* MISC (removed again 2026-11-27, see below) had grown to
  seven areas spanning three unrelated concerns: things drawn over the game
  (HUD/Crosshair/Zoom/Cursor), things that intercept or rewrite input (Autoclicker/Null binds, soon
  General's grab toggles) and one unrelated social feature (the Friends list). OVERLAY and INPUT split the
  first two out, leaving MISC as the true two-item leftover. `input.general` was a new area a sibling
  task added after this one reserved its rail slot; until it landed INPUT showed two areas, which is
  what the skip-unresolved-slot tolerance above is for.
- **MOTION (2026-10-04).** Frame generation (moved out of DISPLAY, where it had sat below Shaders
  for a day), Motion blur and the Lag spike buffer: the three features that work on the game's
  frames over time. They are separate switches that work alone and together ("all of them are kind
  of separate, but they can all be turned on at the same time"), so they are one group rather than
  three more rows in DISPLAY. The architecture it sits on, in the user's words: *"you're basically
  only building the GUI in this chat and most of the stuff should go into the frame gen itself"*.
  The Lag spike buffer became the third tab the same day (the group was two tabs for hours).
- **AUDIO (2026-10-22).** `Why:` the user: *"We should have a seperate audio category. 1. Mixer
  (Volume Only) 2. Effects (Compressor Only for now) 3. Visualizer"*. Mixer keeps the volume rows;
  the compressor ("Dynamics") moved out of it into Effects; a Visualizer is a later task with no
  area yet. AUDIO sits between INPUT and the leftovers (both about the game's I/O); MISC was the Friends
  list alone since the Mixer left. Group icon: a speaker (`railgroup.audio`); Effects'
  area icon: a waveform squeezed between two lines.
- **MISC removed and restored (2026-11-27).** The Friends list was the group's only area; it was
  removed at the user's request (*"It isnt needed anymore, and its broken anyways"*) and the empty
  group went with it (enum value, name, icon, tests), leaving seven groups. The same day the new
  Steam Overlay area (`setup.steam_overlay`) first landed last in SETTINGS, and MISC was brought
  back for it, exactly as it was (enum value, name, `railgroup.misc` icon, tests). `Why:` the
  user: *"Put it into the "Misc" tab, instead of "Settings""*. The area id was left alone (ids
  are independent of the group).
- **Diagnostics (2026-11-05)** joined OTHER as its last area (see [diagnostics.md](diagnostics.md)).

## Opening and closing

The whole menu fades as one piece, in 240 ms and out in 160 ms, with the one easing (`UpdateFadeAlpha()` in
`SettingsOverlay.cpp`); Reduced caps both at 90 ms, Off is at once. It takes input from the first frame, and
closed while it opens it turns round from where it is.

## Keyboard

`RunKeyboard()` in `ShellKeys.cpp`. ImGui's own keyboard navigation stays off: it would take the arrow keys.

| Key | Does |
| --- | --- |
| Tab, Shift+Tab | rail, list, right column |
| Up, Down | next row; in the rail next page |
| Left, Right | change the value; with Shift by the smallest step that shows (`FineStep()`). In the rail: into the list |
| Space, Enter | use the row: flip, open, press |
| Ctrl+Left, Ctrl+Right | page before, page after, round at the ends |
| Alt+Left, Alt+Right; the mouse's back and forward buttons | back and forward through the pages that were open |
| Ctrl+F | search |
| Ctrl+D | the selected row back to its default; in a game's profile back to the parent's value, as the mark does |
| Ctrl+I | right column: always, only for a selected row, never |
| Ctrl+A, Ctrl+C, Shift+Up/Down, Page Up/Down, Home, End | on the Log: select, copy, scroll ([log.md](log.md)) |
| `?`, Ctrl+/ | the whole help text of the selected row |
| V, held | the game without the menu |
| Esc | one step back: question, typing, selection, menu. A click on empty ground lets nothing go |

### Back and forward

The pages that were open are a list like a browser's (`WalkPages()` in `ShellState.cpp`). Every change of page is
a step, wherever it comes from, because all of them go through `SetSelectedArea()`: rail, links such as
Breakdown, search, the list of changes, keys, the profile at the top right, the page the menu starts on. Another
page after going back cuts off what lay ahead. A step remembers the selected row and how far down the page was;
the Log comes back at its newest line, or where it was read. The list keeps 50 steps and lives as long as
gamescope runs.

It turns pages and nothing else: with a dialog, the search or a drop-down list open, or in the middle of a drag,
the buttons do nothing. While the menu has the mouse the side buttons go neither to the game nor to the
autoclicker (`Mouse4` by default); a button that is being recorded as a keybind does not turn the page
(`SettingsOverlay_QueueMouseButton()`).

## Threads

`Shell.h` exports a handful of functions and nothing else: `Draw()` (once per frame, from
`SettingsOverlay.cpp`), and thread-safe **requests** (`RequestPalette()`, `RequestLauncher()`,
`RequestClosePalette()`, `RequestArea( id )`, `RequestLauncherClosePreservingQuery()`,
`NotifyOverlayHidden()`) plus atomic queries (`LauncherOnlyActive()`, `PaletteActive()`,
`AreaActive( id )`). `Why:` the hotkeys fire on wlserver's thread and all shell state lives on the
draw thread; each request stores one atomic that `Draw()` consumes at the top of the next frame,
so the only cross-thread data is bools. `RequestArea()`'s id must have static lifetime (it is
stored as a bare pointer). It is not the `overlay_e2_select` console path, which assigns the
selection straight from the console thread and is acceptable for a script, not a hotkey. See
[keybinds.md](keybinds.md) for what each hotkey does.

## Scripting and tests

`overlay_e2_select "<page> [row]"`, `overlay_e2_set` / `_get`, `overlay_e2_key`, `overlay_e2_pointer`
(real events in the menu's own queue), `overlay_e2_palette`, `overlay_e2_picture`, `overlay_e2_dump_keys`,
`overlay_e2_host`, `overlay_e2_trace`. All take one quoted argument through `gamescopectl`.

| Test | Pins |
| --- | --- |
| `test_overlay_ui.cpp` | laws, frame, cards, rail table, ranking of the search, icons |
| `test_overlay_atoms.cpp` | the controls, page, rail and dialogs with a real ImGui context: press, drag, type, keys |
| `test_overlay_shell.cpp` | sizes and scales |
| `test_theme_api.cpp`, `test_pictures.cpp` | scale, theme defaults, animations, peek; the arithmetic of the pictures |

## Where to look

- **Add a setting**: its area's `*_RegisterArea()`. Nothing in the menu needs touching.
- **Add a page**: write `Foo_RegisterArea( Registry & )`, call it in `RegisterAll()` (`Shell.cpp`), add
  the id to `kRailOrder`, an icon in `Icons.cpp`.
- **Add a group**: `RailGroup`, `RailGroupName()`, the table, `IconForRailGroup()`.

## Related

[command-palette.md](command-palette.md), [keybinds.md](keybinds.md), [profiles.md](profiles.md),
[appearance.md](appearance.md), [live-picture.md](live-picture.md), [delay-profiler.md](delay-profiler.md)
