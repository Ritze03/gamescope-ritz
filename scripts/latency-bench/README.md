# latency-bench: input-to-display delay of gamescope builds

Measures how long a mouse movement takes to show on screen with a gamescope build in between,
compares builds and settings, and runs hidden: no window on the desktop, no real input device, no
audio, its own config and runtime directories. Recorded results and what they are worth:
`superdoc/planning/low-latency-measurements.md`.

## Pieces

- `host.c`: a small host compositor on wlroots' headless backend. It keeps an exact refresh grid,
  latches the newest picture shortly before each grid point, reports presentation feedback,
  injects relative pointer motion at random phases and reads the client's marker back.
- `client.c`: the "game" (SDL2 + OpenGL, hidden locked pointer, next to free on the GPU unless
  `--gpu-load` asks for more). It shows the number of motion events received as a row of black and
  white cells (`marker.h`).
- `bench.py`: builds the two, runs the cases, prints a table and writes `results.jsonl`.

Times per motion event, one clock (`CLOCK_MONOTONIC`): t0 injected by the host, t1 received by the
client, t2 client presents the first frame showing it, t3 the picture showing it is committed to
the host, t4 it is shown (the host's grid point). Columns: total = t4-t0, input = t1-t0,
game = t2-t1, display = t4-t2 = commit (t3-t2) + host (t4-t3). "first blend" is t0 to the first
picture that shows any trace of the new frame (differs from total only with frame generation or
motion blur).

## Needs

Linux with a GPU render node; a C compiler; development files of wlroots 0.20 (or 0.19), wayland,
xkbcommon, libdrm, SDL2 and OpenGL; Python 3; built gamescope binaries (their `gamescopectl`
beside them).

## Use

```sh
scripts/gentle-build.sh --target src/gamescope --target src/gamescopectl
export TMPDIR="$HOME/tmp"          # where the private runtime directories go; keep it short
python3 scripts/latency-bench/bench.py \
    --build ours=build-agent/src/gamescope \
    --build vanilla=/path/to/upstream/build/src/gamescope \
    --set baseline --set overlay --repeats 3 --out latency-bench-out
python3 scripts/latency-bench/bench.py --report --out latency-bench-out   # table only
```

- `--set`: `baseline`, `overlay`, `features`, `rates`, `refresh` (repeatable). Cases of a build
  that was not given are skipped. A case takes about 15 s.
- `--run LABEL:CONFIG[:HZ[:FPS]]`: one case, e.g. `--run ours:fg-ll:144:100`; FPS `0` = uncapped,
  `fifo` = vsync. `host:floor` is the client without gamescope. Configurations are in `CONFIGS`
  at the top of `bench.py`.
- Comparing two builds of gamescope-ritz: give them two labels and use `--run`, e.g.
  `--build ours=A --build new=B --run ours:default --run new:default`.
- `--gpu-load MS`: every client frame costs that much GPU time (full-screen shader passes, their
  number steered by a timer query, then painted over). E.g. 4 at 200 fps keeps the GPU about 80 %
  busy, which is what makes gamescope's own general-queue work wait behind the game.
  `results.jsonl` has the cost reached (`client_load_ms`).
- `--gpu-hog MS`: the load comes from a second, offscreen process instead, `MS` of GPU time every
  5 ms, while the game stays light. `Why:` with `--gpu-load` in the game itself the composite
  already waits behind the game (seen with an implicit-sync OpenGL client), which hides what
  gamescope's own general-queue work (the HUD draw) adds. `hog.log` shows the cost reached.
- `--samples`, `--size`, `--latch-us` (how long before a refresh the host takes the picture),
  `--settle`, `--env KEY=VALUE`, `--convar 'NAME VALUE'` (sent through `gamescopectl` once
  running; `--convar 'vblank_debug 1'` makes an upstream build log its wake-up lead).

## Behaviour

- Before each run it waits until no compiler or build tool is running, and repeats a run that
  overlapped one. Load average and GPU load are stored with every result.
- `results.jsonl` holds more than the table: `composite_pct`, `lead_ms`, `draw_ms` (from the
  build's own log, where it says; over all `status:` intervals also `lead_med_ms`, `lead_max_ms`,
  `draw_max_med_ms`, `draw_max_ms`, `ready` = commits already finished at import per second: all,
  in a timer pass, taken as done only later, and `overlay` = overlay draws per second and paints
  that showed an older overlay picture), and the host's `refreshes`, `commits`, `latches` and `unready`
  (refreshes at which the newest picture's GPU work was not finished).
- `--latch-us` decides a lot: a build that commits later than that waits a whole refresh. Compare
  at more than one value.
- A run whose motion events do not all arrive is marked invalid and left out of the table.
- All implicit Vulkan layers are disabled for the measured processes
  (`VK_LOADER_LAYERS_DISABLE=~implicit~`), so no third-party layer loads itself.
- Audio is off (no PipeWire, dummy SDL audio, gamescope-ritz audio capture off).
- It stops only what it started: each run's processes are found by their private
  `XDG_RUNTIME_DIR`. Run one instance at a time, on an otherwise quiet machine.
- `--rt` in the `best` configuration only does something with `CAP_SYS_NICE`, which the script
  does not grant.
