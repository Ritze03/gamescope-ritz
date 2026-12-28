# Frame generation: how to show the owner a comparison

For any question of the form "which of these looks better": render the same captured moment with each version and put
the results in one picture. Tool: [`scripts/fg-compare.py`](../../scripts/fg-compare.py).

`Why this page` (2026-12-28): a second Quality for V4's edge detection won on stills of the midpoint between two real
frames and was rejected in play the same day, because it broke limbs and shadows that move by themselves into hard
blocks ([V4](frame-generation-v4.md#advanced-edge-detection)). The owner found the picture layout below good for
comparing and asked for it to be written down.

## 1. A capture

Use one the owner made, or ask for one: `gamescopectl ritz_fg_capture` while the thing to judge is on screen
([Capture](frame-generation-capture.md)). One 1080p capture takes about 370 MB under
`$XDG_CACHE_HOME/gamescope-ritz/fg-capture/`. **Never commit a capture, or a picture or animation of a game.**

## 2. The picture

```sh
B=<build of the library>/fgtest
scripts/fg-compare.py <capture folder> \
  --row "Off=$B:v4Edges=off" --row "Performance=$B:v4Edges=performance" --row "Quality=$B:v4Edges=quality" --row "Quality+=$B:v4Edges=qualityplus" \
  -o <somewhere under $HOME>/compare.png --anim <same>/compare.webp --lock <GPU lock file> --open
```

- **Rows** are the versions, **columns** one moment: a real frame, the frames generated 10, 30, 50, 70 and 90 % of the
  way to the next one, the next real frame. All cells are the same crop, at full resolution. The two real frames beside
  every row show what the generated ones have to get from and to.
- A row is `Name=PROGRAM[:k=v,..]`. Every row runs with the settings the capture was made with, and only its own on top,
  so it shows what the owner had on. Another library version is another `PROGRAM` (its own `fgtest`); a setting of the
  capture that an older program does not know is left out.
- The pair is the one with the most motion (never the first: it has no earlier pair to learn from), the box the place
  near the middle where the two real frames differ most. **Look at the picture before showing it**; if the box misses
  what matters, give `--box x,y,w,h` (and `--pair N`).
- `--anim` (.webp, .gif, or .mp4 with ffmpeg) plays the versions side by side, slowly, through every pair.

## 3. What to show

- **Plain names**, as in the menu ("Off", "Performance", "Quality", "Quality+"). Never internal or working names, and no
  abbreviations in labels: the owner had to ask what they meant.
- Always include **Off, Performance and the version that ships** beside the new one.
- **Several points in time**, never only the midpoint, and **look at it in motion** too: stills at one moment misled
  twice.
- **Moving limbs, feet and shadows**, not only camera turns. Use more than one capture.
- Show the picture inline and, when asked, open it (`--open` calls `xdg-open`).
- The owner's judgement **in play** decides, over scores and over stills.

## Limits

8-bit captures only. The mouse warp is not replayed, and Crosshair V2 does not get the still frames it needs in a short
capture, so a warped view or the crosshair's surroundings can differ from what was on screen. Run it niced and under the
machine's GPU lock if a game is running; it takes about a minute, more with `--anim`. `scripts/fg-compare.py
--self-test` checks the script without a GPU.
