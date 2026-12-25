# Profiles

**Profiles v2 (2026-09-06).** A profile is the settings file being edited; each game
remembers which one it selected; a game profile may inherit from a general one;
`--profile <name>` picks one for the session. Concept and the reasons behind it:
[`../planning/profiles-concept.md`](../planning/profiles-concept.md). File layer:
`src/Config/ConfigManager.{h,cpp}` and `src/Config/ConfigSchema.h`; tests in
`tests/test_config.cpp` (file layer, migration, session, CRUD) and
`tests/test_overlay_profiles.cpp` (the pure half of the area).

**The Profiles area itself (`setup.profiles`)** is the user's own sketch -- a list
leading the sheet, Create / Copy / Edit / Delete under it as modals, an Inherits
dropdown, a "Filter game profiles" switch and one Status row -- see
[The Profiles area](#the-profiles-area-setupprofiles) below. The old Per-game area
(`setup.pergame`) is gone for good: a game's settings *are* a profile.

## The model, in plain words

- A **profile** (`profiles/<Name>.json`) is the settings you are editing. **Every
  change is saved into it immediately**; there are no load/save buttons and nothing
  is ever "applied" or copied.
- Two kinds. A **general** profile (`Comp`, `Casual`) stands alone. A **game**
  profile is bound to one app id (shown as `[Game] <profile name>`, the game's own
  name on the line's muted text) and may **inherit** from exactly one general
  profile. Two levels, no chains -- a game profile can never be a parent.
- **Selecting a profile in the list loads it and is the assignment**: the current
  game remembers the selection (`games.<AppId>.selected`). A game seen for the first
  time uses `Default` (since 2026-11-23; `last_general` only serves sessions with
  no app id). There is no "default" row; a fresh install gets `Default`, created
  from the built-in defaults the first time anything asks.
- **Inheritance is live.** A game profile stores only the values that differ from
  its parent; everything else follows the parent as it changes. The UI will mark
  each value *inherited* or *overridden* and offer *Reset to inherited*.
- **Appearance** (`overlay.*`: UI scale, accent, opacities, cursor look, window
  geometry, toast placement) stays in `global.json`, as before. It is about the
  player's screen, not the game, and never rides in a profile.
- The per-game facts that are not settings -- which PipeWire stream is this
  game's (`audio_node`), and the Mixer's saved Game volume (`game_volume`, a display
  fraction 0..1.5, absent = 1.0) -- live on the game's entry in `global.json`, not in a
  profile, because `audio_node` names one game's process and a profile can be shared.
  `Why:` the saved volume was first a per-profile key; the user corrected it: *"Even if
  two games use the same profile, it has to somehow differentiate between them"*. Its
  key is the app id, else (no app id) the launched executable's basename
  (`config::ChooseGameVolumeKey()`) -- such a fallback entry carries only `game_volume`,
  has an empty `selected`, and so is never read as a profile assignment; assignment
  stays keyed on `SessionAppId()`/`ResolveAppId()` only, so a non-Steam game
  does not become a "game" by having a volume saved. See audio-capture.md.

## Files

```
~/.config/gamescope-ritz/
  global.json             schema 3: overlay + the pointers
  profiles/<Name>.json    one per profile: metadata + the per-layer sections
  games/                  schema-2 leftovers, never read again (see Migration)
```

`global.json`:

```json
{
  "schema_version": 3,
  "overlay": { "display_scale": 1.25, "accent_hue": 218.0, "...": "..." },
  "profiles": {
    "last_general": "Comp",
    "games": {
      "252490": { "selected": "Rust", "audio_node": "RustClient.exe", "game_volume": 0.6 }
    }
  }
}
```

A general profile (`profiles/Comp.json`) -- every section, in full:

```json
{
  "schema_version": 3,
  "name": "Comp",
  "kind": "general",
  "gamescope": { "filter": "FSR", "sharpness": 4, "...": "..." },
  "fps_display": { "...": "..." },
  "crosshair": { "...": "..." },
  "reshade": { "...": "..." },
  "notifications": { "muted": false },
  "system": { "clipboard_sync": true }
}
```

A game profile inheriting from it (`profiles/Rust.json`) -- only what differs:

```json
{
  "schema_version": 4,
  "name": "Rust",
  "kind": "game",
  "app_id": "252490",
  "game_name": "Rust",
  "inherits": "Comp",
  "gamescope": { "sharpness": 9 },
  "reshade": { "saturation": { "enabled": true } }
}
```

A standalone game profile (`"inherits": ""`) stores everything, like a general one.
`name` always equals the file name; `game_name` is the focused window's title, written
the first time the game is seen (`NoteFocusedWindowTitle()`), so the list's muted text
can name the game (`Rust · inherits Comp`) while it is not running; before that it
shows the app id. **The label is always the profile's name** (`[Game] Rust Ranked`),
never `game_name` -- see the label rule under the Profiles area.

## App id

**2026-09-15.** A game profile's `app_id` is an **opaque string**, everywhere this
fork owns it -- it does not have to be a Steam app id, or numeric at all. Asked for in
these words:

> *"Make it fully compatible with string based IDs (for different games and setting
> the ID manually). Make sure that it takes those too, when in the GUI and creating a
> profile."*

**The validation rule (`SanitizeAppId()`, `Config/AppId.h`):** trim leading/trailing
whitespace, then reject the id if what's left is empty, or contains `/`, `\`, or a
control character (0x00-0x1F or 0x7F); accept everything else verbatim, digits
included. `Why those three and nothing more:` the id is never used to build a
filesystem path today -- it is only ever a JSON value and a JSON object key under
`profiles.games` in `global.json`, and a JSON string tolerates spaces, dots, and
anything else UTF-8. `/` and `\` are refused anyway, defensively, on the chance a
future caller ever path-joins it; nothing else is restricted, so a Steam app id
(`252490`), a hand-picked slug (`my-game`), an id with a space (`my game`), or a
reverse-DNS-style id (`com.example.Game`) are all legal. The Create/Edit modal's
`GameID` field (`CheckProfileForm()`, `Overlay/PanelConfig.h`) holds every game
profile to this same rule, inline, before the id ever reaches `ConfigManager`.

**Numeric-only consumers degrade cleanly, not incorrectly.** The one such consumer, the
Friends list (matched Steam's numeric friend/game data), was removed 2026-11-27. Auto-detection
(`STEAM_COMPAT_APP_ID`, `SteamAppId`, the `STEAM_COMPAT_DATA_PATH` basename) stays
numeric-validated as always -- those are Steam's own signals and are only ever
going to be numeric; the string-id path is for the explicit override and the GUI
field.

**The env var override renamed** from `GS_RITZ_APPID` to `RITZ_GS_APPID` the same
day. The old name is still accepted as a fallback for one release: if only the old
name is set, gamescope-ritz uses it and logs one warning naming the new variable; if
both are set, `RITZ_GS_APPID` wins silently. See `Config/AppId.h`'s `ResolveAppId()`
for the full precedence order.

## Which profile a session edits (`SessionProfile()`)

1. the **session override** -- `--profile`, `GS_RITZ_PROFILE`, or the `ritz_profile`
   console command;
2. `games.<AppId>.selected`, when a game is identified (`SessionAppId()`, DECISIONS
   #21) and that profile exists;
3. `last_general`, if it exists -- **only when no app id is known**;
4. `Default`, created from the struct defaults if it does not exist.

So a session with an app id goes override, the game's selection, `Default` (also when
the remembered profile was deleted); `last_general` is not consulted.

*Why (2026-11-23):* the user asked for a new game to start on `Default` instead of
following whatever general profile was selected last in another game. The no-app-id
exception is the lead's decision: with no app id nothing else can remember a
selection, so dropping rule 3 there would put every such session back on `Default`
at each start. `--ritz-dump-config` reports the source as "last general profile (no
app id)" in that case.

`SelectProfile(name)` persists the choice -- `games.<AppId>.selected` when a game is
identified, and `last_general` whenever the profile is general -- clears any session
override, and bumps `ConfigGeneration()` so every panel's `EnsureConfigLoaded()`
reloads through `ResolvedSettings()`. With no app id a *game* profile can only be
selected for the session (there is no game to remember it for); a general one is
remembered as `last_general`.

### How a select reaches the screen (2026-09-06)

Two things happen on every generation bump (select, `ritz_profile`, Create/Copy,
Reset to inherited, a rename or delete that touches the session):

1. **The live-apply hook.** `BumpConfigGeneration()` calls the function `main.cpp`
   installed with `config::SetLiveApplyHook()` -- `ritz_apply_config_live()`, the
   live half of the startup apply -- with the freshly resolved settings: filter,
   scaler, sharpness, the VRR/HDR/tearing ConVars, the shader effects, force-grab
   cursor, the colour-management setters and the clipboard-sync flag. `Why:` panels
   reload **lazily**, the first time they draw after the bump, and the Display area
   is the one whose values live in compositor globals rather than in something read
   per frame. Before the hook, a profile selected from the Profiles area changed
   nothing on screen until the Display area itself was opened -- and not even then
   on that area's *first* load, which assumed the startup apply had covered it
   (measured headless, requests-2026-09-06 item 1: the sharpness row still read the
   old profile's value after a select). The per-frame readers (HUD, crosshair,
   notifications) reload themselves within a frame and were never the problem. The
   hook is installed *after* the startup apply, so the `--profile` bump at launch is
   covered by that and never by the live path (which wants a running compositor).
2. **Every panel reloads** on its next draw or edit (`EnsureConfigLoaded()` compares
   the generation), so the sheet's rows show the selected profile's values.

**The ordering rule this forces on every setter (2026-09-06): write the config first,
apply the live value second.** Both halves above are *synchronous*, and `Cfg()` is not
a plain accessor -- the first call after a generation bump reloads `s_CachedSettings`
and pushes that still-pre-edit snapshot back into the very globals the controls write
(`PushCachedSettingsToLiveState()`). So a setter that assigned its live global and only
then called `Cfg()` had the assignment overwritten one line later: the value was saved
and displayed correctly but had no live effect until the identical edit was made a
second time (same generation, no re-push). `Why it took a regression gate to find:` the
row, the summary and the JSON all read correct throughout -- only the picture was
stale. Measured as `scripts/pointer-regression.sh`'s `unlocked-resync` losing the
resync from an Auto->Stretch scaler toggle and crediting it to the no-op repeat
(bisected to `a6c413d`, which made the push unconditional). PanelDisplay now routes
every setter through one helper, `ApplyEdit( fnWriteCfg, fnApplyLive )`, which
sequences config-then-live-then-save, so a call site cannot get the order wrong and a
setter added later inherits the rule. The `BumpConfigGeneration()` half of the contract
is pinned by `tests/test_config.cpp`'s "the live-apply hook fires synchronously on a
generation bump" case; the panel itself is not unit-linkable (steamcompmgr globals,
X11, the backend), so the end-to-end behaviour is measured headless instead --
headless, where one scaler edit made as a
session's first action, and again straight after a select, moves the letterbox bar's
pixels before and not after the fix.

## Inheritance: how the diff works, and its ceiling

On every write of an inheriting game profile (`EnqueueRoutedWrite()` from any panel,
`SaveProfile()`, the CRUD below) the resolved settings and the resolved parent are both
serialised to canonical JSON and only the keys whose value differs are stored
(`SparseDiff()`; nested objects recurse and vanish when nothing inside differs).
Reading is the reverse: the parent's sections, the child's sparse keys deep-merged
over them, then parsed (`DeepMerge()`, `ResolvedSectionsJson()`). Both sides are
canonicalised through the struct first, so a parent written by an older build (missing
a section added since) does not make every key of that section look overridden.

### The routed-write merge (2026-09-06)

`EnqueueRoutedWrite(settings)` does **not** write the caller's struct whole. Every
panel keeps a full `Settings` and passes the whole thing, but its copy of the *other*
sections is only as fresh as its last generation reload -- a select, never another
panel's edit. So a write from the Crosshair area used to carry `gamescope.sharpness`
as that area last saw it and put it back on disk **and in the mirror**, undoing the
Display area's edit; the next select then reloaded the reverted value. That was the
whole of the user's *"edit something, switch, switch back -- nothing changed"* report
(measured: sharpness 10 -> crosshair gap edit -> sharpness 5 again).

The funnel merges per top-level section instead: it starts from the mirror's current
sections and takes a section from the caller only when **the caller changed it**,
judged against (a) the caller's own last write since the last generation bump -- keyed
by the address of the struct it passes, which is each panel's file-static copy -- or,
on its first write, (b) the states `ResolvedSettings()` has handed out since that bump:
a section equal to one of those is a copy the caller loaded, not an edit. Both records
are cleared on every bump, when every panel reloads anyway. Pinned by
`tests/test_config.cpp`'s "never undoes another panel's edit" case (including a panel
that loaded between two edits of another, and a revert to the loaded value).

`Why at the funnel and not per-section writes in every panel:` the same reason the
inheritance diff lives there -- every existing and future section gets it with zero
panel code, and the panels' whole-struct habit is exactly what the funnel was written
to absorb. `Ceiling (narrowed, 2026-09-06):` a panel that writes **without ever
loading** (a setter that skips its `EnsureConfigLoaded()`) passes struct defaults,
which were never handed out and so count as edits. PanelDisplay's Upscaling
(`SetSharpnessUiPercent`, `SetFilter`, `SetScaler`), Frame limiter (`SetFpsLimit`) and
Resolution (`ApplyNestedMode`) setters were the known case -- reachable from the
palette or `overlay_e2_set` before any other Display area had drawn, since only the
Frame limiter's `fps_limit` *getter* went through `Cfg()`/`EnsureConfigLoaded()` and
every other setter there mutated `s_CachedSettings` directly (measured: crosshair
defaults and `filter: LINEAR` landing in a game profile from the first Upscaling edit
of a session). Fixed by routing every one of those setters through `Cfg()` first (a
forward-declared `Cfg()`, since some of them are defined above its own declaration in
the file) and by dropping the `if ( bIsReload )` guard around
`PushCachedSettingsToLiveState()` in `EnsureConfigLoaded()` -- that guard assumed a
panel's very first load was always the untouched startup state, which stopped being
true once `SetLiveApplyHook()` existed and a select could land before this panel's
first draw. Pinned by `tests/test_config.cpp`'s "a routed write from a caller that
never resolved settings first clobbers sections it never touched" case and measured
headless: an
Upscaling-first session and a Crosshair-first session each land only their own key in
the game profile, nothing else. **What remains:** the underlying design property is
unchanged -- `EnqueueRoutedWrite()` still has no way to tell "this caller never
loaded" from "this caller deliberately reset every field to its default", so a
*future* panel that writes through the funnel without ever calling
`ResolvedSettings()`/`EnsureConfigLoaded()` first would reproduce the same failure.
There is no longer a known reachable instance of it in the tree; the residue is a
coding discipline every panel must keep (load before you mutate the whole struct you
hand to `EnqueueRoutedWrite()`), not a guarantee the config layer itself enforces.

`OverriddenKeys()` is the set of dotted keys the session profile stores itself
(`"reshade.saturation.strength"`, `"fps_display.enabled"`), cached on the write
sequence so the UI can ask every frame; `ResetKeyToInherited(key)` drops one and bumps
the generation.

`ponytail:` **the ceiling.** A value the user sets *equal* to the parent's is stored as
nothing, reads as inherited, and will follow the parent later. The alternative --
per-key "explicitly set" plumbing through every panel's binding -- was judged not worth
it for this case; if it ever bites, the fix is a per-key marker on the write path, not
a redesign. Stated in `ConfigManager.h` beside `OverriddenKeys()`.

`Why diff-based and not per-key plumbing:` every panel keeps a whole `Settings` struct
and writes the whole thing through one funnel; a diff at that funnel gives inheritance
to every existing and future section with zero panel code, which is the extensibility
the concept was written for.

### The same merge on the global path (2026-09-07)

`global.json`'s `overlay` section had the **identical bug class**, and it was measured by
`scripts/settings-audit.sh` on 2026-09-07.
`EnqueueGlobalWrite(settings)` assigned `settings.overlay` over the mirror whole, and that
one section has **several** writers, each holding its own long-lived copy:
`PanelConfig.cpp`'s `s_GeneralSettings` (Appearance and the Profiles filter),
`PanelCursor.cpp`'s `s_Settings` (the Cursor area), and the notification placement.
So one write from the Cursor area put **nine** Appearance/Profiles fields back —
accent hue 255 -> 218, display scale 1.05 -> 1.0, background blur, background darkening,
window opacity, notification opacity, notification scale, notification placement and the
profiles filter — in all three routing situations; symmetric in the other direction. In
the user's terms: *the Appearance and Cursor areas undid each other.*

`How it was fixed:` the routed write's merge was **generalised**, not duplicated. The
judgement in `ConfigManager.cpp` moved into one `CallerEditMerge` struct (the base map
keyed by the caller's address, the handed-out set, the `Merge()` that starts from the
mirror and takes a key only when the caller changed it, `Forget()` on a generation bump),
and there are now two instances of it: `s_RoutedMerge`, which merges per top-level
**section** of the session profile, and `s_GlobalMerge`, which merges per **field** of
`overlay`. `EnqueueGlobalWrite()` and `EnqueueOverlayWrite()` both go through
`MergeOverlayFromCaller()`; the latter is keyed by the `OverlaySettings`' own address, so
`Keybinds.cpp`'s overlay write (`config::EnqueueOverlayWrite( g_OverlayForWrite )`) and
`EnqueueGlobalWrite()`'s are distinct callers.

`Per leaf, not per section (2026-12-15):` the routed merge used to judge whole sections,
assuming one writer each. `gamescope` has two (Input's and Display's copies; `audio` has
the Mixer and Effects too), and a stale section won whole once it differed from its base:
"Only in fullscreen" set in Input went back to off on the next Display edit, on disk and in
the mirror. Now each leaf is judged alone (arrays, null and nested objects count as one
leaf, compared whole). A caller with no base yet cannot be judged by "equal to anything
handed out", because for a leaf both bool values have been handed out. So the funnel keeps
whole-section snapshots, and `ResolvedSettings()` stamps the snapshot into the returned
struct (`Settings::loaded_from`, a `shared_ptr`: it travels with the panel's copy, owns the
snapshot so no eviction can lose it, and is never saved; a stamp from before a generation
bump is ignored): a
leaf differing from the copy the caller loaded is an edit even if its value was handed out
before, and a leaf equal to it is stale and never wins. A hand-built struct without a
stamp falls back to the snapshot differing in the fewest leaves (latest on a tie).
`Not covered:` the global merge (per field of `overlay`) still has the first-toggle gap
for a caller with no base whose new value equals a handed-out one; no panel hits it today
(reproduced by a probe test, not fixed).

`Why per field and not per section here:` `overlay` **is** one section. A per-section merge
would have asked "did this caller change `overlay`?", answered yes (it changed one field of
it), and taken the caller's whole copy — exactly the clobber. The unit of ownership on this
path is the field, because the writers each own a handful of fields of one shared section.
That is the whole difference between the two instances; the judgement is the same code.

`LoadGlobal() serves the mirror, not the file (same change):` reading the file handed a
caller a copy that was already behind a queued write — the writer coalesces for up to 500 ms
— and that copy then went straight back through `EnqueueGlobalWrite()`. The notification
placement's "fresh `LoadGlobal()` per click" was such a caller. Serving the in-process
mirror makes a fresh copy equal to the mirror in every field the caller did not touch, so
the merge has nothing to misjudge, and every read is recorded as handed out. The stale
`.tmp-<pid>` sweep (#21) deliberately stayed on `LoadGlobal()` rather than moving into the
mirror's own `EnsureGlobalLoaded()`, which latches after the first load and would never
collect a file orphaned later in the same process.

`And the panels' side:` `PanelCursor.cpp` and `PanelConfig.cpp` both carried a comment
saying their copy was loaded once per process and nothing could make it stale, *because*
no profile apply or reload touches `overlay`. That reasoning was wrong — it only ever
considered the *profile* writers, and missed that these two areas write the same `overlay`
object as each other. Both now reload on `config::ConfigGeneration()` like every other
panel. The merge alone makes the staleness harmless on the **write** side; the reload keeps
the **read** side honest (a row must not go on showing a value another area has since
changed) and matches the merge's own bookkeeping, which a bump clears.

`Pinned by:` `tests/test_config.cpp`'s *"a second writer with a stale copy cannot revert
another writer's global-section field"* (both directions, plus a deliberate revert to the
caller's own last-written value, which must still reach disk) and *"EnqueueOverlayWrite
merges per field too, against its own caller identity"*. Measured green end to end by the
audit re-run in `results-after-fix.txt`: 42 failures -> 0.

## The Profiles area (`setup.profiles`)

(Since 2026-12-25 its rows stand in one card, "Saved profiles", and the line under the page's name reads
"<profile> is in use, every change is saved at once".)

`src/Overlay/PanelConfig.cpp` (drawing and the config calls) and `PanelConfig.h`'s
`panelconfig` namespace (every decision, pure, pinned by `tests/test_overlay_profiles.cpp`).
Captures were taken headless. Top to bottom, exactly the sketch:

1. **The list** (`profiles.list`, a `CompositeKind::List` band -- six rows tall, edge
   to edge, the one composite that spends the label column). One line per profile
   from `ListProfiles()`: general ones by name, game ones as a muted `[Game]` tag plus
   **the profile's own name** (`ListLabel()`); the muted right-aligned text is the
   parent (`inherits Comp`), its game when it follows none, or `general` for a general
   profile (2026-12-25) -- with `launch option` first on the line a `--profile`
   override selected (`ListSecondary()`). **The label rule** (2026-09-06, user
   feedback verbatim: *"It shows the process/game name. Not the actual profile
   name."*): wherever a profile is named -- list, badge, Status, toasts, modal titles
   -- it is `[Game] <profile name>`, never the game's window title. `Why:` the name
   is what the user typed, what the toast says and what the file is called; a
   profile named `CS2` that showed as `Counter-Strike 2` could not be matched to any
   of those, and two profiles for one game would have been indistinguishable. The session
   profile is the outlined line. **Clicking a line (or Enter while hovering it) is
   `SelectProfile()`**: it loads the profile and is the assignment this game remembers
   (no message: the line, the head and the top bar say it). Left/Right on the selected band step the
   selection too (the same `AdjustValue()` every row uses). `Why no load or save
   buttons:` a profile is the live file (concept v2, decision 3) -- selecting *is*
   loading, and every edit is already saved, so a Load or Save button would be a verb
   with nothing left to do; the v1 rows it replaces (Use / Restore / Save changes /
   Auto-save) existed only because a profile used to be a copy. `Why the list leads:`
   the user's sketch; the list is the whole model on one screen -- which profiles exist,
   which is selected, which inherit from what -- and everything under it acts on the
   selected line, so it has to be read first.
2. **Create · Copy · Edit · Delete** -- four equal chips on the band's last line
   (`Entry::ListAction()`, drawn by `controls::VerbStrip`), each a `ui::Modal`:
   - **Create**: `Game specific` switch (off by default) -> when on, `GameID` (prefilled
     with the running game's app id, editable) -> `New profile name`; primary
     **Create** -> `CreateProfile( meta )` from the current resolved values, then the
     new profile is selected (`Created 'X'`). **The name starts as the GameID** while
     `Game specific` is on and no name was typed (`panelconfig::CreateAutoName()`,
     2026-12-15; the ID itself, not the game's title, made free like an import's name
     -- `730 2` -- and stripped of characters a name refuses; empty with no usable
     ID). It follows edits to GameID, goes back to empty when the switch is turned
     off, and is never touched once the user typed something or while the name field
     has the keyboard. Copy starts with the next free name (`Rust 2`), Edit with the profile's own. `Why:` the user: *"when
     creating a new profile and it's game specific, make the profile name the game ID
     by default. Right now it's just not filled at all by default."* A new game profile inherits the general
     profile in play (`NewGameInherits()`: the session profile when it is general,
     else the session's own parent), so it starts as a clean child storing nothing.
   - **Copy** (`Copy Rust`, field `Name of the copy`): the same fields prefilled from the selected profile;
     primary **Copy** -> `CopyProfile()` of its *resolved* values, then selected.
   - **Edit** (`Edit Rust`): the same fields prefilled from the profile's own
     metadata; primary **Save** -> `EditProfileMeta()` (rename follows every pointer;
     becoming general clears app id and inherits).
   - **Delete** (`Delete Rust?`): what is lost (`panelconfig::DeleteText()`): for a general
     profile that its children keep their values, for a game profile how many values are set
     only for this game and that it uses Default from then on; primary **Delete** is
     danger-tinted. The last remaining profile's Delete chip is disabled and the
     Inspector's CONFIGURE page says why (`DeleteBlocker()`): deleting the only profile
     would recreate `Default` from the built-in defaults behind the user's back.
   Validation (`CheckProfileForm()`): the name must survive `SanitizeProfileName()`
   unchanged and be free; the app id is any string `SanitizeAppId()` accepts (see
   [App id](#app-id) below -- **not** digits-only since 2026-09-15). **Every refusal is inline** -- the
   offending field gets the Text atom's red boundary and its sentence sits under the
   form, a config-layer refusal (a parent with children turned into a game profile, a
   name collision the check missed) is printed the same way, and the modal stays open
   with the typed fields intact (`ModalSpec::fnValidate`). `Why inline and never a
   toast:` a toast disappears while the user is still looking at the form, and the fix
   is in the form; the only toasts the area emits are the three successes (`Now
   editing`, `Created`, `Deleted`).
3. **Inherits** (`profiles.inherits`, a Choice: `None` + every general profile), drawn
   only while the selected profile is a game profile; changing it is
   `EditProfileMeta()` with the new parent (resolved values kept, re-diffed). A refusal
   here is the one toast-shaped error, because the row has no field to sit beside.
   **Rendered as a real dropdown** (`Entry::Dropdown()`, 2026-09-06 -- user feedback,
   verbatim: *"The inheritance selector should be a dropdown. Not multiple buttons."*)
   rather than `Choice`'s own segmented-or-auto-downgrade rendering: the option set is
   one row per saved general profile, which is user-created and unbounded, not a fixed
   handful of words -- see `ui-design-guide.md`'s `ui::controls::Dropdown` entry for the
   full when-to-use rule. Still a plain `Kind::Choice` with an int index everywhere else
   that matters (the palette, `overlay_e2_set`/`get`, the Inspector, persistence) --
   only the Sheet/Inspector row's choice of atom changed.
   **Filter game profiles** (`profiles.filter`, a Switch, **on by default**): on hides
   other games' game profiles, general ones always show, and the session profile is
   always listed whatever the filter says (a `--profile` of another game's profile
   would otherwise have no line to outline). Persisted in `global.json` as
   `overlay.profiles_filter_other_games` -- a view preference about this screen, not
   a setting a game could want differently, so it rides with the other overlay
   preferences rather than in a profile. `Why on by default:` with one profile per
   game the list grows by one line per game played; the common question is "which
   profile does *this* game use", and the other games' lines only answer it by noise.
   Two rows rather than the sketch's one: a dropdown and a labelled switch sharing one
   row would fight for the control zone at every width the shell supports.
   **Export and Import** sit on a second strip under those four: settings as JSON text
   through the clipboard, see [profile-export.md](profile-export.md).
4. **Status** (`profiles.status`, one Facts row, last): `[Game] Rust · inherits Comp`,
   naming the game only when the profile is not this game's own (`Casual · game
   Rust`, `Casual (launch) · game Rust`), so it fits the control zone beside a column
   Inspector; the Inspector's DETAILS carry the long form with the app id
   (`editing: [Game] Rust · inherits Comp · game: Rust (252490)`), the launch option,
   the file and the profiles directory. The list's own DETAILS hold the counts.

**Everywhere else.** While the session profile is a game profile with a parent:

- Every row of every area that resolves to a config key is *inherited* or
  *overridden* (`OverriddenKeys()`); an **overridden** row carries a small accent arrow
  after its label (a press follows the parent again), an inherited one a quiet arrow up if its
  value is not the program's default. The right column says "Comes from the profile Comp", or
  "Set for this game" with **Reset to inherited**, which drops the row's key *and* its parameters' (`ResetKeyToInherited()`,
  the same scope as `reset`). Wherever a text names what the parent has (right column, list of changes, foot
  line, the arrow's tip) it is the parent's REAL value, `Registry::ParentText()` over `config::SessionParentKey()`
  / `SessionParentSettings()`. `Why:` it used to be the program's default, which is wrong as soon as the parent
  changed that setting itself; a value that cannot be known is not named. The key a row resolves to is its `Entry::Key()` /
  `Parameter::Key()` (`"fps_display.enabled"`), else its registry id when that is
  already a real key (`crosshair.line_length`); a row that resolves to nothing
  (`audio.*`, `cursor.*`, the Log's filter) shows nothing
  (`Registry::KeyStateFor()`, `config::IsSettingsKey()`). The Profiles area installs the answers through
  `Registry::Inheritance()`, so the registry itself stays free of the config layer.
- The profile being edited stands in the menu's top bar.

Keyboard reach: the list's Up/Down/Enter apply while hovered (Controls.h), Left/Right on
the selected band step the selection; the four verbs and the Reset chip are pointer (and
palette-jump-to-row) only -- a keyboard route to a verb strip needs a focus cursor the kit
does not have yet, flagged rather than faked.

## The API the Profiles area calls (`Config/ConfigManager.h`)

| Need | Call |
|---|---|
| the list | `ListProfiles()` -> `std::vector<ProfileMeta>`; `LoadProfileMeta(name)`, `ProfileExists(name)` |
| what the session edits | `SessionProfile()`, `SessionProfileParent()`, `SessionProfileOverride()`, `SessionAppId()`, `SessionGameName()` |
| the values | `ResolvedSettings()` (every panel's `EnsureConfigLoaded()`), `LoadProfile(name)` (resolved) |
| select | `SelectProfile(name)` |
| Create / Copy / Edit / Delete | `CreateProfile(meta, from=nullptr)`, `CopyProfile(src, meta)`, `EditProfileMeta(old, meta)`, `DeleteProfile(name)` -- each returns a `ProfileOp` (`ok`, `error` text for the modal) |
| markers | `OverriddenKeys()`, `ResetKeyToInherited(dottedKey)` |
| the game entry | `GameEntry(appId)` -> `{ selected, audio_node, game_volume }`, `SetGameAudioNode(appId, binary)`, `GetGameVolume(key)` / `SetGameVolume(key, fraction)` / `SessionGameVolumeKey()` |
| launch option / live switch | `UseSessionProfile(rawName)` -> `{ ok, name, created }` (a missing name is created empty) |
| writes | `EnqueueRoutedWrite(settings)` (every panel), `SaveProfile(meta, settings)` (sync), `EnqueueProfileWrite(meta, settings)` |

Rules the CRUD enforces (each refusal comes back as `ProfileOp::error`): a name must
survive `SanitizeProfileName()` unchanged and not exist yet; only a game profile may
inherit, and only from a general profile that exists (never itself); a game profile
needs an app id; **a general profile with children cannot become a game profile**;
**rename follows every pointer** (assignments, children's `inherits`, the session
override); **deleting a parent bakes its children** (resolved values written,
`inherits` cleared); switching a profile's parent, or its kind, keeps its *resolved*
values (re-diffed against the new parent, or baked in).

`SetGameAudioNode()` is what `PanelAudio.cpp`'s stream picker writes now (it used to
be `AudioSettings::manual_node_binary` in the routed settings); with no app id the
pick is session-only.

## Where a write goes, and when

- **Every panel** -> `EnqueueRoutedWrite(settings)` -> merged per leaf setting against
  the mirror (see [The routed-write merge](#the-routed-write-merge-2026-09-06)) ->
  the session profile's file, queued on the coalescing background writer (50 ms
  quiet, 500 ms cap, per-path last-wins); `overlay` is ignored. For an inheriting game profile the diff is
  computed at enqueue time against a cached copy of the parent's resolved sections
  (`s_oSessionParentSections`), so a slider tick never reads the parent's file.
- **Appearance** -> `EnqueueGlobalWrite` / `EnqueueOverlayWrite` /
  `EnqueueGeometryWrite` -> `global.json`, always. The pointers are taken from the
  in-memory mirror on every global write, so a panel's stale copy of `Settings` can
  never overwrite them.
- **The CRUD and `ResetKeyToInherited`** write synchronously (a button press followed
  by a directory re-read, the 2026-09-05 "restart to see a new profile" lesson) and
  **discard any queued write for the same file first** -- the synchronous write was
  computed from the mirror and is the newer of the two; the queued one landing later
  would undo it (`WriteProfileNow()`, `ConfigWriter::Discard()`).
- **`ConfigWriter`'s thread member is declared last.** The thread starts in the constructor's
  initialiser and uses every other member, so members are constructed in declaration order
  and the thread must come after all of them. `Why:` declared first, it could read an
  unconstructed mutex and queue on the first settings write of a process, a rare crash.
- **The mirror** (`s_Written`, per profile name) is what this process last queued or
  wrote for each profile: `ResolvedSettings()`, `OverriddenKeys()`, the CRUD and the
  diff base all read it before the disk, so nothing in the process is ever behind a
  queued write.

## Command line and console

```
gamescope --profile <name> [flags] -- game
GS_RITZ_PROFILE=<name> gamescope -- game     # the flag wins if both are set
gamescopectl ritz_profile <name>             # live switch, same code path
```

Selects `<name>` **for this session only**: the assignment on disk is untouched, the
next flagless launch is back on it. Any profile, even another game's. Edits during the
session go into `<name>`. A name that does not exist is **created empty** -- schema
version and metadata, no settings at all, so every key falls back to its compiled-in
default -- with a toast (`Created empty profile 'Tourney'`); a name that sanitizes to
nothing is refused with a toast. `main.cpp` pre-scans `argv` for `--profile`/`--profile=`
(stopping at `--`) before `apply_ritz_config_to_startup_state()`, for the same reason
`-w`/`-h`/`-r` win over `nested_width`; `ritz_use_session_profile()` is the one path
behind the flag, the env var and the `ritz_profile` ConCommand (a later hotkey binds to
it). `--ritz-dump-config` prints `resolved_app_id`, `session_profile`, `kind`,
`inherits`, `source` (which rule chose it), `launch_option` and the resolved settings.

`Why session-only, and why create a missing name:` section 4 of the concept doc -- a
launch option that silently changed the next flagless launch is hidden state, and a
typo that fell back to the shared profile would send the session's edits into the
wrong file.

`Why an EMPTY profile (2026-09-17):` naming a profile on the command line is a
deliberate fresh start, and the user asked for exactly that -- *"if Gamescope Ritz is
invoked with the profile argument and the given profile doesn't exist yet, we should
just create it without any presets, just an empty profile."* Seeding it made a
brand-new profile arrive looking already configured, with no way to tell which values
the user had set in it from which ones it had inherited at birth. An absent key is a
fully supported file shape -- `JGetInt`/`JGetBool` take a compiled-in default, which is
how `zoom.fade_ms` could be added without a schema bump -- so the file really is just
`{ "kind", "name", "schema_version" }`.

*History:* until 2026-09-17 the missing name was created as a general profile **copied
from what the session would otherwise have used** (`ResolveAssignedProfile()`, i.e. the
game's selected profile, else `last_general`, else `Default`), and the toast named the
source (`Created profile 'Tourney' from '252490'`). Only the seeding changed; the
override is still session-only, still becomes the session profile, still carries the
`Casual (launch)` badge, and the file is still written immediately.

## Migration (schema 2 -> 3)

Runs once, the first time anything reads a `global.json` whose `schema_version` is
below 3 (`EnsureMigrated()` -> `MigrateV2ToV3()`, file-level because it creates files).
Every profile file is written **first** and `global.json` **last**, so an interruption
leaves a schema-2 `global.json` that simply re-runs it; every step is idempotent (an
identical `Default` is found, not duplicated; a game profile already bound to its app
id is kept). The user's real config has no backup, which is why.

| Old | New |
|---|---|
| `global.json` per-layer sections | general profile `Default` -- unless an existing general profile has identical sections (canonicalised), which is used instead; a different profile already named `Default` keeps its name and the old values go to `Default 2` |
| `global.json` `overlay` | stays in `global.json` |
| `active_profile`, if it names an existing general profile | `last_general`; else `last_general` = the Default from row 1 |
| `profiles/*.json` | unchanged on disk; they read as general profiles (no `kind` key) and gain the metadata on their next write |
| `games/<AppId>.json` | game profile named `<AppId>` (or `Game <AppId>` if that name is a different profile), `app_id` = `<AppId>`, `inherits` = its `last_applied_profile` if that is an existing general profile, else the Default; sections stored as the diff against the parent |
| `games/<AppId>.json` with `override_global: true` | `games.<AppId>.selected` = that profile |
| `games/<AppId>.json` with `override_global: false` | profile created, **not** selected (the values were deliberately kept, DECISIONS #19) |
| `games/<AppId>.json` `audio.manual_node_binary` | `games.<AppId>.audio_node` |
| `global.json` `audio.manual_node_binary` | dropped -- no game to bind it to |
| `last_applied_profile`, `auto_save_profile` | dropped |
| the `games/` directory | **left in place, unread** -- the user's rule: never delete a config automatically |

A fresh install (no `global.json`) and a schema-3 file are left alone; reading never
writes. A `schema_version` newer than the build still falls back to defaults and logs,
as `ParseConfigFile()` always did. The 1 -> 2 vibrancy step runs first on the old
file, so a schema-1 config migrates through both.

Verified headless (2026-09-06): on CS2 (`STEAM_COMPAT_APP_ID=730`, game profile inheriting A)
an edit lands in `CS2.json` as a diff and survives another area's edit; clicking B
changes the sharpness row, the crosshair rows **and the crosshair pixels on screen**
(red/short -> blue/long, sampled at the game's centre) before any other area draws;
an edit then lands in `B.json` only; clicking CS2 and A brings each one's values
back; the same under `--profile B` and with `SteamAppId=730`. Earlier the same day
(an end-to-end script, 25 checks): an old-schema config with a global, a profile and a `games/` file migrates as
the table says; an `overlay_e2_set` edit lands in the selected game profile as a diff;
`--profile Tourney` creates it from the game's profile and leaves the assignment alone;
`GS_RITZ_PROFILE` selects; `ritz_profile` switches live; the next flagless launch is
back on the assignment.

## What v1 had, and where it went (history)

v1 (2026-09-05, `superdoc/planning/DECISIONS.md` #19/#20) had `global.json` as the
shared settings, `games/<AppId>.json` as a full per-game snapshot switched by **Use
separate settings for this game**, profiles as named copies that did nothing until
**Use** copied them in (with a one-step in-memory backup and **Restore previous
settings**), an **active profile** breadcrumb with a dirty count, an opt-in
**Auto-save to profile** fan-out, and `--profile` as Use-at-launch. All of it went
with the model: a profile is the live file now, so there is nothing to apply, back
up, fan out to, or count drift against; auto-save is simply how it works. The
per-game snapshot's surviving rule -- never delete a config automatically -- is kept
by the migration leaving `games/` alone and by Delete being the only destructive
action.

## History

- **Profile** (glossary detail): **Profile** — the settings file being edited (`~/.config/gamescope-ritz/profiles/<Name>.json`); every change is saved into it at once. **General** (`Comp`, `Casual`) or **game** (bound to one app id, listed as `[Game] Rust`); Profiles v2, 2026-09-06 — see `superdoc/features/profiles.md`, which also keeps the v1 history (the copy-and-Use model, per-game snapshots, active profile, auto-save).
- **Inherits** (glossary detail): **Inherits** — a game profile's link to one general profile: it stores only the values that differ (`ponytail:` a value set equal to the parent's reads as inherited) and follows the parent live for the rest. Two levels, no chains; a parent with children cannot become a game profile; deleting a parent bakes its children.
- **Selected profile** (glossary detail): **Selected profile** — the outlined line in the Profiles list (`profiles.list`, the **Shell**'s Setup > Profiles area); clicking a line (Enter while hovering, or Left/Right on the band) loads it *and* is the assignment the current game remembers (`games.<AppId>.selected`), while a general pick also becomes `last_general`, what a never-seen game starts on. There is no load or save button: selecting is loading, and every edit is saved as it happens.
- **Session profile** (glossary detail): **Session profile** — the profile this session edits (`config::SessionProfile()`): the `--profile <name>` / `GS_RITZ_PROFILE` / `ritz_profile` override if given (session-only, and **created EMPTY when missing** — schema version and metadata only, so every setting is its compiled-in default; naming a profile at launch is a deliberate fresh start, and seeding it from another profile made it arrive looking already configured. Until 2026-09-17 a missing one was instead created from what the session would have used), else the selected profile, else `last_general`, else `Default`. Shown as every area's header badge (`[Game] Rust`, or `Casual (launch)` under an override; Appearance alone keeps `global only`) and as the Profiles area's Status row. While it is a game profile with a parent, every row of every area is *inherited* (nothing drawn) or *overridden* (a small accent dot after the label; the Inspector offers **Reset to inherited**).
- **App id** (glossary detail): **App id** — a game profile's identity key (`ProfileMeta::app_id`, the `games.<AppId>` map key in `global.json`), resolved once at startup by `config::ResolveAppId()` (`src/Config/AppId.h`). An **opaque string, not necessarily a Steam app id** (2026-09-15, "Make it fully compatible with string based IDs ... for setting the ID manually"): the one rule it is held to everywhere it crosses from UI into config is `SanitizeAppId()` — trim whitespace, reject empty, reject `/`, `\`, or a control character, accept everything else, digits included. Resolution order: the `RITZ_GS_APPID` env var override (always wins when set; renamed 2026-09-15 from `GS_RITZ_APPID`, which is still accepted as a fallback for one release, with one warning logged when only the old name is set), then `STEAM_COMPAT_APP_ID`, then a nonzero `SteamAppId`, then the basename of `STEAM_COMPAT_DATA_PATH`. See `superdoc/features/profiles.md`'s "App id" section.
