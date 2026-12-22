# Mouse motion log (`ritz_mouse_log`)

A troubleshooting aid with no UI: no overlay row, no profile setting, no keybind. One console
command writes one text line per relative mouse motion sent to the game, per real game frame
received and per paint, all on the same clock, to a file.

## What it is for

[Mouse warp](frame-generation-mouse-warp.md) turns the generated picture by the mouse's movement.
This is a recording to check offline how well mouse motion predicts a game's camera, how large the
input-to-picture lag is, and to fit counts to camera angle.

Why a console command and nothing else: it is off by default and other modes must feel as before.
When off, each hook costs one relaxed atomic load (`mouselog::On()`) and nothing else.

## The command

```
gamescopectl ritz_mouse_log            # 60 seconds
gamescopectl ritz_mouse_log <seconds>  # 1..3600
gamescopectl ritz_mouse_log 0          # stop now
```

A start while a log runs is refused with a log line. The log ends by itself after the time (checked
at a write, which is enough: a log with no events has nothing to cut). Why a limit: a forgotten
log at an 8000 Hz mouse is about 0.5 MB/s. The command (`src/MouseLog.cpp`) opens/closes the file
under the mutex; the full path is logged at info level on start, the counts on stop.

File: `${XDG_CACHE_HOME:-$HOME/.cache}/gamescope-ritz/mouse-log/<YYYYMMDD-HHMMSS>.txt` (parents
are created; a second start in the same second gets `-1`, `-2` ...). The cache-root helper is a
ten-line copy of the capture's (that one is private to `FrameGenCaptureSession.cpp`; not worth
exporting).

## The format (version 1, agreed with the library's maintainers)

Plain text, one record per line, fields separated by one space, all times CLOCK_MONOTONIC ns
unless said otherwise. Deltas are `%.6f`; `locked` and `cursor_image` are 0 or 1.

```
# gamescope-ritz mouse log, format 1
# clock CLOCK_MONOTONIC ns
# start_monotonic_ns <ns>
# start_realtime_ns <ns>            (CLOCK_REALTIME at the same moment, to line the file up with a video recording)
# game <width>x<height>             (g_nNestedWidth x g_nNestedHeight)
# refresh_mhz <nested> <output>     (g_nNestedRefresh, g_nOutputRefresh)
# mouse_sensitivity <g_mouseSensitivity>
# m <t_ns> <in_dx> <in_dy> <out_dx> <out_dy> <locked> <cursor_image> <hw_time_us>
# f <arrival_ns> <commit_id> <received_ns>
# p <t_ns> <commit_id> <present_target_ns>
m 123456789012 3.000000 -1.000000 3.000000 -1.000000 1 0 123456789
f 123456999999 4711 123456900000
p 123457000000 4711 123457100000
# end time m=<count> f=<count> p=<count>
```

The `end` reason is `time`, `stopped` or `error` (a failed write). Only the writer of these lines
is `src/MouseLog.{h,cpp}`; the formatting is inline in the header and unit tested.

### `m`: one line per relative motion that reaches the game

Written in `wlserver_mousemotion()` (`src/wlserver.cpp`) right before
`wlserver_perform_rel_pointer_motion()`, i.e. exactly the events the game is sent a
`zwp_relative_pointer_v1.relative_motion` for.

- `t_ns`: when gamescope received the event (taken at the top of the function).
- `in_dx in_dy`: the values as passed in, before `--mouse-sensitivity`.
- `out_dx out_dy`: what the game is sent. They differ from "in" by `--mouse-sensitivity`, True
  Sens ([true-sens](true-sens.md)), Zoom's "match mouse speed" ([zoom](zoom.md)) and True Sens'
  whole-count carry.
- `locked` = `wlserver_pointer_is_locked()`, `cursor_image` = `wlserver.bCursorHasImage`
  (hidden cursor = `!cursor_image || locked`, see [cursor-pipeline](cursor-pipeline.md)).
- `hw_time_us`: the event's own time from the host compositor / device, in microseconds; its clock
  is the sender's (usually, not guaranteed, CLOCK_MONOTONIC). 0 where the source has none. Carried
  as the optional last parameter `ulHwTimeUs = 0` of `wlserver_mousemotion()`; `time` (a fake
  counter for most sources) is untouched.

