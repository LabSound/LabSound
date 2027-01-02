# LabSound production support matrix

This document is the bounded, reviewable production support claim for
LabSound. It records which stable nodes and system configurations are covered
by automated tests, which platforms have CI coverage, the tolerances used,
known limitations, and the criteria for changing or upgrading the baseline.
Anything not listed here is **not claimed** (see "Not claimed" below).

The stable v1 node set is the 17 nodes registered in `NodeRegistry` and listed
below. Registry keys use the base names (`Gain`, `Panner`, etc.); test/plan
versioned identifiers such as `Gain_1_0` refer to the same v1 descriptors.
`AudioDestination` is a terminal node requiring a device and its registry
factory intentionally returns null.

## 1. Platform and build-system support

| System / architecture | CI configurations and automated evidence | Backend coverage | Hardware / manual requirement | Status |
| --- | --- | --- | --- | --- |
| **macOS arm64** (`macos-latest` hosted runner; arm64 local verification) | `Debug` and `Release` full CTest suite; `Release` library-only install mode (`LABSOUND_BUILD_TESTS=OFF`, `LABSOUND_BUILD_TOOLS=OFF`); ASan+UBSan (`RelWithDebInfo`, `macos-latest`); pinned-upgrade gate metadata check | RtAudio CoreAudio default backend; miniaudio CoreAudio source built as `LabSoundMiniAudio`; Mock/Null callback devices | **Required** per release/backend: `tests/manual/REALTIME_DEVICE_SMOKE.md` on built-in output/headphones/USB, 44.1/48 kHz, routes/hotplug; `tests/manual/HRTF_LISTENING.md` for subjective HRTF | **Supported (CI-tested)**; hardware only after manual evidence |
| **Linux x86_64** (Ubuntu `ubuntu-latest`) | `Debug` and `Release` full CTest suite; `Release` library-only install mode; ASan+UBSan, standalone LSan, and TSan full suites (`RelWithDebInfo`); pinned-upgrade gate metadata check | RtAudio PulseAudio build (CI installs `pulseaudio`/`libpulse-dev`); ALSA/JACK compile options exist; miniaudio source built; Mock/Null callback devices | **Required**: device smoke on actual ALSA/Pulse/JACK/miniaudio sinks, 44.1/48 kHz, routes/hotplug, long soak; `LD_PRELOAD`/driver-specific caveats recorded in evidence | **Supported (CI-tested)**; hardware only after manual evidence |
| **Windows x86_64** | Retained `cmake-windows.yml` build workflow exists; **not** part of the verified CI runtime matrix here | miniaudio WASAPI default source; RtAudio WASAPI compile path | Required build + device smoke evidence on WASAPI output/input, route changes, soak; MSVC sanitizers must be run manually via platform tools | **Not claimed as CI-verified runtime support**; compile/manual qualification required |
| **iOS arm64** | Retained `cmake-ios.yml` cross-compile workflow; **not** runtime/hardware tested in CI | miniaudio CoreAudio (RtAudio not built on iOS) | Required on-device smoke: speaker/headphones/Bluetooth routes, interruptions, suspend/resume, soak | **Not claimed as CI-verified runtime support**; compile/manual qualification required |
| **Android arm64** | Retained `cmake-android.yml` cross-compile workflow; **not** runtime/hardware tested in CI | miniaudio OpenSLES/AAudio source | Required on-device smoke: speaker/headphones/Bluetooth routes, interruptions, suspend/resume, soak | **Not claimed as CI-verified runtime support**; compile/manual qualification required |
| **Headless offline/null/mock** (any CI host above) | Full deterministic test suite (`AudioDevice_Null`, `AudioDevice_Mockaudio`, test callback device); no audio hardware opened | Offline pull graph; mock backend; deterministic callback harness | None for CI; not a substitute for hardware checks | **Supported and CI-tested** |

### Sample rates, channel layouts, and processing block sizes

