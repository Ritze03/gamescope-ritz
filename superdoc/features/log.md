# Log — `system.log`

The **Log** area of the **Shell** (the settings overlay): what gamescope and the game printed this session. It sits in
the OTHER rail group and hands a list of lines to the Shell's content body, which draws and scrolls them. Its
sibling is [about.md](about.md); both were one page until 2026-11-07 (text moved verbatim).


Code: `src/Overlay/PanelLog.cpp` (the area), `src/Overlay/LogCapture.{h,cpp}` (capture, no
ImGui). Not to be confused with the *Diagnostics* group inside this area (the buffer's
facts) or the separate Diagnostics area (checks of the setup around gamescope; see
[diagnostics.md](diagnostics.md)).

## How it works

- **Two sources, two rings.** `LogCapture::InitGamescopeCapture()` registers one global
  `LogScope` listener (`LogScope::AddGlobalLoggingListener`, `src/log.hpp`), so every `log()`
  call in the process lands in the gamescope ring. `StartGameCapture()` feeds the game ring
  from the launched game's stdout and stderr. Both rings are bounded (`kMaxLines`, 4000
  lines each; the oldest line is dropped), guarded by a mutex, and carry a `generation`
  counter that bumps per line.
- **Startup wiring.** `steamcompmgr.cpp` calls `InitGamescopeCapture()` early, before the
  overlay's first frame, so nothing logged at startup is missed; it calls
  `StartGameCapture()` only when a primary child command exists, right before
  `SpawnProcessInWatchdog`.
- **How the game's output is captured.** The game inherits gamescope's own stdout/stderr, so
  there is no tap to listen on. `StartGameCapture()` creates a pipe per stream and returns a
  preamble (`dup2` the write ends onto fds 1/2 in the forked child), the extra fds
  `SpawnProcess` must keep open, and `fnCloseParentWriteEnds`, which the caller must run
  right after the spawn. Without that last step gamescope's own copies of the write ends keep
  the pipes open and the reader threads never see EOF when the game exits. One detached
  reader thread per stream splits on newlines and pushes lines. If pipe creation fails,
  `bOk` is false, the game is spawned without capture, and the area says "not capturing".
  *Why:* a reader thread that always drains also keeps the game from ever blocking on a full
  pipe.
- **The reader relays what it reads.** Every chunk is written verbatim to gamescope's own
  stdout/stderr before it is buffered. *Why:* people who redirect gamescope's output kept
  seeing the game's output when it was inherited; routing it through a pipe must not remove
  that, and a stalled terminal must never stop the buffering.
- **One sequence for both rings.** Each `Line` is stamped at `Push()` time with a global
  atomic `ulSeq` (shared by both rings) and a wall-clock `ulRealtimeMs`. `LogStore`
  merges the two filtered streams by `ulSeq`, so a game line and the
  gamescope line that caused it stay adjacent. *Why:* appending one ring after the other put
  related lines thousands of rows apart; timestamps alone can tie within a millisecond, a
  sequence cannot. Stamping at push time is required because the ring evicts lines and the
  merge happens out of order.
- **Only what is new is added.** `LogStore` (`src/Overlay/LogStore.h`, no ImGui,
  `tests/test_log_store.cpp`) holds both streams and the one filtered list. `LogRing::Since()` hands out
  only the lines after the generation the store has; they are cleaned of colour codes once, counted by
  severity and appended, and what a ring dropped is taken out in front. Only a changed filter builds the
  list anew. Two threads can store their lines the other way round, so the end is merged, not just
  appended. The Shell gets the list by reference with a version (`Area::LiveContent`). A steady stream is
  taken in 30 times a second; the glide of the list hides the steps.
  Measured offline, 1500 lines a second with 8000 held, share of one core: 0.13 to 0.2 % (copying and
  sorting everything each time: 1.8 %). Live, the whole program at 1920x1080: about 5 % with the page open,
  0 % with the log still, with another page or with the menu closed. Measure later than 10 s after a start:
  with an empty driver cache, as in the test kit, the `gamescope-shdr` thread compiles shaders until then and
  takes a whole core (a reading of 106 % was that).
- **Severity of game lines.** Raw process output has no priority, so stdout is tagged
  `LOG_INFO` and stderr `LOG_ERROR` purely so the existing colouring and severity filter
  work. This means a game that prints normal messages on stderr shows them as errors.

The line under the page's name counts the errors and warnings held in both buffers, whatever the filters show;
with none it says "Nothing unusual in this session".

## Using it