Events captured by the settings overlay (Shell / Launcher) are **not** logged: the game gets
nothing from them.

What "in" is, per backend:

| source | "in" | `hw_time_us` |
|---|---|---|
| nested Wayland (`WaylandBackend.cpp`) | the host's unaccelerated `zwp_relative_pointer_v1` deltas. Delivered only while gamescope's own pointer is locked on the host and it has keyboard focus; with a visible cursor, motion arrives as absolute positions on another path and produces no `m` lines | the protocol's 64-bit time (`utime_hi:lo`) |
| wlroots backend (`wlserver_handle_pointer_motion`) | `unaccel_dx / unaccel_dy` | `time_msec * 1000` |
| `LibInputHandler.cpp` | libinput's accelerated `get_dx()` / `get_dy()` | `libinput_event_pointer_get_time_usec()` |
| SDL | `xrel / yrel` | 0 |
| OpenVR, `InputEmulation.cpp`, `ime.cpp`, trackpad, `wlserver_debug_mouse_motion` | as given | 0 |

### `f`: one line per real frame of the focused game window

Written in `handle_done_commit()` (`src/steamcompmgr.cpp`), next to `FrameGen_OnArrival()`, under
the same condition: the commit belongs to the focused window of the connector the user is looking
at, is not a streaming client, and is its newest done commit. The only difference: the `f` line
does not need `s_FrameGen.bActive`, so it is written with frame generation and motion blur **off**
too. `FrameGen_OnArrival()`'s own gate is unchanged. `arrival_ns` = `commit_t::present_time` (the
acquire fence signalled), `received_ns` = `commit_t::ulReceivedNs` (the commit request reached
gamescope), `commit_id` = `commit_t::commitID`.

### `p`: one line per paint of the focused connector

Written in the main loop right after `FrameGen_PrePaint()` returned "paint" (a cadence skip paints
nothing and writes no line). `t_ns` = now; `commit_id` = the newest real frame the paint is built
from (`window_last_done_commit_id` of the focus window, 0 when layer 0 is not a plain game frame:
fade, Steam UI, streaming client, no commit yet); `present_target_ns` = the predicted show time
the pacer gets as `in.presentNs`. Both come from two static helpers (`FrameGen_Layer0Id`,
`FrameGen_PresentTarget`) that `FrameGen_PrePaint()` itself now uses too (the existing code moved
unchanged), so the logged value is the pacer's value. One difference: the helper is evaluated a
few microseconds after the pacer's `now`, which only matters in the "fall back to now" branch.

## Threads, and the known ceiling

`m` is written on the input side with the wlserver lock held; `f` and `p` on the steamcompmgr
thread. One `std::mutex` around the `FILE*` makes every line whole and keeps close from racing a
write; stdio gets a 1 MiB buffer so the input path rarely touches the disk. Ceiling: a disk
stall would stall the input path; the answer then is a writer thread (marked `ponytail:` in the
code), not needed until a stall shows in the log's own timing.

## Using it with `ritz_fg_capture`

They share no state and can run at the same time. The `commit_id` of an `f` line is the
`commitID` handed to `Pacer::OnArrival()`, and `ritz_fg_capture` records the same pacer ids
(`prevId`, `currId`, `newestId`, and `id<commit id>_real.bgra`, see
[frame-generation-capture](frame-generation-capture.md)), so a real frame in the capture matches
the `f` line with that id. The capture only runs while frame generation or motion blur is on; the
mouse log does not care.

```
gamescopectl ritz_mouse_log 120
gamescopectl ritz_fg_capture
```

## Test

`tests/test_mouse_log.cpp` (tag `[mouse_log]`): the exact text of one `m`, `f` and `p` line and
the seconds argument (default 60, 0, 1..3600, rejects the rest).

## Not checked yet

Built and unit tested only; no gamescope process has written a file. Unverified: the header values,
the `m` / `f` / `p` lines of a real session, the per-backend "in" and `hw_time_us` values, the
time-limit stop, the `f` line with frame generation off, a refused second start. Live check: start a
log, run `gamescopectl wlserver_debug_mouse_motion "5 0 20"`, expect 20 `m` lines plus `f` / `p`
lines.