| Dimension | Tested/claimed coverage | Not claimed / caveat |
| --- | --- | --- |
| Sample rates | Stable node parameter sweep and oracles exercise **44.1, 48, and 96 kHz**; golden corpus is fixed at **48 kHz**; HRTF objective quality and loader lifecycle are tested at **44.1/48 kHz**; clip resampling fixtures cover **22.05→48** and **96→48 kHz** | Other rates (8, 16, 32, 88.2, 192 kHz, non-standard rates) are not claimed as verified node support. SFXR intentionally ignores context sample rate (fixed 44.1 kHz-style clock). |
| Channel layouts | **Mono and stereo** input/output; W3C speaker mix rules for mono→stereo, stereo→mono, multi-source summing, mono/stereo panner paths; 5.0/5.1/7.1 channel layout helpers exist in `AudioBus` but are not exhaustively tested as a production claim | More than 2 channels, surround panning, channel layouts beyond mono/stereo, 3-channel input into `StereoPanner` (tested only for finite/no-crash handling, not spatial correctness), and arbitrary channel-count changes mid-render are not claimed. |
| Render quantum / callback block | Standard **128-frame** render quantum; parameter sweep exercises **128/64/32/17-frame** processing steps; mock/realtime callback audit exercises arbitrary callback sizes **1..1000** with bounded 128-frame splitting and remainder buffering | Callback frame counts >128 on RtAudio may reallocate internal buses; hard realtime/wait-free callback guarantees are not claimed. Golden corpus uses 64-frame steps. |
| File/codec workloads | File + memory decode of **WAV PCM16 / PCM24 / IEEE float32**, **FLAC**, **MP3**, **Ogg Opus**, **Ogg Vorbis** fixtures; resampling and long-clip/loop behavior; corrupt/truncated/missing input failure handling; WAV float32 capture writing | Other libnyquist codecs (WavPack, Musepack, other raw/container variants), encoder quality/dithering guarantees, streaming/network media, and arbitrary malformed-codec fuzzing are **not claimed**. |

## 2. Stable node support matrix (17 nodes)

Each node is covered by the fixture smoke/wiring tests, parameter-sweep rigor
matrix, golden corpus scenarios, and registered oracle/baseline suites where
listed. "Known limitations/quirk baseline" means the current behavior is
documented and locked by tests, not necessarily W3C-compliant.