- **Filter group** (rows live in the Inspector, `RowsInInspector()`, so the sheet is the log
  itself): *Sources* (chip bank: gamescope, game), *Severity* (error, warn, info, debug),
  *Text filter* (substring of the text as shown, case-sensitive), *Auto-scroll* (`FollowsTail`, see below). Hidden lines
  are still captured; widening a filter brings them back.
- **Diagnostics group**: *Buffer* facts (lines held, error count, per-ring counts, how many
  are shown).
- **A line's text is shown without colour codes** (`LogPlain()`), as it is copied.
- **Over a still game** nothing asks for a frame, so a page that shows the log arms
  `LogCapture::WakeOnNextLine()` in every frame it draws: the next line forces one repaint.
- **Small window or large UI scale**: where the chips and the Auto-scroll switch do not fit one row,
  the switch and Copy all change places. A selected line does not open the right column over the list
  there (it would cover what is being picked).
- **Copy all** (`log.copy`) sends every line the filters show, **Copy** and Ctrl+C the selected ones:
  `12:34:56.789 warn xwm: text`, one per line, whole even where the row cuts it off, without the
  colour codes of a terminal (`LogCopyText()`). Both go through `controls::ClipboardWrite()` =
  `gamescope_post_selection()`, i.e. to the compositor's clipboard and, nested, the host's.
  "Copied N lines" stands above the list for two seconds; with Clipboard sync off it says so, and the
  right column has the Export page's sentence.
  See [clipboard-sync.md](clipboard-sync.md). *Why not `ImGui::SetClipboardText`:* with no
  clipboard callback wired for the overlay's context it wrote to a buffer nothing outside the
  process could read.
- **Filter state is deliberately not persisted** (statics in `PanelLog.cpp`, no config key):
  a filter that survived a restart would hide a later session's lines for a reason nobody
  remembers setting.

## Selecting lines

`LogSelection` (`src/Overlay/LogSelection.h`, no ImGui, `tests/test_log_selection.cpp`); mouse and list in
`DrawLog()`, keys in `LogKeys()` (both `src/Overlay/UI/ShellList.cpp`).

| Input | Does |
|---|---|
| Click | selects one line; on the empty ground below the lines: none |
| Ctrl+click | adds or removes one |
| Shift+click | from the anchor (the last line pressed without Shift) to here; with Ctrl it adds the range |
| Press and drag | a range, back again when dragged back. With Ctrl it adds, or removes if it began on a selected line |
| ... beyond the list | the list scrolls by itself, also under a pointer that stands still, faster the further out (`LogDragSpeed()`). It begins 0.4 rows inside: a menu at the screen's edge has no room outside. Outside gamescope's own window it goes on: while a button is held the overlay takes the host's pointer out there too (`SettingsOverlay_IsSaneDraggedCoord()`) |
| Ctrl+A, Ctrl+C | all lines the filters show; copy. In a text field both belong to the field |
| Shift+Up, Down, Page Up, Page Down, Home, End | moves the range's end |
| Page Up, Page Down, Home, End | scroll |
| Esc | clears the selection; the next one closes the menu |

- A line is known by its `ulSeq`, not by its place: new lines, evicted ones and other filters leave the
  selection where it was. Selected lines a filter hides stay selected, are **not** copied, and the count
  says so. Lines the buffer dropped are forgotten (`Forget()`).
- With one line selected the right column shows it whole; with several, how many of each level.
- The whole list is one item to press. `Why:` with one per row a drag ended when its first row
  scrolled out of view and was no longer submitted.

## Following new lines

- `s_Log.bFollow`: did a hand (wheel, bar, keys, drag) last leave the list at its very end. Up pauses, the
  end goes on; the stored switch never changes. While something is selected or dragged it waits, and
  goes on afterwards.
- New lines glide in (`LogFollow()`): the menu's scrolling, faster the further behind and never more
  than one view behind, so a flood cannot leave it back. Reduced and Off jump. Opening the page or the
  menu starts at the end without a movement.
- What stands in view stays there when old lines drop out above it (`LogLines()` shifts the position
  with them). `Why:` with a full buffer every new line moved the text one row, also while reading.
- The lines move by less than a pixel while they move and stand on whole ones (`Scroll::Pos()`, `kit::Slide`).

## Related links

- [diagnostics.md](diagnostics.md), [clipboard-sync.md](clipboard-sync.md)
- [about.md](about.md) — the other read-only text area, About
- [system-general.md](system-general.md), [appearance.md](appearance.md) — the SETTINGS-group areas

