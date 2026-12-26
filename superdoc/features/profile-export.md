# Settings export / import

**2026-11-07, groups reworked 2026-12-15.** Share chosen settings with a friend, or copy settings from one profile to
another, as **JSON text through the clipboard**. Two dialogs in the Profiles area
(`setup.profiles`), on the second strip under the list: **Export** and **Import**. Logic:
`src/Config/ProfileExport.{h,cpp}` (tests `tests/test_profile_export.cpp`); the dialogs and every
decision about them: `src/Overlay/PanelConfig.{h,cpp}` (`panelconfig` namespace, tests
`tests/test_overlay_profiles.cpp`). Dialog parts (wide modal, panes, checkbox, multi-line text,
clipboard) are described in [overlay-shell.md](overlay-shell.md); profiles themselves in
[profiles.md](profiles.md).

`Why text only, no files:` the user: *"Export and import using manual json is fine, tbh. Dont do
file stuff."* There is no exports folder, no file name and no save button.

## Format

```json
{
  "gamescope_ritz_export": 1,
  "profile": "Comp",
  "settings": { "framegen": { "enabled": true }, "gamescope": { "fps_limit": 144 } }
}
```

`settings` nests keys exactly as a profile file does, so a value is addressed by its dotted key
(`gamescope.fps_limit`). `profile` is the source name (used to suggest a name on import). A
version above 1 is refused ("from a newer version").

## Groups

Keys are selected by **group**, a two-level tree (rail group, then a group), `Groups()`. Every
leaf key of the serialised settings is in exactly one group or in `ExcludedPaths()`; a test
fails on a leaf in neither, so a new setting is always a conscious choice. Excluded: `overlay.*`
(global.json, never in a profile), `lag_buffer` (being withdrawn) and the metadata
(`schema_version`, `name`, `kind`, `app_id`, `game_name`, `inherits`). **Resolution** starts
unticked: it depends on the machine's display. Group ids are internal: they are **not** in the
exported text (only dotted keys are), so an export made with any older tree still imports, each
key landing in whatever group holds it now (`tests/test_profile_export.cpp`).

`Why split (2026-12-15):` the user: *"make sure that the profile import and export section what
to import is updated so it accommodates all of the recently added settings ... And make sure that
it's more granular than it is right now."* Rule: parent = the Shell's rail group, a group = an
area, or an area's own section heading (`Frame generation: Debug`) or one effect
(`Shaders: Bloom`) when the area holds distinct settings; an effect's or module's parameters stay
with its switch. A **split** area lists explicit leaf paths, so a leaf added later and put in no
group fails the unassigned-leaf test instead of silently riding along (an area kept whole, like
Zoom, still takes new leaves automatically). The tree keeps two levels: ~45 rows scroll in the
pane (wheel, and the keyboard cursor scrolls itself into view); a third level would only hide
rows behind more clicks.

