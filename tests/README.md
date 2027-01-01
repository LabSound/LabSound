# LabSound Test Suite

This directory contains LabSound's CTest suite and the shared helpers used by
fixture-based node tests. The fixture runs headlessly through a null/offline
destination, so tests need no audio hardware and need no sample assets unless a
test explicitly supplies them.

## Layout

| Path | Purpose |
| --- | --- |
| `support/NodeTestFixture.{h,cpp}` | Shared offline node fixture: context/destination, graph hooks, render/capture, metrics/assertions, audio diff, WAV helpers |
| `support/FixtureTemp.h` | RAII temporary directory helper for generated test assets |
| `support/AudioQuality.{h,cpp}` | FFT tone accuracy, frequency response, THD/alias/SNR, spectral comparison, click detection, tolerance reports |
| `audio_quality_test.cpp` | Self-test for the quality helpers and deterministic thresholds |
| `audio_diff.{h,cpp}` + `audio_diff_bus.h` | Time-domain/SNR/spectral audio comparison helpers (compiled into `labsound_test_support`) |
| `LabSoundTest.cmake` | `labsound_add_test(...)` CTest registration helper with labels |
| `node_test_fixture_test.cpp` | Self-test for the fixture/harness |
| `example_node_smoke_test.cpp` | Minimal fixture-based node smoke test |
| `pwm_node_test.cpp` | Legacy standalone PWM spectrum test |
| `pwm_node_smoke_test.cpp` | Fixture-based PWM smoke test; see node-specific notes below |

## Building and running

From a top-level build:

```sh
cmake --build build -j
ctest --test-dir build --output-on-failure
ctest --test-dir build -L smoke --output-on-failure
ctest --test-dir build -L oracle --output-on-failure
```

The CTest labels are `labsound` plus the labels passed to `labsound_add_test`
(for example `smoke`, `oracle`, `node`, `harness`, `pwm`). Existing legacy
tests are labeled `unit`, `audio`, `texture`, `parity`, etc.

## Registering a fixture-based test

Use the helper from `tests/CMakeLists.txt`:

```cmake
labsound_add_test(
    NAME oscillator_node_smoke_test
    SOURCES oscillator_node_smoke_test.cpp
    LABELS smoke node oscillator)
```

`labsound_add_test` links `labsound_test_support` (which links `LabSound` and
`libnyquist` and exposes the `tests/` include root), builds with C++17, sets the
runtime output directory to `<build>/bin`, links required Apple frameworks, and
registers the executable with CTest. Use labels like `smoke` and `oracle` so the
suite can be selected by phase; task-specific labels (for example `pwm`) are
optional.

To get a new test listed by the tasks in the todo9 plan, use the planned test
name from the task (for example `oscillator_node_smoke_test`) or add the labels
to the existing registration.

## NodeTestFixture API

Include `"support/NodeTestFixture.h"` and derive from
`lab::testing::NodeTestFixture`.

Typical flow in `main()`:

```cpp
MyNodeFixture fixture;                       // optional NodeFixtureConfig
fixture.expect(fixture.setUp(), "setup: " + fixture.error());
fixture.render(2048);
fixture.expectCapturedFrames(2048);
fixture.expectCapturedFinite();
fixture.expectCapturedAudible(1e-3);
fixture.expectCapturedRmsNear(expected, tolerance);
fixture.tearDown();                          // or fixture.restart()
return fixture.failures() == 0 ? 0 : 1;
```

`setUp()` creates an offline `AudioContext` with a null `AudioDestinationNode`,
builds the node through the `NodeRegistry`, runs the node-specific hooks, and
starts the scenario. If construction fails, `setUp()` returns `false`, `node()`
is null, and `error()` holds the diagnostic instead of crashing.

### Configuration

`NodeFixtureConfig` supports:

- `sampleRate` (default 48000)
- `outputChannels` (default 1)
- `renderQuantumFrames` (default 128; supported 1..128, values outside that
  range fall back to 128)

`render(n)` captures exactly `n` frames, splitting into `renderQuantumFrames`
quanta (and a final partial quantum when needed). Context sample time advances
only by rendered frames; `context().currentSampleFrame()` reflects that.

### Hooks to override (only the node-specific pieces)

Hooks run in this order during `buildGraph()`:

1. `nodeTypeId()` — registry/factory name. Plan tasks refer to versioned ids such
   as `Oscillator_1_0`; the current `NodeRegistry` registers the base name
   returned by the node's `static_name()` (for example `"Oscillator"`, `"Gain"`,
   `"PWM"`, `"SuperSaw"`, `"SFXR"`, `"PolyBLEP"`, `"SampledAudio"`, `"ADSR"`).
2. `constructNode(AudioContext&)` — default uses `NodeRegistry::Instance().Create`;
   override for nodes that need custom construction (for example
   `AudioDestinationNode`).
3. `createDefaultInputs(AudioNode&)` — create/connect minimal required input
   sources (for example carrier/modulator oscillators for `PWMNode`). If the
   subclass keeps extra nodes in members, override `teardownGraph()` to release
   them on teardown/restart.
4. `pinDefaults(AudioNode&)` — pin deterministic parameters/settings (use the
   `setParam(...)` helper with snapping, or `AudioParam::resetSmoothedValue()`).
5. `buildDefaultWiring(AudioNode&)` — default connects output 0 to destination
   input 0; override for no-output nodes or multi-node output wiring.
6. `scheduleScenario(AudioNode&)` — start/stop/schedule sources, attach scenario
   signals, etc.

Override `buildGraph()` for multi-node scenarios; use `setNodeUnderTest(...)`
and the public `connect(...)`, `connectToDestination(...)`, parameter helpers.

### Graph, parameter, and capture helpers

- Accessors: `context()`, `contextPtr()`, `destination()`, `node()`, `nodePtr()`,
  `nodeAs<T>()`, `config()`, `error()`.
- Wiring: `connect(source, destination, destIndex, srcIndex)`,
  `connectToDestination(source, destIndex, srcIndex)`, `disconnect(...)`. These
  return `bool` and report null nodes, invalid indices, or context exceptions
  via `error()` instead of throwing, so wiring-failure tests can assert cleanly.
- Parameters/settings: `findParam`, `findSetting`, `setParam(name, value,
  snap = true)`, `setSettingBool/Float/Uint/Enum`; targets default to the node
  under test, pass a `target` pointer for supporting nodes.
- Rendering/capture: `render(frames)`, `resetCapture()`, `captured()` returning
  `CapturedAudio` (planar `channels`, `frames`, `sampleRate`,
  `channelData(ch)`, `sample(ch, frame)`).
- Lifecycle: `setUp()`, `tearDown()`, `restart()`, `isSetUp()`.

### Metrics, assertions, audio diff, and WAV

Captured metrics (`AnalyzeAudio(captured, channel = -1)` or fixture wrappers):

- `capturedMetrics(channel = -1)` -> `AudioMetrics` (`frames`, `channels`,
  `sampleRate`, `rms`, `peak`, `allFinite`, `hasNaN`, `hasInf`)
- `capturedRms(channel = -1)`, `capturedPeak(channel = -1)`
- `capturedFinite()`, `capturedSilent(peakThreshold = 1e-7)`,
  `capturedAudible(peakThreshold = 1e-4)`
- Convenience assertions: `expectCapturedFrames`, `expectCapturedFinite`,
  `expectCapturedSilent`, `expectCapturedAudible`, `expectCapturedRmsNear`,
  `expectCapturedPeakNear`, plus generic `expect(condition, message)`.
  Failures accumulate with `failures()`, `passed()`, `failureMessages()`.

Integration with existing helpers (no asset dependency unless you pass one):

- `captureAsBus()` returns a `std::unique_ptr<AudioBus>` copy of the capture.
- `diffAgainst(const AudioBus& | const AudioBufferDesc&, sampleTolerance,
  fftSize)` returns `AudioDiffMetrics` using `DiffAudioBuffers`/`DiffAudioBuses`.
- `writeCapturedWav(path, mixToMono = false)` writes a float32 WAV via
  libnyquist; `loadAudioAsset(path, mixToMono = false, targetSampleRate = 0)`
  wraps `MakeBusFromFile` (and returns null cleanly on missing/corrupt assets).
- `TempDir("my_test")` from `support/FixtureTemp.h` gives an RAII directory
  under the system temp area (`file("impulse.wav")` returns a child path) and
  removes it on destruction. Use it for generated impulse responses, sample WAVs,
  or recording output.

## Adding a node vertical (smoke first, oracle later)

1. **Smoke test** (per-node task in Phase 1): add
   `tests/<node>_node_smoke_test.cpp`, derive a fixture with `nodeTypeId()`
   plus only the node-specific hooks. Verify factory construction, defaults,
   minimal wiring, render to the offline context, exact frame count, finite
   output, and expected silence/audibility. Exercise start/stop/teardown and
   restart where relevant. Register it with `LABELS smoke node <node>`.
