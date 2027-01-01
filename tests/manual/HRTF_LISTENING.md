# Manual HRTF perceptual listening checks (not CI)

These checks are **subjective and manual**. They are intentionally separate
from the automated CTest suite (`hrtf_objective_quality_test` covers ITD/ILD,
spectral continuity, interpolation, moving continuity, fallback, corruption,
and reload/teardown). Do not gate CI on listening results; use them for release
qualification and bug reports.

## Setup

- Wired or Bluetooth headphones (no speakers; binaural cues require isolation).
- Build the current commit and use the checked-in `assets/hrtf` database.
- Use `/assets/samples/voice.ogg`, `/assets/samples/trainrolling.wav`, and a
  steady broadband/multisine source through `PannerNode` with
  `PanningModel::HRTF`.
- Record environment (OS, build commit, headphone model), listener, and notes.

## Checklist

| Check | Steps | Pass criteria (subjective) |
| --- | --- | --- |
| Center image | Source at `(0,0,-1)`, listener at origin, front-facing | Voice/music centered, no obvious left/right bias |
| Lateralization | Move source through `-90°, -45°, 0°, +45°, +90°` azimuth | Direction tracks the side clearly and symmetrically; no front/back flips for these front-hemisphere positions |
| Elevation cue | Source front at elevation `-45°, 0°, +45°` | Audible vertical/timbral difference; no harshness or instability |
| Smooth motion | Slowly sweep source across the front arc | Motion sounds continuous; no clicks, zipper noise, or dropouts; crossfade (~45 ms) is not distracting |
| Listener motion | Keep source fixed and move listener/head | Image moves smoothly and predictably; no abrupt jumps |
| Near/far spectrum | Compare front vs side source | Near ear is brighter/louder, far ear is darker/quieter (head shadow) without metalic ringing |
| HRTF vs EqualPower | Switch `HRTF` and `EQUALPOWER` on the same source/positions | EqualPower stays smooth/stable and centered at front; HRTF adds externalization/head shadow without artifacts |
| Unavailable HRTF | Start a context without loading HRTF, set HRTF panner | No crash/hang; HRTF path is silent, EqualPower panning still works |
| Reload/teardown | Load HRTF, play/move, destroy context, recreate/reload repeatedly | No crash, stale audio, or progressive glitches/hangs |

If a subjective check fails, reduce to a deterministic automated case in
`tests/hrtf_objective_quality_test.cpp` where possible and add it to CI.