| Node (registry / v1 id) | Shape | Tested capabilities | Rates / layout | Known limitations / quirk baseline |
| --- | --- | --- | --- | --- |
| `AudioDestination` (`AudioDestination_1_0`) | 1 input, destination sink | Registry descriptor, fixture-owned offline destination, exact frame/time accounting, mono→stereo and stereo→mono mixdown, sum/silence, restart, realtime/null transport lifecycle, sampling snapshot, golden scenario, sweep, soak | 44.1/48/96 kHz; mono/stereo (offline) | Requires a device; registry factory returns null by design. Surround layouts not claimed. Hardware playback requires manual smoke. No public underrun/peak counters. |
| `Gain` (`Gain_1_0`) | 1 in / 1 out processor | W3C linear gain law and sine scaling, parameter modulation sum, de-zippering/settling, params/settings, finite/bounded sweeps, golden + graph scenarios, lifecycle/soak; negative-gain phase-inversion regression | 44.1/48/96 kHz; mono/stereo | Descriptor range is `[-10000, 10000]` (negative gains supported for phase inversion); de-zippering/smoothing constant is implementation-specific; parameter automation is not sample-accurate for all paths; zero latency/tail. |
| `BiquadFilter` (`BiquadFilter_1_0`) | 1 in / 1 out processor | W3C biquad transfer functions (LP/HP/BP/shelves/peaking/notch/all-pass), W3C `getFrequencyResponse` magnitude/phase for all types with out-of-range NaN and equal-length validation, shelf gain polarity/plateau and default-flat coverage, `FILTER_NONE` bypass fix, impulse response/response oracle, frequency/Q/gain/detune sweeps incl. LabSound Q-shelf extension `Low Shelf Q`/`High Shelf Q`, 44.1/48/96 kHz, golden, sweep, soak | 44.1/48/96 kHz; mono/stereo | W3C `lowshelf`/`highshelf` use fixed slope `S=1`, ignore Q, and are flat at gain=0 (W3C shelf-Q issue WebAudio/web-audio-api#2428 remains open); `LOWSHELF_Q`/`HIGHSHELF_Q` are LabSound extension types using the proposed `alpha_Q` shelf formula, not yet standardized. Coefficient updates are per-block de-zippered (implementation-specific); non-finite input poisons filter state from the bad frame onward; reports fixed 250 ms tail; arbitrary coefficient automation not claimed. |
| `Delay` (`Delay_1_0`) | 1 in / 1 out processor | Exact integer delay and fractional linear interpolation, impulse taps oracle, delay-time change/clamping (0..max, default max 2 s), sample-rate conversion, tail drain/reset/restart, golden, sweep, soak, latency/tail budgets | 44.1/48/96 kHz; mono/stereo | Delay smoothing and buffer/first-process kernel creation are implementation-specific; 5 ms impulse onset measured at 239 frames (within tested `[200,241]` budget); reported `tailTime` is max delay, not active delay; non-finite input shifts/propagates per delay; DSP kernel allocation occurs on first processing quantum. |
| `DynamicsCompressor` (`DynamicsCompressor_1_0`) | 1 in / 1 out processor | Ad hoc WebKit-derived baseline: defaults/params/reduction readback, static curve/threshold/knee/ratio sweeps, 288-frame pre-delay latency, stereo-linked max-abs detector, dynamic step/recovery, extreme/silence finiteness, direct two/three-source stereo/mixed fan-in regression, golden, sweep | 44.1/48/96 kHz; mono/stereo | **Not a W3C/reference compressor contract.** Fixed internal pre-delay (288 frames @ 48 kHz = 6 ms), metering release 0.325 s, emphasis stages, fixed makeup boost (~+3.66 dB default); k-rate params read per block; latency query before first process reports lazy 256-frame default; non-finite input poisons output after pre-delay; block-size/state nuances documented in `tests/README.md`. |
| `Oscillator` (`Oscillator_1_0`) | 0 in / 1 out scheduled source | `PolyBLEPNode` subclass; all OscillatorType mappings (None/Sine/FastSine/Square/Sawtooth/FallingSawtooth/Triangle/Custom), sample-for-sample equivalence to mapped PolyBLEP waveforms for standard types, W3C-style `PeriodicWave` custom rendering via `setPeriodicWave` and `AudioContext::createPeriodicWave` / direct `PeriodicWave` construction (real/imag Fourier coefficients, normalization/`disableNormalization`, FFT band-limited pitch-range tables, shared phase across waveform switches), alias reduction, frequency/detune/amplitude/bias laws, phase automation/FM, delayed start/lifecycle/start-stop, 44.1/48/96 kHz, golden, sweep, concurrency/soak | 44.1/48/96 kHz; mono | Standard waveforms use band-limited PolyBLEP approximations (residual aliasing; not W3C PeriodicWave tables): FAST_SINE maps to exact SINE, SAWTOOTH maps to PolyBLEP RAMP (descending shape), FallingSawtooth is a LabSound waveform. `CUSTOM` renders an attached `PeriodicWave`; `CUSTOM` without one renders finite silence. `PeriodicWave` is created on the control thread bound to the context/sample rate and must remain immutable during rendering (unsynchronized swap is unsupported); arrays must be non-empty/equal length. PolyBLEP phase/frequency clamping `[0, 0.5]` Nyquist applies; must be started to sound. |
| `Noise` (`Noise_1_0`) | 0 in / 1 out scheduled source | White/Pink/Brown spectral-slope oracles, deterministic seeded PRNG per node, start/stop/silence, 44.1/48/96 kHz, golden, sweep, soak | 44.1/48/96 kHz; mono | PRNG sequence/seed exposure is implementation-specific; not cryptographic/statistically certified beyond tested spectral/determinism checks; must be started. |
| `SampledAudio` (`SampledAudio_1_0`) | 0 in / 1 out scheduled source | Buffer playback/scheduling, sample-exact absolute `start()`/relative `schedule()` with double times, mid-quantum stop, two starts per quantum, partial-quantum resampling rates, `setBus`/missing assets, loop repeats/boundaries, `clearSchedules` preserving pending bus while cancelling starts, one-shot completion state/`onEnded`/restart, playbackRate/detune/dopplerRate, source/context sample-rate resampling oracle, mono-default channel-width stability/shutdown guard, golden, sweep, soak | 44.1/48/96 kHz; mono/stereo clip fixtures | Scheduling/grain/resampler semantics are LabSound-specific, not a full WebAudio `AudioBufferSourceNode` parity claim; whole clip is decoded into memory (not streaming); file decoding inherits libnyquist codec claim above. |
| `StereoPanner` (`StereoPanner_1_0`) | 1 in / 1 out stereo processor | W3C mono/stereo equal-power pan laws, pan `[-1,1]` clamp, center/pass-through/hard-left/hard-right oracle, 44.1/48/96 kHz, golden, sweep, soak | 44.1/48/96 kHz; mono/stereo in, stereo out | Only mono/stereo input semantics claimed; 3-channel input is handled finite/no-crash but not spatially correct; output is stereo. |
| `Panner` (`Panner_1_0`) | 1 in / 1 out stereo processor | W3C EqualPower azimuth/distance/cone formulas and listener/orientation/position/velocity behaviors, near/far/distance models, optional per-panner `setListener()` override with context-listener fallback, HRTF path with IRCAM assets at 44.1/48 kHz, custom `AudioContext::loadHrtfDatabase(HRTFResourceLoader)` resource-bundle callback (bare resource filenames, failure safe silence, context-owned teardown), HRTF ITD/ILD/spectral/interpolation/moving-source/listener objective tests, HRTF corruption/reload/teardown, golden, sweep, soak | 44.1/48/96 kHz EqualPower; 44.1/48 kHz HRTF; stereo out | HRTF requires supplying `assets/hrtf` via filesystem path or resource callback; path loader uses a process-wide singleton (serialize load/destroy; concurrent loading unsupported), while custom resource loaders are context-owned and do not replace the path singleton; HRTF-unavailable yields safe **silence** (no automatic EqualPower fallback); HRTF quality is objective/automated only, subjective checks are manual (`HRTF_LISTENING.md`); 44.1/48 kHz HRTF supported, 96 kHz HRTF not claimed; HRTF relies on fixed FFT half-size (256 frames @ 48 kHz); panning-mode enum setting names are mislabeled (`Linear/Inverse/Exponential` for panning modes) and index 0 (`PANNING_NONE`) throws; `panningMode`/HRTF swapping is control-thread mutation. |
| `Convolver` (`Convolver_1_0`) | 1 in / 1 out scheduled convolver | Direct NumPy/direct-convolution oracle, normalization/unnormalized scaling, fixed 8192-frame partition latency empirical budget, tail drain, silent-warmup/impulse/stop/restart, golden, sweep, soak | 44.1/48/96 kHz; mono/stereo | Fixed **8192-frame** partition latency (~170.7 ms @ 48 kHz) is intrinsic; `latencyTime()`/`tailTime()` overrides report **0** despite actual latency (known baseline); impulse activation/swap allocates/locks and can cause a hiccup; non-finite input smears from latency onward; partition size is not configurable. |
| `ADSR` (`ADSR_1_0`) | 1 in / 1 out processor | Piecewise-linear envelope smoke/oracle, explicit `ADSRState` (`IDLE`/`ATTACK`/`DECAY`/`SUSTAIN`/`RELEASE`) and reliable `finished()`/`state()` reporting including reset and retrigger; gate param, attack/decay/sustain/release/oneShot settings, short/long envelopes, start/stop tail, zero/negative/non-finite edge sanitization, golden, sweep, soak | 44.1/48/96 kHz; mono/stereo | Ad hoc analytic envelope, not a W3C node; envelope times/levels and block behavior are LabSound-specific; piecewise-linear segments only, no exponential curve/target-ratio mode claim; `finished()` is true when idle (initial or after release); numeric edge behavior documented by tests. |
| `PolyBLEP` (`PolyBLEP_1_0`) | 0 in / 1 out scheduled source | Type table and all PolyBLEP waveforms (Triangle default, Square, Rectangle, Sawtooth, Ramp, Modified variants, rectified/trapezoid, pure Sine, Falling Sawtooth), frequency/detune/amplitude/bias AudioParams with sample-accurate automation and audio-rate modulation (oscillator->gain->frequency FM), delayed-start/partial-quantum offset rendering, start/stop, 44.1/48/96 kHz, golden, sweep; implementation shared by OscillatorNode | 44.1/48/96 kHz; mono | Band-limited approximation (PolyBLEP residual aliasing, not alias-free synthesis); type enum set and waveform shapes are LabSound-specific; must be started. Phase increments are clamped to `[0, 0.5]` (Nyquist) at extreme frequency/detune values. |
| `SuperSaw` (`SuperSaw_1_0`) | 0 in / 1 out scheduled source | `sawCount`, frequency, detune, multi-oscillator mix using band-limited PolyBLEP saw OscillatorNode voices, start/stop fix, 44.1/48/96 kHz, golden, sweep | 44.1/48/96 kHz; mono | Ad hoc synthesis baseline; `sawCount=0` renders finite silence; phase/mix voice details are implementation-specific and not W3C. |
| `SFXR` (`SFXR_1_0`) | 0 in / 1 out scheduled source | Deterministic Default preset duration/envelope/filter/phaser quirks, waveform laws, sample-rate-independent sequence, parameter ranges/clamping, preset/mutate/randomize invariants, delayed start, live-edit reset, golden, sweep | 44.1/48/96 kHz contexts; mono (fixed 44.1-style clock) | Ad hoc port of DrPetter's sfxr; fixed 44.1 kHz-style internal clock means 48 kHz playback is pitch-shifted relative to `frequencyInHz`; random presets/mutate/randomize use global libc `rand()` (process-history-dependent, only invariants tested); **zero-length sustain/decay envelopes produce documented NaN transition frames**; `reset()` is a no-op; `tailTime`/`latencyTime` report 0; NaN output edge is not globally sanitized. |
| `PWM` (`PWM_1_0`) | 2 in (carrier, modulator) / 1 out | Analytic DC-modulator duty law, sideband/spectrum oracle across carrier/modulator sweeps, truth-table/strict comparator, carrier pass-through/missing-input behavior, sample-rate and quantum invariance, non-finite input sanitization/clamping, golden, sweep | 44.1/48/96 kHz; mono/stereo | Two-input comparator semantics are LabSound-specific; missing carrier renders silence; with both inputs connected but silent comparator feedthrough can be constant `-1`; not a band-limited/anti-aliased modulator claim. |
| `PeakComp` (`PeakComp_1_0`) | 1 in / 1 out processor | Ad hoc baseline characterization: defaults, makeup dB law, threshold/ratio curve, block-aware attack/release/knee reference, stereo signed-sum envelope, extremes/silence, golden, sweep | 44.1/48/96 kHz; mono/stereo | **Ad hoc compressor, not standard.** Envelope is signed sum of channels (opposite-phase stereo cancels); recursive state copied once per render block (block-size-dependent dynamics); threshold descriptor range is inverted (`min=0`, `max=-1e6`); finite out-of-range behavior documented; `reset()` is a no-op for recursive state; non-finite input propagates on the injected frame. |

Extended nodes `ClipNode` (`Clip`), `DiodeNode` (`Diode`), and
`PowerMonitorNode` (`PowerMonitor`) are outside the stable v1 17-node claim,
but their bus-output/graph-shape fixes are regression-tested
(`diode_node_regression_test`, `clip_powermonitor_regression_test`) and are
available for downstream connection; broader extended-node API/DSP guarantees
remain outside this matrix. `WaveShaperNode` curve mapping, copy-on-set curve
updates, non-finite input handling, and NONE/2X/4X oversampling are covered by
`waveshaper_node_regression_test` (FFT THD/alias gates for identity and
hard-clip distortion; oversampling uses fixed 128-frame blocks).

## 3. Tolerance and quality thresholds

| Test family | Threshold / gate |
| --- | --- |
| Smoke/fixture invariants | Exact requested frame counts and channel topology; all finite; bounded `<= 10` in sweep/soak graphs; audible peak `> 1e-4`; silence peak `<= 1e-7`; missing assets return null/silence cleanly. |
| Golden regression corpus (`golden_corpus_gate_test`) | Waveform `maxAbsError <= 2e-4`, `rmsError <= 1e-4`; mono spectral cosine `>= 0.9995`; metrics: amplitude `abs <= 5e-4 + 1e-3*|golden|`, dominant frequency `<= 2 Hz`, centroid `<= 1 Hz + 0.5%`, spectral flatness `<= 2e-3`, each 8-band energy `<= 2e-3`. Negative checks must reject 1% gain drift, click, one-frame rotation, channel mismatch. |
| Parameter sweep rigor matrix | 17 stable nodes × 44.1/48/96 kHz × 128/64/32/17-frame steps × mono/stereo layouts: finite, bounded, deterministic; NaN/±Inf `AudioParam` rejected and prior value retained; finite out-of-range accepted with node-specific internal clamps; documented node-specific non-finite/hazard baselines enforced (see `tests/README.md`). |
| Spec/cross-implementation oracles | Per-test analytic/NumPy reference tolerances (typically `1e-4`–`1e-3` absolute, or tight deterministic equality/tolerance where documented); `compareCapturedToReference` reports format/max/RMS error and fails if max error exceeds declared tolerance. LabSound-specific/ad hoc nodes use baseline characterization, not W3C conformance claims. |
| HRTF objective quality | ITD/ILD sign/magnitude/monotonic progression across `-90°..+90°`; front spectral symmetry cosine `> 0.9995`; lateral spectral difference `< 0.95`; interpolation step spectral cosine `>= 0.995`, `|dILD| <= 2 dB`, `|dITD| <= 2` samples; moving crossfade bounded/no dropout and convergence within `0.6 dB` ILD / 3 samples ITD; HRTF-unavailable silence. |
| Realtime callback audit | Callback splitting bounded by `<= ceil(frames/128)+1` quanta with output guard canaries; exact transport `frame = quanta*128`, time `= frame/rate`; peak/clipping/underrun/stopped-callback counts; steady-state representative graph C++ heap allocations **0** over 16 callbacks; concurrent connect/disconnect/event/auto-pull contract TSan-clean; events never on callback/control thread. |
| Resource/performance budgets | Release realtime-factor minimums: dry `>=20x`, filter/delay/noise `>=10x`, compressor+convolver `>=4x`, HRTF `>=2x`; latency/tail and memory/load budgets documented in `tests/README.md` with `TimingScale` relaxation (Debug `4x`, sanitizer `25x`, sanitizer memory gates skipped). |
| Sanitizers | Full suite clean under ASan+UBSan (Linux/macOS), LSan (Linux/glibc), TSan (Linux). Only active waiver: scoped third-party bundled libFLAC UBSan signed-shift waiver in `tests/sanitizers/README.md`; no LabSound/test waivers. |
| Soak/lifecycle | Repeated context/clip/HRTF cycles deterministic, no stale audio, FD growth `<=4` after warm-up, RSS growth guards (`64 MiB` graph/clip, `128 MiB` HRTF; skipped in sanitizer builds); configurable via `LABSOUND_SOAK_*`. |

## 4. Realtime/system capabilities and limitations

- **Claimed and CI-tested:** offline/null-device graph rendering; deterministic
  mock backend start/stop/suspend/resume and buffer-full behavior; bounded
  callback processing with arbitrary frame requests; transport frame/time
  accounting via `SamplingInfo` snapshots; queued graph connect/disconnect,
  event dispatch on the update thread, automatic-pull add/remove, suspend/resume
  transitions; steady-state callback allocation audit; sanitizer policies.
- **Diagnostics/logging:** LabSound source routes diagnostics through the
  `LAB_LOG_TRACE`/`LAB_LOG_DEBUG`/`LAB_LOG_INFO`/`LAB_LOG_WARN`/`LAB_LOG_ERROR`/`LAB_LOG_FATAL`
  macros and `lab::LabSoundLog` (guarded by `logging_policy_test`), including
  scheduler state transitions at `LAB_LOG_TRACE`. The logger API lives in
  `lab::`, the default level is `lab::LOGLEVEL_WARN`, and output can be
  filtered/quieted or redirected with `lab::log_set_level`/`lab::log_set_quiet`/
  `lab::log_set_write`. The logger is process-global and not hard-real-time
  safe; quiet or externally locked callback use is required on render threads.
- **Known realtime limitations (not hard realtime/wait-free):** the render
  callback still takes a blocking context render mutex and can take other locks
  or allocate during graph edits/fades, channel-count changes, automatic-pull
  updates, WaveShaper oversampling/curve swap, Convolver swap, Recorder/
  TextureRecorder/SpectralMonitor, SampledAudio scheduling, and `onended` event
  enqueue (`cv.notify_all`). No public underrun/peak counter API; RtAudio
  ignores callback status flags and miniaudio does not inspect underrun flags;
  RtAudio uses a process-global context (serialize contexts/devices). See
  `tests/README.md` "Realtime callback path audit" for the full list.

## 5. Explicitly not claimed

- **No hardware/runtime support claim** for Windows, iOS, or Android without
  attached manual device evidence; retained cross-compile/build workflows are
  not runtime proof. Same for any backend/API not listed in the platform table
  (JACK/ALSA/miniaudio hardware behavior requires manual evidence).
- **No broad codec claim:** only WAV PCM16/PCM24/float32 and FLAC/MP3/Ogg
  Opus/Ogg Vorbis fixture decode workflows are claimed; other libnyquist
  codecs, encoder quality, streaming, and arbitrary corrupt-codec robustness
  beyond tested failure handling are not claimed.
- **No surround/multichannel or >2-channel spatial claim**, no HRTF at 96 kHz,
  no untested/custom HRTF database content claim beyond the checked-in IRCAM
  assets supplied via path or `HRTFResourceLoader` callback, and no subjective
  spatial quality claim without `HRTF_LISTENING.md` evidence.
- **No full W3C Web Audio conformance claim:** LabSound has documented
  deviations/quirks (standard oscillator waveforms use PolyBLEP band-limited
  approximations rather than W3C PeriodicWave tables, FAST_SINE/CUSTOM
  mapping, k-rate params, de-zippering, Convolver partition latency/reported-zero,
  compressor/SFXR/PeakComp ad hoc baselines, SFXR zero-envelope NaN, etc.).
  `CUSTOM` PeriodicWave tables are tested for the documented coefficient,
  normalization, interpolation, and alias behavior but are not a blanket
  conformance claim for arbitrary downstream synthesis. WebAudio API
  compatibility is not a claim of test-suite-complete spec compliance.
- **No hard realtime, deterministic latency, DAW/VST plugin, multi-context
  RtAudio, concurrent unsynchronized parameter/setting mutation, concurrent
  HRTF loading, concurrent Accelerate FFT teardown, or MSVC CMake-sanitizer
  claim.** Unsupported concurrency patterns in `tests/README.md` remain
  unsupported.
- **No API/ABI stability guarantee** beyond the documented stable v1 node set
  and tested CMake build/install modes; Windows/macOS packaging beyond the CI
  install verification is not claimed.
- **No absolute performance numbers across platforms:** performance budgets
  are regression envelopes; sanitizer/debug timings are scaled and memory
  gates skipped; long-run p99/underrun/thermal behavior requires target
  hardware evidence (manual smoke + performance reports).

## 6. Upgrade gate criteria and review

Pinned commits and upgrade criteria are defined and enforced as follows:

- `python3 tests/tools/verify_pinned_gate.py` (also run in CI via
  `.github/workflows/pinned-upgrade-gate.yml` and matrix jobs) checks:
  - libnyquist/miniaudio CMake pins are full 40-character git hashes;
  - golden manifest `labsound_commit` is a real 40-character commit present in
    history and an ancestor of `HEAD`, with complete tolerance policy,
    scenario entries, golden WAVs, and metrics;
  - required macOS/Linux matrix workflows and pinned-gate workflow exist and
    retain expected matrix/gate patterns;
  - this support matrix exists and lists the stable node set and bounded
    "Not claimed" section.
- Full-suite macOS arm64/Linux x86_64 `Debug` and `Release`, library-only
  build/install, and sanitizer matrices must pass before a release or support
  claim change.
- Dependency-pin upgrades, golden-baseline refreshes, tolerance/budget
  changes, and new platform/backend claims must follow
  `docs/CI_AND_RELEASE_CHECKS.md`: deliberate reviewed change, full test and
  sanitizer runs, updated docs/matrix, and required manual evidence recorded.
- Changes to node behavior or limitations must update this matrix and
  `tests/README.md` in the same change; do not silently broaden the claim.
- Manual evidence required outside CI: `tests/manual/REALTIME_DEVICE_SMOKE.md`
  (per shipped platform/backend) and `tests/manual/HRTF_LISTENING.md`
  (perceptual checks), plus platform-specific build/leak/sanitizer checks
  described in `docs/CI_AND_RELEASE_CHECKS.md`.