2. **Oracle test** (Phase 2 task): reuse the same fixture/harness in
   `tests/<node>_node_oracle_test.cpp`; add independent reference math, spec
   expectations, parameter sweeps, edge values, and tolerance rationale. Do not
   reimplement context/render/capture boilerplate. Register with
   `LABELS oracle node <node>`.
3. Keep test asset generation local through `TempDir`; don't commit large
   binary fixtures unless a task explicitly requires one.
4. Run both labels locally:

```sh
ctest --test-dir build -L smoke --output-on-failure
ctest --test-dir build -L oracle --output-on-failure
```

The vertical slice for `PWMNode` is the reference implementation of this
pattern (`t-smoke-node-pwm` -> `t-oracle-pwm`); `pwm_node_smoke_test.cpp` is
the fixture-based smoke step, while `pwm_node_test.cpp` is the existing
standalone spectrum test.

## Audio quality measurement helpers

`support/AudioQuality.h` provides reusable, pure helpers for rigor tests in
`lab::testing` (all deterministic; no hardware/files/time/randomness):

- `ComputeSpectrum` (Hann/rectangular FFT, amplitude-corrected one-sided
  magnitude + dB), `SpectrumMagnitudeAtHz` / `SpectrumMagnitudeDbAtHz`.
- `MeasureTone` — dominant tone frequency via peak + parabolic log-magnitude
  bin interpolation and amplitude via Hann-windowed projection;
  `CheckToneFrequency` / `CheckToneAmplitude`.
- `CompareFrequencyResponse` — compares measured spectrum to expected dB
  points (`ExpectedResponsePoint` -> max/RMS/worst dB error);
  `CheckFrequencyResponse`.
- `MeasureThd` — harmonic amplitudes by Hann projection, THD percent/dB;
  `CheckThd`.
- `MeasureAlias` — worst non-harmonic local peak relative to the fundamental
  (DC/fundamental/harmonic main-lobe bins excluded); `CheckAlias`.
- `MeasureSnr` — least-squares fundamental fit subtracted from the signal,
  residual power vs signal power; `CheckSnr`.
- `CompareSpectra` — bin-by-bin cosine similarity, max/RMS dB difference, and
  spectral SNR, with format-match detection; `CheckSpectralComparison`.
- `AnalyzeDiscontinuities` — first-difference click/discontinuity scan
  (max step, RMS step, ratio, click count/first frame); `CheckDiscontinuities`.
- `ToleranceCheck` + `CheckAbsoluteTolerance`, `CheckRelativeTolerance`,
  `CheckMaxThreshold`, `CheckMinThreshold`, `FormatToleranceCheck` — report
  measured/expected/tolerance/unit and a deterministic PASS/FAIL message.

Thresholds live in `QualityThresholds`; defaults are plain constants in
`kDefaultQualityThresholds` (no environment or runtime detection). Tests may
copy and override a struct for documented, local exceptions:

| Threshold | Default | Meaning |
| --- | --- | --- |
| `toneFrequencyAbsToleranceHz` / `toneFrequencyRelTolerance` | `1.0 Hz` / `0.005` | pass if error <= max(abs, rel * expected) |
| `toneAmplitudeRelTolerance` / `toneAmplitudeDbTolerance` | `0.02` / `0.2 dB` | linear amplitude accuracy gate |
| `frequencyResponseMaxErrorDb` | `1.0 dB` | max absolute response error |
| `thdMaxPercent` | `1.0 %` | maximum THD |
| `aliasMaxDbRelative` | `-60.0 dB` | maximum non-harmonic peak re fundamental |
| `snrMinDb` | `60.0 dB` | minimum SNR/residual gate |
| `spectralCosineMin` | `0.99` | minimum spectral cosine similarity |
| `discontinuityMaxStep` / `discontinuityMaxClicks` | `0.5` / `0` | click/discontinuity step and count gate |

Example:

```cpp
ToneMeasurement tone = lab::testing::MeasureTone(samples, sampleRate);
ToleranceCheck report = lab::testing::CheckToneFrequency(tone, 440.0);
std::printf("%s\n", lab::testing::FormatToleranceCheck(report).c_str());
```

## Concurrency contract

`concurrency_smoke_test` (labels `smoke;concurrency`) covers the supported
contract deterministically:

- **Independent contexts on separate threads** — each thread creates, builds,
  renders, tears down, and destroys its own offline `AudioContext`. Output is
  deterministic and identical across independent contexts, including contexts
  configured at different sample rates (`44100` and `48000`).
- **Serialized use of one context** — multiple threads may share one context
  only when every render/control operation is protected by the same external
  mutex. The smoke test checks serialized render calls and serialized
  parameter-control-plus-render interactions.
- **Independent contexts do not require a global sample-rate setting** — the
  sample rate and processing graph belong to each context (except for
  process-wide resources below).

A concurrency stress fix: `AudioNodeOutput::pull` now sets `m_inPlaceBus`
before touching `bus(r)`, so a caller-owned (including stack-allocated) bus
from a previous render call/thread cannot be dereferenced on the next pull.

Unsupported patterns (do not rely on these; external synchronization is
required):

- **Unsynchronized control + render on the same context.** Code paths such as
  `AudioParam::setValue` / `AudioSetting` mutations and timeline inspection are
  not all lock-protected against the render path (`AudioParam::m_value`,
  `AudioSetting` fields/callbacks, and `AudioParamTimeline::hasValues()` are
  examples). Use one owning thread, or serialize all calls with one mutex.
- **Concurrent graph mutation/teardown on a context being rendered.** Treat a
  context as single-owner unless every operation is serialized.
- **Concurrent HRTF loading/reconfiguration or process-wide HRTF sample-rate
  switching.** `HRTFDatabaseLoader::s_loader` is a process-wide singleton and
  `AudioContext::loadHrtfDatabase` is not synchronized for concurrent loads;
  serialize HRTF load/create/destroy/recreate cycles (as exercised by
  `lifecycle_smoke_test`).
- **Concurrent Accelerate FFT setup lifecycle (Apple).** `FFTFrame::fftSetups`
  is a global raw pointer; `AudioContext::~AudioContext()` calls
  `FFTFrame::cleanup()` under `USE_ACCELERATE_FFT`. Do not destroy a context
  concurrently with other FFT-using contexts, or while another context may be
  using FFT nodes; non-FFT graphs are unaffected.
- **Concurrent default logging.** The process-global `LabSoundLog` state is not
  locked unless a lock callback is installed; install one or quiet logging
  (`log_set_quiet(1)`) in multithreaded tests/apps.

### ThreadSanitizer build hook

An opt-in CMake hook instruments the library and tests with ThreadSanitizer:

```sh
cmake -S . -B build-tsan -G Ninja \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DLABSOUND_ENABLE_TSAN=ON
cmake --build build-tsan --target concurrency_smoke_test
ctest --test-dir build-tsan -R concurrency_smoke_test --output-on-failure
```

The default build remains unchanged (`LABSOUND_ENABLE_TSAN=OFF`). On Apple
platforms, keep FFT-using contexts serialized as noted above when interpreting
TSan results.

## Node-specific wiring notes

- **Node wiring inventory (`node_wiring_smoke_test`)** — table-driven smoke
  over the 17 stable v1 node types: resolves registry name/descriptor,
  constructs the node (fixture destination for `AudioDestination`), checks
  input/output pin counts and output channel metadata, wires a minimal graph,
  renders exact finite audible frames, and tears down.
- **Noise (`Noise_1_0`, `noise_node_smoke_test`)** — scheduled source, one
  output/no inputs, must `start(when)`. `type` enum setting: White (default),
  Pink, Brown. Deterministic seeded PRNG per node; stop silences.
- **PolyBLEP (`PolyBLEP_1_0`, `polyblep_node_smoke_test`)** — scheduled source,
  one output/no inputs, must `start(when)`. `type` enum setting aligned with
  `PolyBLEPType` (Triangle default, Square, Rectangle, Sawtooth, Ramp,
  Modified_Triangle, Modified_Square, Half/Full Wave Rectified Sine,
  Triangular Pulse, Trapezoid Fixed/Variable); frequency/amplitude params
  (440 Hz / 1.0 defaults). Fixed the missing `Rectangle` entry in the enum name
  table that shifted setting-name lookups after Square.
- **SuperSaw (`SuperSaw_1_0`, `supersaw_node_smoke_test`)** — scheduled source,
  one output/no inputs, must `start(when)`. `sawCount` Integer setting (default
  1), frequency/detune params (440 Hz / 1). Internally mixes `sawCount` sawtooth
  oscillators. Fixed `stop()` by honoring the scheduler active offset/length in
  `SupersawNode::process`.
