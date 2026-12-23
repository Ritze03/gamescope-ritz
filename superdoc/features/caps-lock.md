# Caps Lock behavior — `system.caps_lock`

A dropdown in [System](system-general.md), group Keyboard: **Normal** (default, `normal`),
**Sync with system** (`sync`), **Disable state toggle** (`disabled`). A normal per-profile
field, `config::SystemSettings::caps_lock`; unknown strings load as `normal`. Applies live.

`Why:` the user's requests: *"add "Disable Capslock", which should still let the capslock
key get through to games and such, but never switch to the writing big behavior"*, then
*"Add a sync option and a disable option!"* and *"a dropdown for capslock behavior with
"Sync with system" and "Disable state toggle""*.

Code: `src/CapsLock.{h,cpp}` (no compositor in it; `tests/test_caps_lock.cpp`), the
"Caps Lock behavior" block in `src/wlserver.cpp`, the row in `src/Overlay/PanelSystem.cpp`.

## The three values

- **Normal** — the layout's keymap, nothing else done.
- **Disable state toggle** — a second keymap in which nothing can lock the Lock modifier.
  Keycode and keysym are unchanged, so games can bind the key; a layout remap
  (`caps:escape`, `ctrl:nocaps`) stays. The LED stays off.
- **Sync with system** — the same no-lock keymap, and the host desktop's Caps Lock is the
  only thing that sets the locked modifier. One direction only: nothing inside can set the
  host's, but a key press in the window toggles the host's, which comes back to us.

## How it works

- **The keymap.** `StripCapsLockActions()` takes the Lock modifier out of every
  `LockMods`/`LatchMods`/`SetMods` action in the keymap's text, both the `interpret` blocks
  and per-key `actions[...]`. The `modifier_map` stays. *Why not `caps:none`:* it replaces
  the keysym with `VoidSymbol`. *Why the keymap and not the modifier mask:* Xwayland runs
  its own XKB on the keymap it is given (up to 24.1; see the next item for 26.1).
  If the second keymap does not compile, the error is logged and the normal one is used.
- **Modifiers event after a key.** `wlserver_key()` sends the client a modifiers event
  whenever a key changed them (depressed = 0 while the overlay has the keyboard). `Why:`
  Xwayland 26.1 no longer derives modifiers from the keys; with only key events, Shift, AltGr
  and Caps Lock did nothing in any nested game (2026-12-23). Older versions accept it too:
  it is what `wlr_keyboard_notify_key()` does on DRM.
- **Why Sync uses it too.** One Caps Lock press reaches us twice, as a key (which would
  toggle Xwayland's state) and as a host report. With the no-lock keymap the key toggles
  nothing, so there is no double toggle and no flicker.
- **The host's state.** Wayland: `wl_keyboard.modifiers` locked mods against the host
  keymap's Caps mask (sent after focus too). SDL: `SDL_GetModState()` on focus gain and on
  every key. The last report is remembered, so switching to Sync is right at once. A host
  that remaps the key never reports it on, and we follow that.
- **Applying** (`wlserver_apply_caps_lock()`). A mode change wakes the wlserver thread
  through an eventfd, so any thread may set it; a host report takes the lock itself. A new
  keymap restarts `xkb_state`: held keys are pressed into it again by wlroots, Num Lock and
  the layout group are put back, and a modifiers event is sent, without which Xwayland
  keeps the old lock. Switching to Disable turns Caps Lock off, to Normal keeps it.
- **IME typing** clears the locked modifiers to type a character; while syncing they are
  put back after it (`src/ime.cpp`).

## Limits

- **The host keeps its own Caps Lock and LED.** With Disable state toggle the desktop still
  toggles when you press the key in gamescope's window; only the inside ignores it.
- **Sync needs a host.** Embedded (DRM), headless and OpenVR have none, so Sync behaves as
  Normal there. The same until a nested host has reported once.
- **Only the Lock modifier.** `caps:shiftlock` turns the key into Shift Lock, which locks
  Shift, not Lock; that is left as configured.

## Verification

The unit tests check the keymap with xkbcommon. The Xwayland side (Lock state, keysym,
typed letter, focus change, live switching) was checked on 2026-12-22 against a private
rootful Xwayland under a throwaway headless compositor. Not checked: a live gamescope
session, the SDL backend, real keyboards on DRM.
