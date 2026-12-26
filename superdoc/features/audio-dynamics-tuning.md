# Audio Dynamics: what the compressor listens to, and why

Part of [Audio Dynamics](audio-dynamics.md). Rebuilt 2026-12-26 after the owner's *"Why does the
custom limiter change how the audio sounds, and not just the volume?"* and *"It should be fast, but
not kill the audio"*. The purpose is unchanged: footsteps louder, shots and explosions tamed at once.

## What was wrong

A full-band compressor on the raw peak with 10 ms (Even out) or 5 ms (Night) of attack. Measured, it did
not flatten the crack of a shot, it did the opposite: the crack passed before the attack was
over, came out with the full make-up at the limiter's ceiling, and the body behind it was pressed
away. The shot turned into a click with a hole. Deep bass pressed everything else (a steady
tone moved by 15 to 24 dB under explosions), and a short release rode on the bass wave itself.

## The engine now (`src/Audio/Dynamics.cpp`)

1. **Weighted loudness instead of the peak**: high-pass at 120 Hz and +4 dB above 1.5 kHz (level at
   1 kHz, so Threshold means a tone there), 5 ms mean power of the loudest channel. Only the detector
   is filtered, never the sound. A deep boom is left to the limiter.
2. **A peak counts at once, less 6 dB** (`kCrestDb`): before the average knows, a shot already gives about the
   reduction its body will need. That is what makes one gain for the whole shot.
3. **Half the look-ahead (0.75 ms) belongs to the compressor**, half to the limiter. Total still 1.5 ms.
4. **Attack is the time until 86 % is done** (`kAttackShare`; the time constant is half of it), and the presets use 1 ms.
5. **Hold, 30 ms** (`kHoldMs`), before Release starts: longer than a bass wave, so nothing rides on it.
6. **Presets**: Even out 2.5:1 (was 3:1), Night 3.5:1 (was 6:1), both 1 / 150 ms. Thresholds and make-up as
   before. The whole shot is turned down now, so a lower ratio does the same for the footsteps.

One gain for all channels stays, so the direction of a sound does too. Custom's six keys keep
meaning, range and default; they run in this engine. A long Attack still lets the bang through and
presses what follows, by definition: the row says so.

## Measured (offline, 48 kHz; dB unless noted)

Scenes: footsteps every 0.42 s under wind with shots and two explosions, once synthetic, once with recorded guns
(recorded in brackets), plus speech, a beat, and tones.

| | Even out before | now | Night before | now |
|---|---|---|---|---|
| Footsteps gain on shots | 8.9 (10.8) | 9.1 (11.1) | 14.6 (17.9) | 15.0 (17.4) |
| Crack against body of a shot, change | +8.5 (+10.0) | -0.4 (+1.8) | +12.9 (+15.1) | -0.5 (+2.2) |
| Peak of a shot, dBFS | -1.0 (-1.0) | -5.9 (-7.5) | -1.0 (-1.0) | -7.9 (-9.7) |
| Footsteps within 0.75 s of a shot | -1.8 (-7.3) | -1.3 (-5.7) | -4.1 (-12.3) | -2.2 (-9.7) |
| Wind and steps during an explosion | -9.9 (-8.8) | -2.9 (-5.2) | -17.0 (-15.2) | -6.8 (-9.8) |
| Explosion itself | -5.5 (-7.1) | +0.7 (-4.0) | -9.2 (-10.9) | +0.4 (-5.8) |
| Steady 2 kHz tone under deep booms, movement | 14.6 | 8.0 | 23.8 | 13.9 |
| Tone colour of speech, third octaves, rms | 1.6 | 0.9 | 2.4 | 1.6 |
| Tone colour of the beat | 1.8 | 1.7 | 2.4 | 2.1 |
| Distortion of 50 Hz, attack 1 / release 10 ms | 6.5 % | < 0.01 % | 8.7 % | < 0.01 % |
| Quiet ambience is lifted by | 6 | 6 | 10 | 10 |

Cost: about 65 ns per stereo frame (was 43), 0.3 % of one core at 48 kHz.
The price: a boom of bass only is no longer turned down, just kept under the Ceiling. With 12 dB of
make-up into the limiter a 50 Hz tone distorts by 2.7 % (was 1.9 %), as its look-ahead is shorter.

## Tried and left out

- **Two bands**: the footsteps gained only half as much on shots, and the tone moved more (the bands move apart).
- **A second, slow release**: footsteps after a shot stayed quieter, the tone hardly changed.
- **A cap on the reduction / parallel compression**: the most natural sound, but 2 to 4 dB less for the
  footsteps, and a number no slider shows.
- **A floor under which nothing is lifted**: ambience then goes up and down between the steps; a steady lift does not.
- **No bass cut, or 80 Hz**: explosions duck everything again.

`Why offline:` the numbers come from a program that runs the class on rendered scenes; nothing was
played. `tests/test_audio_dynamics.cpp` guards the shape of a shot, the bass and the static curve.