- **SFXR (`SFXR_1_0`, `sfxr_node_smoke_test`)** — scheduled source, one
  output/no inputs, must `start(when)`. `preset`/`waveType` enum settings
  (waveType Square/Sawtooth/Sine/Noise); output clamped to [-1, 1]. Tests use
  only deterministic Default preset and waveform names (not random presets).
- **ADSR (`ADSR_1_0`, `adsr_node_smoke_test`)** — one input/one output;
  source -> ADSR -> destination. `gate` AudioParam starts 0 (closed, silent);
  gate > 0 triggers envelope. Envelope times/levels and `oneShot` are settings
  (constructor defaults: oneShot true, attack 1.125, attackLevel 1, decay
  0.125, sustain 0.125, sustainLevel 0.5, release 0.125); smoke overrides with
  short times to observe attack/sustain/release and tail decay.
- **BiquadFilter (`BiquadFilter_1_0`, `biquadfilter_node_smoke_test`)** — one
  input/one output; source -> filter -> destination. `type` enum setting
  (None = bypass/pass-through, Low/High/Band Pass, shelves, Peaking, Notch,
  All Pass; default Low Pass), frequency (350), Q (1), gain (0), detune (0)
  params. Fixed `FilterType::NONE` to explicitly copy input to output instead
  of leaving stale coefficients from the previous type.
- **Convolver (`Convolver_1_0`, `convolver_node_smoke_test`)** — one input/one
  output; source -> convolver -> destination. Supply a synthetic impulse via
  `setImpulse(bus)` (clones/scales it and starts the scheduled node);
  `normalize` Bool setting defaults true. Kernel has internal 8192-frame
  partition latency, so smoke renders past that; normalize=false preserves
  impulse/source level versus normalized scaling. Tail drains after source stop.
- **Delay (`Delay_1_0`, `delay_node_smoke_test`)** — one input/one output;
  source -> delay -> destination. `delayTime` Float setting in seconds (default
  0 = pass-through; max 2 s by default constructor arg), smoothed/clamped by the
  kernel. Smoke verifies exact delay boundary at 10 ms (480 frames at 48 kHz),
  buffered tail after source stop, and restart freshness.
- **DynamicsCompressor (`DynamicsCompressor_1_0`,
  `dynamicscompressor_node_smoke_test`)** — one input/one output; source ->
  compressor -> destination. Params: threshold (-24 dB), knee (30), ratio (12),
  attack (0.003), release (0.25), plus reduction readback; smoke checks finite,
  audible, bounded output and parameter updates/stop/restart.
- **PeakComp (`PeakComp_1_0`, `peakcomp_node_smoke_test`)** — one input/one
  output; source -> PeakComp -> destination. Params: threshold (0 dB), ratio
  (1), attack (ms), release (ms), makeup (dB), knee (0..1); defaults are neutral
  (though threshold-dB path uses pow(10, 0.05*v) with 0 -> 1). Smoke checks
  default/finite bounded output, parameter sweep, stop silence, restart.
- **Gain (`Gain_1_0`, `gain_node_smoke_test`)** — one input/one output; source
  -> gain -> destination. `gain` param default 1.0 (unity); modulation is an
  output connected to the gain AudioParam and sums with intrinsic value. Note
  GainNode de-zippers gain changes, so smoke checks settled tail after change.
- **StereoPanner (`StereoPanner_1_0`, `stereopanner_node_smoke_test`)** — one
  stereo input/one stereo output (`outputChannels = 2`). `pan` param range
  [-1, 1] default 0 (center). Stereo source is built from two constants merged
  by ChannelMergerNode(2); center passes L/R through, pan -1 sums toward left
  and silences right, pan +1 sums toward right and silences left. Fixed pan
  descriptor default from 0.5 to 0 and min from 0 to -1.
- **AudioDestination (`AudioDestination_1_0`, `audiodestination_node_smoke_test`)**
  — terminal sink with one input and the fixture's offline null-device
  destination; the registry factory returns null by design because a device is
  required, so this fixture supplies the destination node as node-under-test.
  Smoke verifies offline `AudioDevice_Null`, stereo capture, exact/accumulated
  frames, sampling-info frame count, source-stop silence, teardown/restart.
