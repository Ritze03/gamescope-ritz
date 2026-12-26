# Keybinds

**2026-09-08.** This fork's own compositor hotkeys are the user's to change:
one chord per action, stored in `global.json` and edited from the settings
shell's **Keybinds** area (`setup.keybinds`). Three actions at the rework; a
fourth (`friends`) landed the same day with the friends-you-can-join list. A
fifth (`companion`), for a Steam chat overlay that landed alongside it, was
removed 2026-09-09 — see [History: `companion`](#history-companion) below.
`friends` was removed 2026-11-27 with the Friends list, so six actions remained; a seventh, `force_quit`, landed 2026-12-15 — see
[History: `friends`](#history-friends) below.

Code: `src/Keybinds.{h,cpp}` (grammar, store, gesture engine, capture),
`src/Overlay/PanelKeybinds.cpp` (the rows), `src/wlserver.cpp`'s
`wlserver_check_ritz_keybinds()` (what an action *does*),
`src/Overlay/UI/Controls.cpp`'s `controls::Chord()` (the capture chip).
Tests: `tests/test_keybinds.cpp`. Live proof: 33 checks on a real
compositor (2026-09-08).

## What was bound before this, and what still is

The inventory, taken from the code rather than from memory, at the commit this
work started from (`a4ff805`):

| Chord | What it did | Where | Whose |
|---|---|---|---|
| Right Shift (tap) | toggle the settings shell | `wlserver_check_shell_shortcuts` in `wlserver.cpp` (since moved into `src/Keybinds.cpp`) | **this fork** (D22) |
| Left Ctrl + Right Shift | the launcher, and close it again | same function | **this fork** (D22 / D25 / issue #88) |
| Ctrl+Shift+O | toggle the settings shell | `wlserver_check_settings_overlay_toggle` in `wlserver.cpp` (since moved into `src/Keybinds.cpp`) | **this fork** (M2, DECISIONS #6) |
| whatever a client registered | `gamescope_action_binding` triggers (Steam's own bindings) | the `CGamescopeActionBinding::GetBindings()` loop in `wlserver.cpp`, `WaylandServer/GamescopeActionBinding.h` | upstream |
| Ctrl+Alt+F1..F12 (`XF86Switch_VT_*`) | VT switch | the `XKB_KEY_XF86Switch_VT_1` branch in `wlserver.cpp` | upstream |
| Volume up/down, Power | routed to the root server, never to the game | the `forbidden_key` branch in `wlserver.cpp` | upstream |

**Only the first three are editable.** `Why:` the other three are not this
fork's to change. The client binding table belongs to whatever registered it
(Steam), and rebinding it here would break the Steam button on a Deck with no
way for the user to connect the two facts. VT switching and the volume/power
keys are the kernel's and the session's respectively; a compositor that let a
settings screen capture them could take away the user's way out of a wedged
session.

Also **not** bound here: everything the shell does with a key *while it is
open* (Esc, `Ctrl+F` for the search, Tab region cycling, `Ctrl+D` reset).
Those are ImGui-level, handled in `Overlay/UI/Shell.cpp` downstream of the
hotkey layer, and are keys inside an application rather than keys the
compositor takes from the game. Making them configurable is a separate,
larger job with a different risk profile.

## The actions

| id | Title | Default |
|---|---|---|
| `shell` | Open settings | `RShift` |
| `shell_alt` | Open settings (alternate) | `Ctrl+Shift+O` |
| `launcher` | Open launcher | `LCtrl+RShift` |
| `mixer` | Open mixer | `Ctrl+Shift+M` |
| `zoom` | Zoom | `RMB` |
| `autoclicker` | Autoclicker | `Mouse4` |
| `force_quit` | Force-quit game | `Ctrl+Alt+Shift+Q` |

`force_quit` (2026-12-15) is a third **held** action: hold its chord and, after half a second of nothing and three seconds of a
message whose line fills, the hosted game is killed, never gamescope. It sits in the In-game hotkeys group. Own page with the
kill method and the *why*: [force-quit.md](force-quit.md).

`zoom` was added 2026-09-14 with the
magnifier ([zoom.md](zoom.md)); it is one of the two **held** actions — see
[Held actions](#held-actions-and-mouse-buttons) below — and it is inert until
the Zoom area's own switch is on. `autoclicker` was added 2026-09-18 with the
click train, the other held action ([autoclicker.md](autoclicker.md)).
`mixer` was added 2026-09-27 alongside the Mixer's dynamic stream-name row
([audio-mixer.md](audio-mixer.md)), from the user's *"Add a keybind for the
'Mixer' tab."* — `Ctrl+Shift+M` was picked because it collides with none of
the existing defaults or the reserved chord.

`mixer` opens the settings shell directly on `audio.mixer`, rather than
`launcher`'s palette-only behaviour — the
Mixer is an ordinary settings area, not something meant to float alone over
the game. Pressed again while the shell is already showing Mixer, it closes
the overlay (a toggle on its own area); pressed while the shell is
open on something else, it just switches the shell to Mixer (`RequestArea()`
is read on the shell's very next frame regardless of what is currently
open). It has no Steam/app-id gate — the Mixer area is
always available, so this chord always does something.

`Why the mixer binding is a toggle rather than an opener:` pressed again
while the Mixer area is the one on screen, it closes the overlay instead of
re-selecting what is already selected. A key that can only open would leave the
user hunting for a second key to get their game back. `wlserver.cpp` asks
`ui::shell::AreaActive( "audio.mixer" )` to tell the two cases apart.

`Why two shell actions rather than one action with two chords:` the settings
grammar is one row per value. A list-valued row would need a row per element
and an answer to "which of my two shell chords is this row" — a worse question
than "what is my alternate shell chord". One chord per action also makes the
conflict rule a plain comparison rather than a set intersection.

## History: `companion`

From 2026-09-08 to 2026-09-09 there was a fifth action, `companion` (Open
Steam chat, default `Ctrl+Shift+C`), for a browser window gamescope launched
on its own Xwayland pointed at Steam's web chat. It briefly held
`Ctrl+Shift+Tab` before giving that chord up to `friends` the same day. It was removed
entirely on 2026-09-09 once the friends list proved it could join a friend for real; see
`CHANGELOG.md`'s 2026-09-09 entry. A `global.json` left over from before the removal may
still carry `overlay.keybinds.companion`: it is simply ignored on load (the
action no longer exists to look it up) and dropped from the file the next time
settings are saved.

## History: `friends`

The action `friends` (Open friends list, default `Ctrl+Shift+Tab`) opened the Friends
list (`system.friends`, 2026-09-08), a toggle on its own area that did nothing outside a Steam
game. It was removed 2026-11-27 together with the Friends list, at the user's request: *"It
isnt needed anymore, and its broken anyways"*; Steam's own overlay, carried by the dummy window
([steam-overlay.md](steam-overlay.md)), replaces it, and its default chord was the same as the
Steam overlay hotkey. A `global.json` left over from before may still carry
`overlay.keybinds.friends`: loading ignores it quietly (`ApplyFromConfig()` only looks up the
actions that exist; pinned by `test_config.cpp`'s "a global.json still carrying the removed
friends keybind loads and keeps the other six"), the other six keep their chords, and the
stale entry stays in the file (the config layer carries unknown keybind names along on a plain
write) until the Keybinds module next writes its own map, which holds only known actions.

## The chord grammar

A chord is an unordered **set of terms** matched against the set of keysyms
currently held — the same model gamescope's own external binding table uses
(`Keybind_t`). Terms are `+`-separated; case and whitespace are free; the
stored and displayed form is canonical (modifiers first in Ctrl, Alt, Shift,
Super order, then the remaining keys).

- **Either-side modifiers**: `Ctrl`, `Alt`, `Shift`, `Super` — either hand.
- **Sided modifiers**: `LCtrl`, `RCtrl`, `LShift`, `RShift`, `LAlt`, `RAlt`,
  `LSuper`, `RSuper` — that hand only.
- **Mouse buttons** (2026-09-14): `LMB`, `MMB`, `RMB`, `Mouse4`, `Mouse5`,
  carried as the `XKB_KEY_Pointer_Button1..5` keysyms (which no keyboard
  produces) so the held set stays one set. A chord containing one completes
  on the **button's** press only — the keyboard path's held set carries no
  buttons — and a button is never swallowed. See
  [Held actions](#held-actions-and-mouse-buttons).
- **Anything else**: an xkb keysym name (`O`, `F5`, `Tab`, `Escape`), matched
  case-insensitively and normalised the way the hotkey layer normalises a real
  key event (upper-cased, `Meta`→`Super`, `ISO_Left_Tab`→`Tab`, …).

`Why both sided and either-side terms, when one kind would be simpler:` because
the three existing bindings need both, and collapsing them would silently
change two of them. `Ctrl+Shift+O` has always worked with whichever Ctrl and
whichever Shift the user reaches for; the shell's own chord is specifically the
**right** Shift and must never fire on the left one, which games bind to walk
or crouch and which is therefore held and released constantly.

A chord must match the **whole** held set, never a prefix of it. That single
rule is what stops `Ctrl+Shift+O` being eaten by the `LCtrl+RShift` its own
gesture starts with — the historical bug this system was rebuilt around.

Refused at parse time, each with a sentence the UI shows: an empty chord, a
dangling or doubled `+`, a name xkb does not know, more than five keys, and
**overlapping terms** (`Ctrl+LCtrl`) — one physical key cannot satisfy two
terms, so such a chord could never fire and accepting it would mint a dead
binding.

## Two firing rules, decided by the chord itself

Not a flag anyone sets. `Keybinds.cpp`'s `ProcessKey()`:

- A chord of **only modifiers** (`RShift`, `LCtrl+RShift`) is a **tap**. It
  fires on a **release**, and only if the largest set held during the gesture
  was exactly the chord — i.e. nothing else was pressed while it was down. It
  is **never swallowed**.

  `Why a tap:` a modifier that fires on its own press cannot be used as a
  modifier any more — Right Shift + C would open the overlay every time.
  `Why never swallowed:` swallowing a modifier's release after its press was
  delivered leaves the game holding a Shift that is physically up, which is
  worse than any binding is worth.

- **Any other chord** (`Ctrl+Shift+O`) fires on the **press** that completes it
  and **is** swallowed, so the letter never reaches the game. Its own release
  is swallowed too, tracked per key so the modifiers around it are unaffected.

### Held actions and mouse buttons

Added 2026-09-14 for the zoom ([zoom.md](zoom.md)), as a third rule that an
action opts into with `ActionInfo::bHeld` rather than one the chord decides:

- Fires on the **press** that completes its chord **as a subset** of the held
  keys — `RMB` still zooms while `W` is held, because a gameplay key is pressed
  mid-movement and the whole-set rule above would make it dead in practice.
  Only a press of one of the chord's *own* keys completes it (`W` arriving
  while `RMB` is down completes nothing), and a chord already down does not
  fire again (key repeat, a second device).
- Checked **after** every exact chord and the reserved one, so an exact
  `Ctrl+Shift+C` on another action always wins over a held `C`.
- Reports the **release** that breaks the chord (`KeyResult::bReleased`), which
  is what makes "hold to zoom" possible. `ClearGestureState()` drops a held
  chord too, and `wlserver_clear_pressed_hotkeys()` tells the zoom so.
- **A held chord is broken only by the release of one of its own keys.** The
  release path first checks whether the chord has a term for the key that just
  came up at all, and only then falls back to `!ChordHeld(...)` to see whether
  that was the term's last holder.

  `Why (2026-09-14):` the user's report, verbatim: *"Pressing keys closes the
  zoom overlay. It should stay open while the right mouse button is pressed,
  no matter what."* `RMB`'s held set on the **keyboard** path never contains a
  button sym (by design, one item up: a Right Shift tap must still open the
  shell while aiming), so `!ChordHeld(RMB-chord, setHeld)` was true on *every*
  keyboard release while the zoom was held — releasing `W`, or any other key
  that had nothing to do with the chord, read as "the chord's last holder let
  go" and ended the zoom. Gating on "does this chord even have a term for the
  key that just came up" is what tells "an unrelated key came up" apart from
  "the chord's own key came up", on both the keyboard and the mouse path, with
  no button ever added to the keyboard ledger. See `tests/test_keybinds.cpp`'s
  *"a keyboard key elsewhere in the ledger cannot release a held mouse-button
  chord"*.
- A modifier-only chord is a plain press here, never a tap (`Alt` to zoom is
  legitimate). Swallowed only when the completing key is a real key: a
  modifier keeps its day job and a mouse button belongs to the game **by
  default** -- the zoom can opt its own mouse button into being swallowed
  instead, press and release, with its own switch (`zoom.consume_button`,
  "Keep the button from the game", 2026-09-14); see
  [zoom.md](zoom.md#keep-the-button-from-the-game-consume_button).

Mouse buttons reach the engine from `wlserver_dispatch_mouse_button()` on the
**game** branch (and on the overlay branch only while a rebind capture is
armed, since the Shell is open then), with a held set of the keyboard ledger
plus the buttons down. `Why not in the keyboard path's set as well:` a Right
Shift *tap* while aiming (RMB held) must still open the shell, and it would
not if the peak set carried the button.

### The peak set, and what it replaced

The old code armed a gesture on Right Shift's press, upgraded it when Left Ctrl
arrived, and disarmed it on any other key: three rules, each of which had to be
remembered at every new exit. That binding broke four times, and each break was
one of those rules being forgotten or being applied at a moment when the
gesture was not yet decidable.

The engine now records one thing — the **largest held set seen since this
gesture began** — and says the same thing structurally:

- `Ctrl+Shift+O` peaks at three keys, so no two-key tap can match it: the tap
  cannot eat the longer gesture, and nothing has to be disarmed by hand;
- a tap fires at most once per gesture, because firing clears the peak;
- the peak clears when the last key comes up.

`Why this is worth the rewrite:` "the chord already fired, so do not also fire
the tap" is a rule somebody has to remember. "The peak was three keys and the
chord is two" is arithmetic.

## Storage

`global.json`, `overlay.keybinds` — an object of action id → chord string:

```json
{ "overlay": { "keybinds": { "shell_alt": "Ctrl+Shift+P" } } }
```

**Only actions that differ from their default appear.** A fresh config carries
no keybind keys at all and behaves exactly as every build before this one; a
row cleared (or `ritz_keybinds_reset`) removes its key again. That is the same
"unset means follow the built-in" shape `fade_ms` and `cursor_outline_color`
use, expressed as absence-from-a-map because the set of actions is open: an
action added later needs no schema change, and an entry naming an action this
build does not have is simply never looked up.

**Global, never per profile.** This is the `overlay` section, which
[`profiles.md`](profiles.md) keeps in `global.json` precisely because it is
about the player's own screen and hands rather than about a game. Two extra
reasons apply specifically here:

- a per-profile keybind would mean the chord that opens the settings **changes
  when you launch a different game** — the one control you need in order to fix
  it would move on its own; and
- profiles are switched *from* the settings shell, so a keybind stored in a
  profile could be changed by an action taken through the very UI it opens.

A stored chord that will not parse, or that collides with an already-resolved
one, falls back to that action's default with a warning in the log
(`ApplyFromConfig`). `Why repair rather than obey:` only hand-editing can
produce such a file, and the failure it produces — two actions on one chord,
one of them the way into the settings — is exactly the one the user cannot fix
from inside the UI.

## Conflicts

No two actions may hold the same chord, and nothing may hold the reserved one.
Checked in `SetChord()`, so the refusal a click gets and the refusal
`ritz_keybind` gets are the same sentence from the same check:

```
Already used by "Open settings (alternate)".
That chord is reserved as the way back into the settings if a binding goes wrong (Ctrl+Alt+Shift+O).
"Wumpus" is not a key I know.
```

A refused set changes nothing: the store, the file and the row all stay as they
were. In the UI the refusal arrives as a toast; from the console it is an error
line.

## Getting back in — two ways, on purpose

The one genuinely dangerous edit here is a shell chord the user cannot type any
more, because at that point the settings UI, and with it the way to fix the
binding, is gone. So there are two independent recoveries, neither of which
needs the other:

1. **`Ctrl+Alt+Shift+O` always opens the settings.** It is not an action, it
   cannot be rebound, and it is refused as a value for any action. It is shown
   in the Keybinds area's own "Recovery" group, as a read-only row —
   read-only *because* a row that could be edited could be edited into
   uselessness, which is the failure it exists to prevent.
2. **`gamescopectl ritz_keybinds_reset`** puts every action back on its
   default, from outside the session, with no keyboard chord involved at all.
   `ritz_keybinds` lists what is bound; `ritz_keybind <action> <chord>` sets
   one.

`Why both:` the reserved chord is useless to someone who cannot remember it,
and the console command is useless to someone in a fullscreen game with no
second machine. Each covers the other's gap, and neither costs anything.

## The editing control

A chord row is a `Kind::Text` row (a plain string binding) carrying the
presentation flag `Entry::Chord( <action id> )` — exactly the shape
`Entry::Dropdown()` already had. The flag names the action the chip arms.
`Why on the row and not parsed from its id:` until 2026-09-22 the Shell read the
action out of the row id (`keybinds.<action>`), which stopped working the
moment the same action got a second row with a different id (below) — ids are
unique registry-wide. The shell draws it as a **capture chip** instead of an input
field: clicking it arms a capture, the chip reads `Press a chord (Esc
cancels)`, and the next chord you press becomes the value.

`Why capture and not a text field:` the grammar is writable and the console can
write it — that is what `ritz_keybind` and `overlay_e2_set` are for, and it is
how the tests drive one. But asking a player to type a keysym name in order to
change a keyboard shortcut is the wrong question: they know the chord as a
thing their hands do. So the field listens, and the typed form stays as the
scriptable and documented fallback rather than as the interface.

### Two groups, and a copy in the feature's own area (2026-09-22)

The Keybinds area lists its rows in two groups: **Global hotkeys** (`shell`,
`shell_alt`, `launcher`, `mixer` — the chords that open this
fork's own surfaces) and **In-game hotkeys** (`zoom`, `autoclicker`, `force_quit` — the
chords that do something *to* the game while you play). The user's words: *"one for global
hotkeys and one for game-specific hotkeys or something like that ... a zoom and
auto-clicker should be their own things."* The split is `ActionInfo::bHeld`,
which is exactly the in-game set today; a future in-game action that is *not*
held needs its own flag (the `ponytail:` note in `PanelKeybinds.cpp`).

Both groups are still the one `overlay.keybinds` section of `global.json`.
"In-game" names what the hotkey is *for*, not where it is stored — the zoom and
autoclicker **settings** are per profile, their **chords** are not.

The in-game actions' rows also appear in their own areas — `zoom.bind` in Zoom,
`autoclicker.bind` in Autoclicker — so a feature's hotkey is set where the
feature is (*"Move the auto-clicker hotkey and the zoom hotkey into their
respective tabs and make sure that there is a copy of them in the keybinds"*).
Before this those rows were read-only Facts pointing at Keybinds. Every copy is
declared by `PanelKeybinds_ChordRow()`, so both copies of a row share one
binding and one capture pump: a rebind in either reads back in the other on the
next frame, and a capture armed from the Zoom tab is committed by the Zoom
tab's own getter. Verified live 2026-09-22 (private headless sway):
`overlay_e2_set zoom.bind Mouse5` read back as `keybinds.zoom = Mouse5` and
landed in `global.json`, and the reverse through `keybinds.autoclicker`.

`Why a presentation flag and not a new Kind:` the row stays an ordinary string
row everywhere that matters — the palette, `overlay_e2_set`/`get`, the
right column, reset-to-default and persistence all keep reading it unchanged. Only
the row painter's choice of atom changes. A new Kind would have meant a new
branch in every one of those.

While a capture is armed, `ProcessKey()` **swallows every key event** and
matches nothing. That is what makes "the chord being captured cannot itself
trigger an action" true structurally rather than by a list of exceptions —
including the reserved chord, and including the very binding being rebound.
Only a release whose press was swallowed is swallowed in turn, so a modifier
already held when the chip was clicked keeps its release and the game cannot be
left holding it down.

- **Esc cancels** (a capture whose whole gesture is exactly Escape).
- The capture is armed on the steamcompmgr thread (the click), resolved on the
  wlserver thread (the keys), and **committed** back on the steamcompmgr thread
  by `PumpCapture()`, because committing means writing `global.json` and
  `config::` is single-threaded. The pump runs from the row getters, which run
  every frame the area is on screen — and the area is necessarily on screen,
  because arming requires clicking one of its own rows.

### Capture generalises modifiers, except in a tap

A captured chord that contains a real key stores its modifiers as
**either-side**: pressing Left Ctrl + Left Shift + P stores `Ctrl+Shift+P`,
which then also works with the right-hand keys. A captured chord that is
**only** modifiers keeps its sides: tapping Right Shift stores `RShift`, not
`Shift`.

`Why the exception:` a modifier *in* a chord is a modifier, and either hand is
fine. A modifier that *is* the chord is a specific key, and which hand matters
enormously — a lone `Shift` tap would fire every time the player crouches.

## The keyboard picture (2026-12-25)

`View_Keyboard()` (`src/Overlay/PaneInput.cpp`) draws the session's own keyboard and the mouse. The keys of
every action are lit, those of the selected action strongly (of the Reserved chord while Recovery is
selected). While a chord is recorded the held keys light up (`keybinds::CaptureHeld()`).

`KeyboardLayout.{h,cpp}` gives the picture of the keyboard its data: for the keys whose label depends on
the layout (`TLDE`, `AE01`..`AB10`, `BKSL`, `LSGT`) the first symbol of level 0 as text, a dead key as its
accent, letters in capitals (not in the number row), plus the symbol itself, which is what a chord names. It
is read from `wlserver.keymap_normal`, the keymap the keybinds are matched with, for the active one of several
layouts (`wlserver_keyboard_layout_index()`); `CurrentKeyboardLayout()` (compositor thread) keeps it until one
of them changes. `Why from xkb:` every layout works, there is no list of layouts in the program.

The shape of the keyboard cannot be read from anywhere: `overlay.keyboard_shape` (`auto` / `ansi` / `iso`,
global, Settings > System) sets it. Auto is ANSI when the first layout of `XKB_DEFAULT_LAYOUT` is `us`, `pl`,
`kr`, `cn`, `th` or `il` (unset = `us`, as xkb does), else ISO. Tests: `tests/test_keyboard_layout.cpp`.

## Live application

A rebind takes effect on the next key event, with no restart. Three paths keep
that true:

- `SetChord()` updates the live table **and then** persists, so the chord is
  already in force when the write is queued;
- `main.cpp`'s `ritz_apply_config_live()` calls
  `PanelKeybinds_SeedFromConfig()` **above** its `bStartup` early-out, so a
  saved rebind is in force from the first key event of the process rather than
  from the first time the shell is drawn — the shell being the thing the
  binding opens;
- `PanelKeybinds_RegisterArea()` seeds once more when the registry is built,
  for a harness that never runs the startup apply.

This follows `PanelDisplay.cpp`'s `ApplyEdit` ordering rule (config first, then
live state) in the one direction that matters here: the live table is the
authority the hotkey path reads, and a config reload writes the same value into
it rather than an older one.

## Console surface

```
gamescopectl ritz_keybinds                            # list, with the reserved chord
gamescopectl ritz_keybind "shell_alt Ctrl+Shift+P"    # set one (empty chord = default)
gamescopectl ritz_keybinds_reset                      # all back to defaults
gamescopectl overlay_e2_set "keybinds.shell RShift"   # the row's own binding
gamescopectl wlserver_debug_key "29 1 42 1 24 1 24 0 42 0 29 0"   # actually press Ctrl+Shift+O
```

`wlserver_debug_key` is the only way to exercise a hotkey from a script:
`overlay_e2_key` appends to the overlay's own input queue, which is downstream
of `wlserver_process_hotkeys()` and therefore cannot see a binding at all. See
that ConCommand's own comment in `wlserver.cpp`.

## What is verified, and where

- `tests/test_keybinds.cpp` — the grammar (round trip, canonicalisation,
  refusals), sided vs either-side matching, the tap rule, defaults-when-unset,
  conflict refusal, and the gesture engine driven exactly as wlserver drives
  it, including the historical "longer chord eaten by its own prefix" case and
  every capture path.
- Live verification (2026-09-08) —
  33 checks on a real gamescope against a private headless sway and an isolated
  `XDG_CONFIG_HOME`: the defaults fire, a rebind takes effect live and the old
  chord dies, conflicts are refused, the reserved chord recovers a deliberately
  broken shell binding, the value survives a restart, it lands in `global.json`
  and no profile file is touched, and a capture driven by a real click plus a
  real chord lands in the row (with screenshots).
- `scripts/settings-audit.sh` reports the three chord rows as NOT COVERED by
  name, pointing at the two above. `Why not covered:` the audit's generic
  round trip needs "a different valid value", and for a chord that is neither
  a step nor a next option — every string that is not a chord is refused by
  design.

**Ways out of a recording** (2026-12-25): Esc, a click anywhere but on the action's own row, another
page, a dialog or the search opening, and the menu closing by whatever means (`WatchRecording()` in
`UI/ShellControl.cpp`, the callback of `settings_overlay_visible`). `CancelCapture()` also takes back a
result nobody has looked at yet. `Why:` the compositor sees a mouse button before the menu does, so the
click on the close button was recorded as the new key. The left button alone is refused for every
action that is not held. Every key of a recording asks for a frame, or the row would stay on "Press
the new keys" over a still game.

## History

- **Held action** (glossary detail): a keybind action flagged `bHeld` (`zoom`, `autoclicker`). Mouse buttons (`LMB`, `RMB`, `MMB`, `Mouse4`, `Mouse5`) became chord terms with it. See `superdoc/features/keybinds.md`'s "Held actions and mouse buttons".
- **Chord** (glossary detail): **Chord** — a keybind, in this project's own grammar: an unordered set of keys that must be held together, written `+`-separated (`RShift`, `Ctrl+Shift+O`, `LCtrl+RShift`). `Ctrl`/`Alt`/`Shift`/`Super` take either hand; `LCtrl`/`RShift`/... name one. A chord of only modifiers is a **tap** (fires on release, only if nothing else was pressed while it was held, and is never swallowed); any other chord fires on the press that completes it and is swallowed. `src/Keybinds.{h,cpp}`, added 2026-09-08 — see `superdoc/features/keybinds.md`.
- **Keybind action** (glossary detail): **Keybind action** — one thing a **chord** can be bound to. There are seven, each carrying exactly one chord, in two groups of the Keybinds area (2026-09-22). **Global hotkeys**: `shell` (Open settings, default `RShift`), `shell_alt` (Open settings (alternate), default `Ctrl+Shift+O`), `launcher` (Open launcher, default `LCtrl+RShift`), and `mixer` (Open mixer, default `Ctrl+Shift+M`, added 2026-09-27 from the user's *"Add a keybind for the 'Mixer' tab."*, opening the Shell on `audio.mixer` — switching it there if the Shell is open elsewhere, closing the Shell if it is already showing Mixer). **In-game hotkeys**: `zoom` (default `RMB`) and `autoclicker` (default `Mouse4`), the **held actions** (plus `force_quit`, default `Ctrl+Alt+Shift+Q`, 2026-12-15: hold ~2 s to kill the hosted game), whose rows also appear in their own areas (`zoom.bind`, `autoclicker.bind`) as the same chord. Two discontinued actions: `companion` (Open Steam chat, 2026-09-08 to 2026-09-09) and `friends` (Open friends list, removed 2026-11-27 with the Friends list); see the History sections above. Stored in `global.json`'s `overlay.keybinds` — global, never per profile — and edited in the **Shell**'s Keybinds area (`setup.keybinds`). Distinct from a `gamescope_action_binding` trigger, which is upstream's client-registered binding table and is not editable here.
- **Reserved chord** (glossary detail): `Ctrl+Alt+Shift+O`. It always toggles the **Shell**, is not a **keybind action**, cannot be rebound, and is refused as a value for any action. It exists so that a shell chord the user can no longer type does not take the settings UI — and with it the way to fix the binding — with it. `gamescopectl ritz_keybinds_reset` is the other, independent way back.
