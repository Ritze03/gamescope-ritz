# Force-quit game

**2026-12-15.** The keybind action `force_quit` (default `Ctrl+Alt+Shift+Q`) closes the hosted game
when its chord is **held**: half a second in which nothing shows, then a message whose line fills for
three seconds, 3.5 s in all (until 2026-12-26: two seconds without a word). Code: `src/Overlay/ForceQuit.{h,cpp}`; the chord is
a **held action** ([keybinds.md](keybinds.md)), rebindable in Keybinds > In-game hotkeys. Tests:
`tests/test_process.cpp` (`[forcequit]`: hold gate, message, descendant walk), `tests/test_keybinds.cpp`.

*Why:* a frozen game in nested mode is hard to kill from inside the session.

## Behaviour

- Chord down: a worker thread waits, and does the closing itself. Chord broken before `kHoldMs`
  (`kQuietMs` 500 + `kFillMs` 3000): nothing happens. `Why a hold:` the chord is four keys, but a tap or
  a stuck modifier must still never be able to kill a game. `Why its own thread:` a picture that cannot
  be drawn must not keep a frozen game alive.
- The message (`DrawForceQuit()` in `Notifications.cpp`): after `kQuietMs` "Closing the game", the keys to
  keep holding, and a line that fills evenly. Letting go runs the line back in 0.2 s and takes the message
  away. `Why the half second:` pressed by accident, it should not alarm anybody. It is no toast: neither
  "muted" nor the messages' opacity reaches it, because it is a safety notice; it stands in the upper
  middle, over game and menu. It asks for its own frames, the first one from the worker, so it also moves
  over a game that hangs.
- One truth for both: `forcequit::HoldGate`, free of clocks and threads for testing. `Poll()` is the
  action, `At()` the message's line, out of the same press and the same clock, so the line is full at the
  moment the action runs.
- On fire: the message stays while the game quits, SIGTERM to every **descendant**
  of the launched wrapper, wait `kGraceMs` (1500 ms), then SIGKILL to whatever is still alive.
  `Why SIGKILL after a grace:` a frozen game ignores SIGTERM.
- *Which pids:* `ForceQuit_SetGamePid()` takes the pid `SpawnProcessInWatchdog()` returned, i.e. the
  `gamescopereaper` wrapper (also what the audio code targets). Its descendants are the game's whole
  tree: the reaper is a subreaper, so orphaned Proton/Wine children are still below it. Under
  Steam that tree includes the Steam reaper and the game. Never gamescope's own pid.
  `Why not kill the wrapper too:` it exits on its own once its game is gone, which is the existing
  path that shuts gamescope down (`cv_shutdown_on_primary_child_death`); that behaviour is unchanged.
  The first descendant list is kept for the SIGKILL pass, since survivors of an exited wrapper are
  re-parented and a second walk would miss them.
- Nothing is done, and no message comes, when gamescope launched no game (no pid).