- **Graph wiring (`graph_wiring_smoke_test`)** — exercises source ->
  processor -> destination chains, fan-in (summing two sources into one input)
  and fan-out/fan-in across `GainNode` branches, output -> `AudioParam`
  modulation, parameter and setting changes, exact multi-call frame accounting,
  reset/stop silence, clean wiring-failure reporting via fixture `connect()`,
  and offline null-device execution.
- **Oscillator (`Oscillator_1_0`, `oscillator_node_smoke_test`)** — scheduled
  source with one output and no inputs; `type` is an enum setting (`Sine`,
  `FastSine`, `Square`, `Sawtooth`, `Falling Sawtooth`, `Triangle`, `Custom`)
  and `frequency`, `detune`, `amplitude`, `bias` are parameters. It must be
  started with `start(when)` before rendering (an unstarted oscillator is
  silent). The default graph connects output 0 directly to the destination.
  See `oscillator_node_smoke_test.cpp` for registry defaults, waveform smoke,
  frequency/amplitude checks, start/stop silence, teardown, and restart.
- **SampledAudio (`SampledAudio_1_0`, `sampledaudio_node_smoke_test`)** —
  scheduled source with one output and no inputs. Assign playback content with
  `setBus(bus)` (bus loaded from a fixture asset via `loadAudioAsset`) and queue
  playback with `start(when)` / `schedule(when, ...)`; both feed an internal
  queue consumed on render. `playbackRate`, `detune`, and `dopplerRate` are
  parameters and `sourceBus` is a bus setting. Output conforms to the source
  bus channel count and resamples when source/context rates differ. Missing
  assets fail loading cleanly and render silence. See
  `sampledaudio_node_smoke_test.cpp` for defaults, default playback and tail
  silence, delayed schedule, loop count, stop silence, teardown, and missing
  asset recovery. A smoke-found defect where `stop()` did not silence active
  schedules was fixed in `SampledAudioNode::process` (honor the scheduler's
  active offset/length).
- **Panner (`Panner_1_0`, `panner_node_smoke_test`)** — processor with one
  mono/stereo input and one stereo output; configure the fixture with
  `outputChannels = 2`. Minimal graph is mono source -> panner (EqualPower) ->
  stereo destination. Position/orientation/velocity are AudioParams; panning
  and distance models/values are AudioSettings. Listener defaults to origin
  facing -Z with +Y up; +X pans hard right, -X hard left, origin is an
  equal-power center, and the default inverse distance model attenuates with
  distance. See `panner_node_smoke_test.cpp` for defaults, position panning,
  distance attenuation, source stop silence, unconnected-input silence,
  teardown, and restart. A smoke-found origin-panning defect (normalizing the
  zero source-listener vector before the degenerate check produced NaNs and
  hard-right panning) was fixed in `PannerNode::getAzimuthElevation`.
- **PWM oracle (`PWM_1_0`, `pwm_node_oracle_test`, labels `oracle;node;pwm`)**
  — independent oracle suite using `NodeTestFixture` + `AudioQuality`:
  analytic DC-modulator duty law (`mean = -2/pi*asin(Vm/Ac)`), independent
  sampled-sine comparator reference with test-side FFT comparison of carrier
  and `fc +/- fm` sidebands across frequency/amplitude sweeps, modulator
  amplitude sweep, carrier frequency sweep (`4/pi` square-wave fundamental and
  transition counts), carrier-only pass-through against an analytic sine,
  truth table/strict `>` comparator semantics, duplicate-edge idempotence,
  modulator disconnect/pass-through, missing-input/regression safety, bounded
  +/-1/no-NaN output, sample-rate sweeps (44.1/48/96 kHz), and render-quantum
  invariance (128/64/32/16/8 frames sample-identical).
- **PWM (`PWM_1_0`, `pwm_node_smoke_test`)** — two inputs (0 = carrier,
  1 = modulator) and one output. Both are optional at runtime: no carrier
  yields silence, carrier-only passes the carrier through unchanged, and
  carrier + modulator emits the comparator output (+1/-1). The fixture
  scenario wires scheduled OscillatorNodes and starts them; stop silence is
  checked on the carrier-only graph (with both inputs connected and silent the
  comparator feedthrough is a constant -1 rather than silence). See
  `pwm_node_smoke_test.cpp` for registry defaults, pass-through diff against
  an analytic sine, comparator level checks, missing-carrier silence,
  start/stop, teardown, and restart. The legacy `pwm_node_test.cpp` retains
  spectrum/sideband coverage.