| Parent | Group (id) | Paths |
|---|---|---|
| Display | General (`display.general`) | `gamescope.` vrr_enabled, tearing_enabled, auto_vsync, low_latency_wakeup, low_latency_output, ultra_low_latency, force_windows_fullscreen |
| | Resolution (`display.resolution`, unticked) | `gamescope.nested_*` |
| | Upscaling, Frame limiter, HDR | filter/scaler/sharpness; fps_limit; hdr_enabled, sdr_gamut_wideness, sdr_on_hdr_brightness_nits, hdr_input_gain, sdr_input_gain |
| | Shaders: Preview, Saturation, Vibrancy, Color Boost, Pre-Sharpen, Bloom, Shadow Control, Adaptive Brightness, Adaptive Gamma, Adaptive Brightness V2 (`display.shaders.*`) | `reshade.<effect>`, `reshade.preview_split` |
| Motion | Frame generation (`motion.framegen`) | enabled, mode, multiplier, target_fps, priority, motion_version, v3_hybrid_variant, quality (with learned_half), expert, mouse_warp, mouse_catch_up, mouse_fov, mouse_dynamic (the last four are the Shell's "Mouse warp (EXPERIMENTAL)" group) |
| | Frame generation: Artifact protection, Pausing and limits, Learned motion, Motion version 3, Motion search, Debug | the matching `framegen.*` rows of that Shell section |
| | Motion blur, Motion blur: Interpolation | `motion_blur.*` (interpolation: same_as_framegen, motion_version, quality with learned_half) |
| Overlay | HUD, HUD: Placement, HUD: Appearance | `fps_display.*` (HUD: switch, readout, visibility) |
| | Crosshair, Crosshair: Auto-hide, Crosshair: Scaling | `crosshair.*` (Crosshair: switch, line, dot, outline) |
| | Zoom | `zoom` |
| Input | General (`input.general`) | `gamescope.force_grab_cursor`, `force_grab_keyboard`, `force_grab_fullscreen_only` |
| | Autoclicker, Null binds | `autoclicker`, `null_binds` |
| Audio | Mixer, Effects | `audio.capture`; `audio.dynamics` |
| Settings | Appearance: Notifications, System | `notifications`; `system` (clipboard sync) |

Not in a profile, so not exportable (global or per game, outside the profile file): True Sens,
the keybinds, the Steam overlay switches, Compatibility switches, the Shell's own look
(`overlay.*`), per-game selected profile.

## Size

Both are large (`ModalSpec::bLarge`, `LargeModalPx()`): 62 % of the menu's width and 75 % of its height, at least
980 x 660 and at most 1500 x 1100, never closer than 8 to its edge, so nearly the whole menu at 720p. The boxes
take all the height there is; title and buttons are always in view. `Why:` a deliberate departure from the
mock-up, whose 860 x 480 was too small for the owner: *"right now they are really small"*.

Where the menu has less than 660 x 480 at the chosen UI scale (1280x720 at 200 %), these two dialogs alone are
drawn smaller, just enough to fit (`LargeModalScale()`; there about 135 %). `Why:` at full scale Paste covered
"From profile", the name's field its label, the lower boxes showed half a line, and the clipboard note had no
room; moving single controls would not have given the lists their height back.

## Export dialog

Title `Export <profile>`, left **What to export** (the tree, starts from
`DefaultTicks()`; a parent shows Off / On / Mixed and sets all its children; a short note stands behind the name), right **Preview**
(read-only text of exactly what will be copied, recomputed on a change only). For a game profile
that inherits, **Include inherited values** (ticked by default): ticked writes the full resolved
values so the file works without the parent, unticked only what the profile changes. Primary
**Copy to clipboard** is disabled with nothing ticked; it copies, then toasts `Settings copied:
N groups`. When Clipboard sync is off a muted note says the copy stays inside gamescope.

## Import dialog

A 2 x 2 grid of boxes; the upper two get 42 % of the height, but at least 158 where there is that much. **Source** (top left) has a
Multiselector, `Paste JSON | From profile`, always segmented (`controls::Segmented()`, both labels
full). `Why:` `Choice` downgrades to a dropdown when cramped, and a modal does not run the
Shell's popup machinery, so that dropdown could not open (user: *"I can't open the dropdown"*).
*Paste JSON*: an editable field and a Paste button (Ctrl+V works); it parses on every change and an
error shows inline in **orange** under the field. Paste stands beside the choice of the source. *From profile*: a list of the existing profiles
(same labels as the destination list); picking one calls
`ExportSettings(name, every group, bResolved = true)` in memory and feeds that text through the
same `ParseExport()` path as a paste, message `Settings of '<name>': N groups`. Each source keeps
its own text, so switching back and forth loses nothing. Everything below the Source pane is
the same for both.

**Destination**: a multi-select list, `New profile` first, then every profile. Click selects
only that row; Ctrl+click toggles a row; `New profile` is exclusive (clicking it, with or
without Ctrl, selects only it; Ctrl+clicking an existing profile replaces it); the selection is
never empty. Shift+click selects the range between the **anchor** (the row last clicked plain or
with Ctrl) and the clicked row, replacing the selection; Ctrl+Shift+click adds that range. The
anchor does not move on Shift. `New profile` never shares a multi-row range: it is dropped from
it (only a range that is just that row selects it). Up/Down/Home/End stay single-select; with
Shift they extend the range from the anchor instead (`ListBoxMultiClick()`, anchor kept in the
list's ImGui state). Below the list: for a new profile a Name row,
prefilled from the pasted profile name and made free (`Comp 2`), with an error line only while
the name is refused; otherwise `Imports into '<Name>'` or `Imports into N profiles`. Importing
into the source profile itself is allowed (it shows 0 changes).
**What to import**: the same tree; groups the source lacks are greyed and never ticked, the rest
start ticked except Resolution. **Changes**: per destination a headline (count, plus `A backup of
<Name> is kept as <Name>.json.bak` for an existing one), then one line per setting as the right column writes changes (`FPS limit  72 fps > 90 fps`,
`ui::shell::StoredChanges()`; a value without a row shows its dotted key), `N unknown values skipped`. The count is
the number of these lines, also in the message afterwards. `Why:` two keys can hold one setting
(`config::KeysStoredWith()`, the limiter's number), which counted twice; one destination
reads as a single block. The primary is disabled until the JSON is valid, a group is ticked and
(new profile) the name is usable, so an invalid source cannot reach `ApplyImport()`.

The press checks **every** destination first (`CheckImport()`, the dry run of `ApplyImport()`),
and only if all pass writes each one (`panelconfig::ApplyToAll()`). A refusal keeps the dialog
open (toast and inline line); if a write fails midway the message names the profile and how
many were already written. The result is a toast naming destination, applied count and skipped
count, or `Imported into N profiles: ...`. The new profile is **not** selected; the user picks
it in the list. Importing into the session profile bumps the config generation (every panel
reloads) and runs the live-apply hook, so the values take effect at once
(`tests/test_overlay_profiles.cpp`).

Layout: the message under the field and the destination note are sized to their content (no message, no space; one note line, or the Name row plus an error line only when there is an error), so the
field and the list fill their pane.

When Clipboard sync (Settings > System) is off, the desktop clipboard does not reach gamescope,
so Paste only sees text copied inside it; the dialog says so.

## Keyboard

The overlay never enables ImGui nav, so each dialog owns a cursor over the tree rows
(`TreeCursorStep()` on `ListBoxStep()`, skipping greyed rows): Up/Down/Home/End move it, Space
toggles, Esc closes. Over the Source and Destination lists, Up/Down/Home/End/Enter go to the
hovered list and the tree ignores them; the mouse wheel scrolls a hovered list with no click
needed. Ctrl+click and Shift+click are the multi-select gestures in the Destination list (a plain
`ListBox` ignores them). Tree keys are ignored while a text field is active, and Enter never
confirms while the paste field has focus (the modal's own rule: no confirm with an active item).

## Why

- **Validated before anything changes.** The reference design applied first and complained later.
  `ParseExport()` rejects the whole text, and `ApplyImport()` re-validates, so nothing is touched
  on bad input.
- **Pasted values are checked like ConfigManager reads them.** An integer setting takes only an
  integer that fits an `int`, a float setting any finite number, bool and string their own type;
  anything else is unreadable and skipped, and text over 1 MB or nested deeper than 16 levels is
  refused before parsing (real exports nest 4). `Why:` the paste comes from other people, and a
  value ConfigManager would drop to its default (`144.5` for an integer) would show in Changes
  but write something else; deep nesting would cost the overlay thread on every keystroke.
- **A backup.** An import overwrites a profile's file; `<Name>.json.bak` (one per profile, the
  older overwritten) is written first, so overwriting is not a danger action and needs no second
  dialog.
- **Skipped values are shown.** Keys this build does not know, and values of the wrong type, are
  counted and listed in Changes instead of being dropped silently.
- **Orange, never red.** Red is for destructive confirmations only (styling guide).
- **No temp profile file.** Settings <-> sections goes through the pure
  `config::SettingsToSectionsJson` / `SettingsFromSectionsJson`; an earlier version wrote a
  throwaway file into the real `profiles/` directory, which could flash up in the list and be left
  behind by a crash.
- **The source profile is exported with inherited values.** *From profile* uses
  `bResolved = true`, the Export dialog's default: a game profile that inherits stores only its
  differences, and importing that sparse text would copy almost nothing into a general profile.
- **Validate all destinations before writing any.** One bad destination (a profile deleted
  meanwhile, a refused name) must not leave several others already overwritten; only a disk
  failure during the writes can still stop midway, and that case is reported with the count.
- **From profile feeds the paste path, not a second one.** Parse, ticks, Changes and Apply stay
  identical, and nothing is written to disk to hand the text over.
- **A list scrolls away from its selection.** `ListBox` used to pull the selected row back into
  view every frame, undoing each wheel notch (a list whose selection was off-screen could not be
  scrolled until clicked). It now does that only on the frame the selection moved
  (`ListBoxScrollTop()`).
