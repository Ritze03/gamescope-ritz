# Force-quit game

**2026-12-15.** The keybind action `force_quit` (default `Ctrl+Alt+Shift+Q`) closes the hosted game
when its chord is **held about two seconds**. Code: `src/Overlay/ForceQuit.{h,cpp}`; the chord is
a **held action** ([keybinds.md](keybinds.md)), rebindable in Keybinds > In-game hotkeys. Tests:
`tests/test_process.cpp` (`[forcequit]`: hold gate, descendant walk), `tests/test_keybinds.cpp`.

*Why:* a frozen game in nested mode is hard to kill from inside the session.

## Behaviour

- Chord down: a worker thread waits. Chord broken before `kHoldMs` (2000 ms): nothing happens.
  `Why a hold:` the chord is four keys, but a tap or a stuck modifier must still never be able to
  kill a game. The decision is `forcequit::HoldGate`, free of clocks and threads for testing.
- On fire: a toast "Force-quitting game" (shown from `ForceQuit_Tick()` on the steamcompmgr
  thread, because the notification queue is single-threaded), then SIGTERM to every **descendant**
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
- Nothing is done when gamescope launched no game (no pid).
