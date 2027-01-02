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
| `support/ReferenceOracle.{h,cpp}` | Loader/converter for checked-in independent CSV reference exports used by spec/cross-implementation oracle tests |
| `support/GoldenCorpus.{h,cpp}` | Versioned golden-corpus manifest/metrics JSON loaders/writers, deterministic waveform/spectral metrics, and audio/metric tolerance comparisons |
| `golden/v1/` | Checked-in versioned golden corpus: `manifest.json`, `metrics.json`, and short per-scenario WAV captures |
| `sanitizers/README.md` | Sanitizer triage/waiver policy and current findings log |
| `reference_data/` | Independent NumPy/analytic reference exports (W3C/analytic formulas) loaded by tests; regenerate with `tools/generate_reference_exports.py` |
| `tools/generate_reference_exports.py` | Offline generator for `reference_data/` (Python 3 + NumPy dev-time only; no test runtime dependency) |
| `tools/refresh_golden_corpus.sh` | Convenience script to refresh `golden/v1` and stamp the current git commit into the manifest |
| `assets/` | Small checked-in codec fixtures (`ref_440.flac`, `.mp3`, `.opus`, `voice_excerpt.ogg`) for media I/O tests |
| `tools/generate_audio_io_assets.sh` | Regenerates the codec fixtures with ffmpeg (dev-time only; no runtime dependency) |
| `manual/HRTF_LISTENING.md` | Manual/subjective HRTF listening checklist (explicitly not run in CI) |
| `manual/REALTIME_DEVICE_SMOKE.md` | Manual per-platform real audio-device smoke checklist/evidence template (explicitly not run in CI) |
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
- Reference comparisons (reusable for spec/cross-implementation oracles):
  `ReferenceComparison compareCapturedToReference(const AudioBus&, tolerance,
  capturedOffset = 0)`, overload for loaded `ReferenceExport`, and convenience
  assertions `expectCapturedMatchesReference(...)` /
  `expectCapturedMatchesSamples(expected, tolerance, label, channel = 0,
  capturedOffset = 0)`. `ReferenceComparison` reports `formatMatch`,
  `comparedFrames/Channels`, `maxAbsError`, `rmsError`, `tolerance`, `passed`,
  and an error diagnostic; `capturedOffset` skips a known node latency (for
  example Convolver's 8192-frame partition latency). Load exports with
  `LoadReferenceExport(path, export, error)` from
  `support/ReferenceOracle.h`.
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
  `lifecycle_smoke_test` and `hrtf_loader_regression_test`). Loader lifetime is
  now shared across owning contexts (`weak_ptr`-tracked singleton), but
  concurrent loads still require external serialization.
- **Concurrent Accelerate FFT setup lifecycle (Apple).** `FFTFrame::fftSetups`
  is a global raw pointer; `AudioContext::~AudioContext()` calls
  `FFTFrame::cleanup()` under `USE_ACCELERATE_FFT`. Do not destroy a context
  concurrently with other FFT-using contexts, or while another context may be
  using FFT nodes; non-FFT graphs are unaffected.
- **Concurrent default logging.** The process-global `lab::LabSoundLog` state is not
  locked unless a lock callback is installed; install one or quiet logging
  (`lab::log_set_quiet(1)`) in multithreaded tests/apps. Timestamp conversion is
  thread-safe (`localtime_r`/`localtime_s`) and quiet logging with no file/write
  sink returns before formatting, but logger configuration/lock setup still
  requires external synchronization. The logger API lives in `lab::` and the
  macros use the global `LAB_LOG_` prefix; the default level is `WARN`
  (`lab::LOGLEVEL_WARN`). Library code routes diagnostics through
  `LAB_LOG_*`/`lab::LabSoundLog` (no direct stdout/iostream writes); scheduler
  state transitions are `LAB_LOG_TRACE` and are suppressed by
  `lab::log_set_level`/quiet.

### Sanitizer build configurations and waiver policy

Four opt-in CMake hooks instrument the library and tests (GCC/Clang
toolchains; default build unchanged/all OFF):

- `LABSOUND_ENABLE_ASAN` — AddressSanitizer
- `LABSOUND_ENABLE_UBSAN` — UndefinedBehaviorSanitizer (`-fno-sanitize-recover=all`)
- `LABSOUND_ENABLE_LSAN` — standalone LeakSanitizer (requires compiler
  support for `-fsanitize=leak`; not available on Apple Clang)
- `LABSOUND_ENABLE_TSAN` — ThreadSanitizer

```sh
# ASan + UBSan
cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DLABSOUND_ENABLE_ASAN=ON -DLABSOUND_ENABLE_UBSAN=ON
cmake --build build-asan -j
ASAN_OPTIONS=abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
    ctest --test-dir build-asan --output-on-failure

# LeakSanitizer (Linux/GCC or Clang)
cmake -S . -B build-lsan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DLABSOUND_ENABLE_LSAN=ON
cmake --build build-lsan -j
LSAN_OPTIONS=report_objects=1:exitcode=23 \
    ctest --test-dir build-lsan --output-on-failure

# ThreadSanitizer
cmake -S . -B build-tsan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DLABSOUND_ENABLE_TSAN=ON
cmake --build build-tsan -j
TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1 \
    ctest --test-dir build-tsan --output-on-failure
```

`.github/workflows/sanitizers.yml` runs ASan+UBSan on Ubuntu and macOS,
standalone LSan on Ubuntu, and TSan on Ubuntu with the full CTest suite. On
Apple platforms, keep FFT-using contexts serialized as noted above when
interpreting TSan results. The pinned libnyquist revision includes the
`ScanForChunk` WAV bounds fix (the idempotent `cmake/patch_libnyquist.cmake`
remains as a compatibility fallback) plus WAV encoder, Ogg Vorbis, and failed
FLAC-init leak fixes; no sanitizer suppression/waiver is currently active.

Triage and waiver policy (full details and current findings log in
`tests/sanitizers/README.md`): fix LabSound-owned findings, prefer a minimal
documented idempotent patch for third-party findings, and treat platform
limitations with platform equivalents (for example Linux LSan + macOS
`leaks` instead of Apple `-fsanitize=leak`). Waivers must be minimal,
auditable, owned, linked to an issue, scoped to the tool/configuration, and
reviewed on dependency upgrades; blanket disabling or global suppressions
are not allowed.

## Realtime callback path audit

`realtime_callback_audit_test` (labels `rigor;realtime;callback;threading;audit`)
is a headless audit of the device callback/transport path. It uses the real
offline `AudioDevice_Null`, the real `AudioDevice_Mockaudio` backend, and a
test-local deterministic callback device (`AuditDevice`) that models bounded
128-frame quantum splitting without opening audio hardware:

- **Null/offline transport (`AudioDevice_Null`):** `startOfflineRendering()`
  starts the device; `offlineRender()` advances exact frame/time accounting and
  `AudioContext::update()` dispatches queued offline events on **every** rendered
  quantum (previously only the first); `suspend()`/`resume()`, destination
  `reset()`, and `backendReinitialize()` update `isRunning()` deterministically
  (idempotent repeated suspend/resume); `suspend()`/`resume()` before a
  destination exists and after `close()` are safe; timing queries return zero
  after `close()` when no destination is attached. `AudioDevice_Null::render()`
  reports 0 frames and leaves caller buffers untouched. Documented limitation:
  the explicit offline render driver ignores NullDevice transport state, so
  `offlineRender()` still advances time while suspended.
- **MockAudio backend:** real `AudioDevice_Mockaudio` start/stop/`isRunning()`
  state, queued connect resolution on render, interleaved stereo clipping to
  `[-1, 1]`, suspend rejecting render (returns 0, leaves output untouched) and
  resume restarting, capture-buffer-full flipping `isRunning()` false and
  rejecting later render, and WAV output written from the callback when the
  buffer fills (documented callback-path file-I/O limitation). Fixes: render no
  longer double-counts frames (`rendered += 128` plus copied samples), render
  buses are preallocated, and transport state/buffer-full flags are atomic.
- **Bounded callback processing, transport and stats (`AuditDevice`):**
  callbacks requesting arbitrary frame counts (`1, 17, 64, 127, 128, 129, 255,
  1000`) are split into bounded `<= ceil(frames/128)+1` processing quanta with
  exact remainder buffering; output guard canaries prove writes stay exactly
  within the requested interleaved buffer; output is finite/continuous/accepted
  across callback splits. Transport frame/time/rate is exact
  (`frame == renderedQuanta * 128`, `time == frame / rate`), including across
  fractional callbacks, and matches the lock-free destination sampling snapshot.
  Test-device stats cover callback/requested/rendered frames, rendered quanta,
  peak (pre-clip), clipped samples, non-finite samples, underrun callbacks /
  zero-filled frames, stopped callbacks, and remainder state. Suspend rejects
  callbacks with zero-fill and freezes transport; resume continues from the
  exact frame count; a hot graph (`0.8 * 3.0 = 2.4`) reports peak `2.4`, counts
  every clipped channel sample, and outputs hard-limited `+1.0`.
- **Control-vs-render thread contract:** a dedicated callback thread renders
  continuously while a control thread queues `connect()`/`disconnect()` graph
  edits, enqueues 64 events, and repeatedly adds/removes an automatic pull node.
  Queued connects apply on the callback thread; summed (`0.25 + 0.5 = 0.75`) and
  disconnected levels converge to expected values; all events dispatch on the
  context update thread (never on the callback or control thread); no deadlocks
  or TSan reports. Suspend/resume device transport state is atomic.
- **Callback allocation audit:** test-local global `operator new`/`delete`
  instrumentation counts C++ heap allocations on the callback thread. After
  warm-up, a representative 4-node graph
  (`Oscillator -> BiquadFilter -> Gain -> StereoPanner -> destination`) performs
  **zero C++ heap allocations over 16 steady-state callbacks**. The audit
  self-tests its counter first. Caveats documented under realtime limitations
  below: C `calloc` in `AudioArray` is outside the operator-new counter;
  runtime graph edits/connection fades, channel-count changes, WaveShaper
  oversampling/curve swap, Convolver impulse swap, RecorderNode /
  TextureRecorderNode / SpectralMonitor, and SampledAudioNode scheduling can
  allocate or lock on the callback thread.

### Realtime limitations and manual device smoke

The following are current library limitations, not covered as pass criteria in
headless CI:

- **No public underrun/peak/transport counter API.** The public transport
  surface is `AudioDevice::isRunning()`, `SamplingInfo` published atomically by
  `AudioDestinationNode::getSamplingInfo()` (value snapshot), and
  `AudioContext::currentTime()/currentSampleFrame()/predictedCurrentTime()/sampleRate()`.
  RtAudio ignores its callback `status` argument; miniaudio's data callback does
  not inspect underrun flags; backends hard-clip output via `vclip` but do not
  expose peak/clip/underrun statistics. The `AuditDevice` stats in the test are
  a deterministic harness contract; per-platform hardware evidence must record
  audible dropouts/peaks manually.
- **Not hard realtime/wait-free.** Even in steady state the callback acquires
  the context render mutex (`ContextRenderLock::m_renderLock`) and
  parameter-timeline evaluation uses a non-blocking `try_lock` per parameter.
  Graph edits (`connect`/`disconnect`/pending fade), automatic-pull list
  updates (`m_updateMutex`), channel-count changes (`AudioBus` allocation),
  WaveShaper/Convolver/RecorderNode/TextureRecorderNode/SpectralMonitor locks
  and data mutations, and event enqueue (`onended` -> lock-free queue push plus
  `cv.notify_all()` wake) can lock/allocate/syscall on the callback thread.
  Keep graph topology and heavy allocation on the control side; avoid blocking
  callbacks.
- **Control-thread mutation contract.** Queue-based realtime `connect()`,
  `disconnect()`, `connectParam()`, `disconnectParam()`, `enqueueEvent()`,
  `addAutomaticPullNode()`/`removeAutomaticPullNode()`, and
  `suspend()`/`resume()` are exercised concurrently with rendering. Direct
  unsynchronized `AudioParam`/`AudioSetting` mutation while rendering remains
  unsupported (existing concurrency contract section): use the timeline
  scheduling API or serialize externally. Creating/destroying contexts, HRTF
  loading, and FFT teardown remain serialized application responsibilities.
- **Update thread lifecycle.** The realtime update thread now stays alive until
  `close()`/destruction (previously it exited as soon as audio time did not
  advance, breaking event dispatch after suspend/resume). `close()` stops and
  joins it; events queued after close are not dispatched; `suspend()`/`resume()`
  only control device transport. Offline contexts dispatch events synchronously
  from `update()` during explicit rendering and ignore `suspend()` for time
  progression.
- **Backend-specific constraints.** RtAudio keeps a process-global `RtAudio`
  context (one realtime RtAudio context/device at a time; concurrent creation or
  destruction is unsupported). miniaudio reference-counts its shared context and
  serializes device enumeration with a mutex; its capture ring drops input on
  overflow without reporting underrun stats. `AudioDevice_Mockaudio` is a
  test/dev backend (capture file I/O and WAV write inside `render`, no input
  capture). RtAudio/miniaudio/mock transport now uses exact frame accounting
  (the previous epoch-bit-in-frame-count drift was fixed), and initial callback
  buses are preallocated; RtAudio can still reallocate if a callback delivers
  more than 128 frames.
- **Hardware smoke evidence required.** Headless tests do not prove a real
  device/driver works. Required per-platform device checks (device enumeration,
  start/audible output, clipping, suspend/resume, lifecycle stress,
  reinitialize/route change, runtime graph updates, multi-context input,
  long soak) and the evidence template are in
  `tests/manual/REALTIME_DEVICE_SMOKE.md`.

## Soak lifecycle coverage

`soak_lifecycle_test` (labels `rigor;soak;lifecycle`) provides long-run
coverage with configurable iteration counts via environment variables
(`LABSOUND_SOAK_CYCLES` default 16, `LABSOUND_SOAK_CLIP_CYCLES` default 8,
`LABSOUND_SOAK_HRTF_CYCLES` default 3, `LABSOUND_SOAK_RENDER_BLOCKS` default
64):

- repeated fresh-context graph create → render → live parameter changes →
  processor reset → scheduled-source stop/silence tail drain → destroy cycles,
  checked deterministic against the first cycle;
- repeated audio clip load/unload cycles alternating assets plus same-node
  `setBus` clip reloads;
- repeated HRTF load/render/destroy cycles across 44.1/48 kHz plus a
  same-context failed→valid HRTF reload;
- sustained multi-block rendering with live oscillator/filter/gain/panner
  changes;
- RSS growth guards after warm-up (64 MB graph/clip budget, 128 MB HRTF
  budget, skipped in sanitizer builds because sanitizer quarantine/metadata
  changes RSS behavior) and open-file-descriptor growth guards (fail if FDs
  grow by more than 4 after warm-up).

## Regression coverage (historically fixed defects)

These tests pin previously fixed upstream/workaround defects:

- **HRTF loader singleton lifetime (`hrtf_loader_regression_test`, labels
  `rigor;regression;hrtf`)** — failed loads report `isLoaded()==false`, leave
  `defaultHRTFDatabase()` null, and make HRTF `PannerNode` safely fall back to
  finite silence; missing→valid and valid→missing→valid on the same context
  replace loaders cleanly (old loader destruction cannot clobber the new static
  pointer); loading the same valid path twice reuses the loaded singleton; and
  repeated context create → load → render → destroy → recreate cycles at 44.1
  and 48 kHz render finite/audible HRTF audio, then clear the static pointer and
  release ownership. Fixes: `MakeHRTFLoaderSingleton` now returns a
  `shared_ptr` backed by a `weak_ptr` and only reuses a loaded loader whose
  sample rate and search path match (otherwise it creates a fresh loader
  instead of leaking one and overwriting the raw pointer); the destructor
  clears `s_loader` only if it still points to that loader; `isLoaded()`
  requires loaded files; `AudioContext::loadHrtfDatabase` always stores the
  shared loader on the context; and `PannerNode` re-checks availability after
  waiting so a failed empty database cannot construct a throwing panner.
  The same test covers `AudioContext::loadHrtfDatabase(HRTFResourceLoader)`:
  a custom callback receives bare IRCAM resource filenames, loads a
  context-owned database without replacing the path-based process singleton,
  renders finite/audible HRTF output, releases on teardown, and returns
  `false`/safe silence when the callback yields no resources. (Harvested
  concept from `juliusikkala/LabSound` commit `873438f0`, adapted to the
  current singleton lifetime model; `HRTFPanner` now receives its context's
  loader instead of looking up the process-global default.)
- **AudioBus mono mixdown (`audiobus_mono_mix_regression_test`, labels
  `rigor;regression;audiobus`)** — stereo/multi-channel mixing with leading
  silence and unequal channels averages matching sample indices into mono,
  preserves frame count/sample rate and source data, returns independent mono
  copies, and routes same-rate `createBySampleRateConverting(..., mixToMono)`
  through the same path. Locks the fix for the old indexed-channel/frame
  collapse.
- **RecorderNode stereo capture (`recorder_node_regression_test`, labels
  `rigor;regression;recorder`)** — extracted recording buses preserve distinct
  stereo channels (no left-channel duplication), exact chunked frame lengths
  and sample rate; extracted buses remain valid across later renders, further
  extractions, and `reset`; pass-through output keeps stereo; `mixToMono`
  averages matching indices; and the custom `AudioStreamConfig` constructor
  path preserves stereo/length/configured sample rate. Fix:
  `createBusFromRecording(false)` now copies `m_data[i].data()` per channel
  (previously copied `m_data[0]` into every channel) and uses the actual
  recorded channel count; empty captures return null cleanly.
- **DiodeNode bus output (`diode_node_regression_test`, labels
  `rigor;regression;node;diode`)** — the registered `Diode` node now exposes one
  input and one bus output (`initialChannelCount=1`), follows mono/stereo input
  channel counts, and can drive a downstream processor; the BBC ring-modulator
  diode curve baseline (`vb=0.2`, `vl=0.4`, distortion scaling, rectifying
  symmetric monotonic values) and `distortion`/`vb`/`vl` settings are locked by
  exact curve-value checks. Fix: `DiodeNode::desc()` initial channel count was
  `0` (inherited `WaveShaperNode` descriptor constructor only adds an input),
  leaving the node unconnectable downstream.
- **ClipNode/PowerMonitorNode bus outputs (`clip_powermonitor_regression_test`,
  labels `rigor;regression;node;clip;powermonitor`)** — both nodes expose one
  input and one output pin, follow mono/stereo input channel counts, and work
  downstream (`Clip` hard-clip/TANH shaping and `PowerMonitor` exact
  pass-through/dB). Fixes: descriptors used `initialChannelCount=0`;
  `ClipNode`'s processor loop refreshed destination channel count after resize
  and clamps source channel index; `PowerMonitorNode` resizes its output to the
  input channel count and clamps power before computing RMS/dB so silent/low
  input yields finite dB rather than `-inf`; monitor-only automatic-pull mode
  remains supported.
- **Gain negative range (`gain_range_regression_test`, labels
  `rigor;regression;node;gain`)** — `GainNode::desc()` now declares
  `gain` range `[-10000, 10000]` (default `1.0`) instead of `[0, 10000]`,
  matching supported negative phase-inversion DSP: `-1` exact sign inversion
  (constant and sine negation), `-2` scaling, `0` silence, and finite `-10000`
  boundary behavior are checked against both static and registry descriptors.
- **DynamicsCompressor mixed-channel fan-in
  (`dynamicscompressor_fanin_regression_test`, labels
  `rigor;regression;node;dynamicscompressor`)** — direct two-source stereo
  fan-in (two stereo merger branches and two stereo Gain branches of one
  source), stereo+mono fan-in, and three-source mixed fan-in render safely with
  exact frames, finite/bounded/audible stereo output, aligned compressor output
  channel count, independent stereo channel processing, and deterministic fresh
  renders. Fixes: `AudioNodeInput::pull` now pulls connected outputs before
  sizing the multi-connection summing bus so lazy channel widths (e.g.
  `ChannelMergerNode`) are reflected; `DynamicsCompressorNode::process` uses the
  actual active input bus channel count instead of a stale pre-check count; and
  `DynamicsCompressor::process` sizes its channel arrays to the common
  source/destination channel count and zeroes any extra destination channels
  instead of indexing out of bounds.
- **WaveShaper oversampling/curve contract and buzz diagnosis
  (`waveshaper_node_regression_test`, labels
  `rigor;regression;node;waveshaper;quality;dsp`)** — construction/pin shape,
  curve-index mapping for endpoints/out-of-range values, asynchronous copy-on-set
  curve updates, stereo channel-count following, partial-quantum NONE mode,
  non-finite input sanitization, identity-curve and hard-clip FFT diagnosis
  through NONE/2X/4X oversampling, mid-stream mode switching, and concurrent
  `setCurve` updates during rendering. Fix: `UpSampler::process()` left the last
  odd sample of every 128-frame block unwritten, retaining stale data in the
  shared temp buffer and creating a periodic high-frequency buzz/spurious FFT
  spectrum when 2X/4X oversampling was enabled (the symptom reported in #202);
  all odd samples are now written. `WaveShaperNode::processCurve` also clamps
  finite inputs before curve-index scaling and maps non-finite input frames to
  zero rather than casting NaN/Inf to an integer index. Oversampling uses the
  fixed 128-frame render quantum buffers; curve swaps remain mutex-protected.
- **SampledAudio exact scheduling/resampling/channel width
  (`sampledaudio_scheduling_regression_test`, labels
  `rigor;regression;node;sampledaudio`)** — exact sample starts for `start()`
  (absolute context time, including after 10 minutes with double-precision
  times) and relative `schedule()` (including starts in the past), two starts
  in one quantum, mid-quantum `stop()` masking, partial-quantum resampler
  playback at rates 0.5/1.5 from a non-zero offset without truncation/erasing
  overlapping instances, mono default channel width so connecting silent
  sources does not change panner mix level, stereo source broadening on the
  first quantum (direct and through gain), a six-channel source widening from
  the mono descriptor (invalidating an initial in-place bus and preserving all
  channels through `ChannelSplitter`/`ChannelMerger` swap routing; plumbing
  regression only, not a broader multichannel support claim), and
  post-context-destruction scheduling no-ops with the
  `AudioContextInterface` weak guard retained.
  `clearSchedules()` preserves a pending `setBus` operation while still
  cancelling pending starts, and one-shot clip completion transitions the
  scheduler out of playing (`FINISHING`), dispatches `onEnded` exactly once,
  and allows a later restart. Fixes: absolute frame-based start tracking with
  `double` start/stop/schedule signatures, resampler
  `output_frames`/increment handling and no remainder zeroing,
  `AudioNodeOutput::setNumberOfChannels` in-place bus invalidation (already
  fixed earlier), SampledAudio descriptor `initialChannelCount=1`, and
  harvested `clearSchedules`/finish fixes from `juliusikkala/LabSound`
  commits `459ecc7c` and `50331e25`.
- **AudioNodeOutput scratch/render buses (`nodeoutput_scratch_regression_test`,
  labels `rigor;regression;nodeoutput`)** — consecutive offline destination
  renders with a reused destination bus, alternating stack buses, and a
  heap-allocated bus freed/replaced between calls produce exact finite output
  without stale in-place writes; sample rate is stamped on reused/fresh
  destination buses on every call; mono→mono uses the destination in-place bus;
  mono→stereo and fan-out > 1 fall back to the node's internal bus with the
  context sample rate and copy/upmix correctly. Fix: `pull_graph` now stamps the
  context sample rate on the destination render bus, so the non-in-place copy
  path leaves a reused/fresh destination bus with the correct rate (previously
  only the in-place pull path stamped it). Locks the earlier in-place bus
  pointer-ordering fix as well.

## Parameter sweep rigor matrix

`parameter_sweep_rigor_test` (labels `rigor;parameter;sweep;nodes`) exercises
the 17 stable v1 node types across sample rates (`44.1/48/96 kHz`), render
quantum sizes (`128/64/32/17`, including partial quanta), mono/stereo layouts
(mono→mono, stereo→stereo, and stereo→mono), AudioParam descriptor
minimum/maximum plus finite out-of-range values, numeric/enum setting edge
values, NaN/Inf parameter and audio-input injection, reset mid-render, and
scheduled-source stop boundaries (quantum boundary and mid-quantum) plus
non-finite start times. All finite cases assert exact frame/channel counts,
finite/bounded/deterministic output; known node-specific risks/deviations are
recorded and asserted as documented:

- **Parameter NaN/Inf vs finite out-of-range:** `AudioParam::setValue` rejects
  NaN/±Inf and leaves the prior finite value and output unchanged for all
  parameterized stable nodes. Finite out-of-range values are accepted (no
  descriptor clamping at the API boundary); all tested values remain
  finite/bounded, with engine-specific internal clamps (e.g. SFXR output ≤1).
  `AudioSetting::setFloat` has no non-finite check, so non-finite numeric
  settings remain an open API risk; the sweep tests finite setting edges only.
- **SFXR zero-length envelopes:** descriptor minimum `sustain=0` or `decay=0`
  triggers the documented baseline division-by-zero NaN transition frames
  (1 NaN frame for `sustain=0`, 2 for `decay=0`); finite samples stay clamped
  ≤1. Other SFXR parameter extremes are finite. SFXR random presets use libc
  `rand()` and are checked for finite/bounded/clamped invariants only; default
  waveform/parameters are deterministic.
- **Audio-signal NaN/Inf injection:** injecting NaN/+Inf/−Inf samples into a
  mono input bus never crashes and produces a deterministic output pattern,
  but propagation is node-specific:
  - injected-frame propagation only (finite everywhere else):
    `AudioDestination`, `Gain`, `Delay` (non-finite shifted by its delay time;
    fractional interpolation can spread a bad sample to one adjacent frame),
    `StereoPanner`, `Panner`, `ADSR`, `PeakComp`;
  - sticky state poisoning: `BiquadFilter` turns all output non-finite from the
    first injected frame onward; `DynamicsCompressor` does so after its fixed
    288-frame pre-delay; `Convolver` does so from its 8192-frame partition
    latency onward (block convolution smears the bad input across the block);
  - `PWM` sanitizes/clamps non-finite modulation inputs to finite bounded
    output.
  These are recorded as node-specific risks rather than sanitized globally.
- **Other node-specific risks/edges:** `PeakComp` threshold descriptor range is
  inverted (`min=0`, `max=-1e6`; the sweep sorts numeric bounds for its
  min/max/out-of-range cases); `Panner` panning-mode enum names are mislabeled
  (`Linear/Inverse/Exponential` in the descriptor for panning models) and enum
  index 0 maps to unsupported `PANNING_NONE` and throws from the setting
  callback (valid `1` EqualPower and `2` HRTF-unavailable fallback are safe);
  `Delay.delayTime` clamps finite out-of-range values to `[0, maxDelay]`;
  `SuperSaw.sawCount=0` is finite silence; `Oscillator` type `None` and
  `Custom` without an attached `PeriodicWave` produce finite silence (with a
  wave attached, `Custom` renders the band-limited tables); ADSR zero numeric
  settings remain finite. Invalid setting indices are rejected by
  `AudioSetting`.

## Spec-derived and cross-implementation reference oracles

`spec_cross_impl_oracle_test` (labels `oracle;rigor;spec;crossimpl`) uses the
reusable fixture comparison helpers and independently generated NumPy/analytic
exports under `tests/reference_data/` (generated by
`tests/tools/generate_reference_exports.py`; the test suite has no Python/NumPy
runtime dependency). Exported references include oscillator ideal waveforms,
Gain sine scaling, Biquad lowpass/peaking impulse responses, StereoPanner
mono/stereo equal-power gains, fractional Delay impulse taps, Panner
equal-power/inverse-distance gains, and direct NumPy convolution.

**Spec-backed versus LabSound-specific behaviors:**

- **W3C Web Audio / analytic spec-backed:**
  - `GainNode`: linear `y = g*x` law and constant/automated gain scaling (the
    de-zippering smoothing constant and block smoothing details are
    LabSound-specific).
  - `OscillatorNode`: `SINE` matches `sin(2*pi*f*n/sr)` ideal formula. Since
    `OscillatorNode` became a thin subclass of `PolyBLEPNode`, `SQUARE`,
    `SAWTOOTH` (mapped to PolyBLEP RAMP), and `TRIANGLE` match independent
    analytic PolyBLEP band-limited references rather than the ideal naive
    exports in `reference_data/` (residual PolyBLEP aliasing applies).
    `FAST_SINE` maps to `SINE` and `FALLING_SAWTOOTH` maps to the LabSound
    PolyBLEP falling-saw waveform. `CUSTOM` renders an attached W3C-style
    `PeriodicWave` via `OscillatorNode::setPeriodicWave()`; waves can be made
    through `AudioContext::createPeriodicWave()` or directly with
    `PeriodicWave`, support `disableNormalization`, and use FFT-generated
    band-limited tables with pitch-range interpolation. Standard waveform
    mappings remain LabSound-specific deviations from W3C PeriodicWave tables.
  - `BiquadFilterNode`: low/high/band-pass, shelves, peaking, notch, all-pass
    coefficient formulas follow the W3C/WebKit biquad table; `FILTER_NONE`
    bypass is a LabSound extension, and per-block de-zippered coefficient
    updates are implementation-specific. W3C `lowshelf`/`highshelf` fix the
    shelf slope at `S=1` and therefore ignore `Q` (and are flat at the default
    `gain=0`); this behavior is pinned by tests. `LOWSHELF_Q`/`HIGHSHELF_Q`
    are LabSound extensions using the `alpha_Q = sin(w0)/(2Q)` shelf variant
    proposed in the still-open W3C shelf-Q discussion
    (WebAudio/web-audio-api#2428), preserving the standard types unchanged.
    `getFrequencyResponse` evaluates the current parameter values for every
    filter type, returns NaN outside `[0, sampleRate/2]`, and rejects
    mismatched array lengths.
  - `StereoPannerNode`: mono and stereo equal-power pan formulas and `[-1,1]`
    clamping match the W3C spec.
  - `PannerNode`: EqualPower azimuth pan law and linear/inverse/exponential
    distance models (reference-distance clamp and max-distance clamp) and cone
    angle gain follow W3C/OpenAL formulas. HRTF loader/DSP availability and
    panning-mode diagnostic quirks are LabSound-specific.
  - `DelayNode`: sample delay line with fractional linear interpolation and
    delay-time clamping to `[0, maxDelayTime]`; the first-sample delay snap,
    de-zippering approach, and setting-vs-AudioParam API are LabSound-specific.
  - `AudioDestinationNode` / `AudioBus`: W3C speaker channel mix rules
    (mono→stereo duplication, stereo→mono `0.5*(L+R)`, multi-channel mixdown);
    offline frame accounting/sampling-info advancement is LabSound-specific.
  - `ConvolverNode`: linear convolution result matches direct NumPy
    convolution; the fixed 8192-frame partition latency and normalization
    calibration (`GainCalibration -58 dB`, 44100 scaling, `MinPower`) are
    LabSound/WebKit-specific baseline details.
- **LabSound-specific or ad hoc baseline (not W3C spec-backed):** `ADSRNode`
  (piecewise-linear analytic envelope reference), `SfxrNode`, `PeakCompNode`,
  `DynamicsCompressorNode`, `NoiseNode` (PRNG spectra), `PolyBLEPNode`,
  `SupersawNode`, `PWMNode`, `SampledAudioNode` scheduling/grain/resampler
  semantics, HRTF loader/HRTF panning path, and registry/descriptor quirks
  (for example Panner panning-mode enum labels). These are validated by their
  analytic/baseline oracles and characterization tests rather than treated as
  W3C conformance references.

## Golden regression corpus and upgrade gate

`golden_corpus_gate_test` (labels `rigor;golden;corpus;gate`) is the CI
regression gate for the versioned corpus under `tests/golden/v1/`:

- **Corpus versioning and pin:** `manifest.json` records `corpus_version: 1`,
  the pinned upstream Labsound git commit used to generate the corpus
  (`labsound_commit`), the fixed scenario topology (`48000 Hz`, render quantum
  `64`, 512-frame captured window), and the complete `tolerance_policy`.
  `metrics.json` stores per-scenario JSON metrics (`peak`, `rms`, `mean_abs`,
  `dominant_hz`, `dominant_amplitude`, `spectral_centroid_hz`,
  `spectral_flatness`, and 8-band normalized `band_energy`); each scenario also
  has a short 32-bit float WAV (512 frames; stereo scenarios are 2-channel).
- **Scenarios:** all 17 stable v1 node types (`AudioDestination`, `Gain`,
  `BiquadFilter`, `Delay`, `DynamicsCompressor`, `Oscillator`, `Noise`,
  `SampledAudio`, `StereoPanner`, `Panner`, `Convolver` after its 8192-frame
  partition warm-up, `ADSR`, `PolyBLEP`, `SuperSaw`, `SFXR`, `PWM`, `PeakComp`)
  plus representative graphs: sine→Gain→StereoPanner, Noise→BandPass
  Biquad→Delay, Oscillator carrier/modulator→PWM→Gain, and
  SFXR→PeakComp.
- **Tolerance policy (documented in `manifest.json`):**
  - waveform: `maxAbsError <= 2e-4`, `rmsError <= 1e-4`, mono-mix spectral
    cosine similarity `>= 0.9995`;
  - JSON metrics: peak/RMS/mean-abs/dominant-amplitude
    `abs <= 5e-4 + 1e-3 * |golden|`; dominant frequency `<= 2 Hz`; spectral
    centroid `<= 1 Hz + 0.5%`; spectral flatness `<= 2e-3`; each band energy
    `<= 2e-3`.
  The gate checks manifest metadata/scenario set, loads each golden WAV and
  compares waveform + spectral cosine, compares computed metrics to
  `metrics.json`, and runs negative self-checks that must reject intentional
  DSP mutations (1% gain change, dominant-frequency/metric drift) and
  accidental defects (single-sample click, one-frame rotation, channel-count
  mismatch). Any detected DSP change fails the gate; inspect and deliberately
  refresh only when the change is intended.
- **Refresh workflow:** build the gate target, then run
  `tests/tools/refresh_golden_corpus.sh [path-to-golden_corpus_gate_test]` (or
  `LABSOUND_GOLDEN_REFRESH=1 LABSOUND_GOLDEN_COMMIT=$(git rev-parse HEAD)
  <build>/bin/golden_corpus_gate_test`). The refresh rewrites `manifest.json`,
  `metrics.json`, and all scenario WAVs and pins the current commit. Review the
  golden diff, update the pin intentionally, and run
  `ctest --test-dir <build> -R golden_corpus_gate_test --output-on-failure`
  before committing. Changing the tolerance policy or corpus version is a
  deliberate baseline change and must be called out in the manifest/commit.

## Audio I/O codec, resampling, and loop rigor

`audio_io_codecs_test` (labels `rigor;audio;io;codecs;media`) covers media
decode/encode boundary paths and deterministic error handling:

- **WAV formats:** manually generated PCM16, PCM24, and IEEE float32 stereo
  WAVs are decoded from file and memory with exact frame/channel/sample-rate
  topology, deinterleaved planar channels, `mixToMono` averaging, and
  file/memory parity.
- **Declared codecs (libnyquist):** FLAC (`ref_440.flac`), MP3
  (`ref_440.mp3`), Ogg Opus (`ref_440.opus`), and Ogg Vorbis
  (`voice_excerpt.ogg`) fixtures are checked for format topology, finite
  audible output, 440 Hz tone frequency/amplitude where applicable,
  `mixToMono`, repeated-decode determinism, and file-vs-memory parity.
  libnyquist registers WAV/PCM, FLAC, Ogg Vorbis, Ogg Opus, MP3, WavPack, and
  Musepack decoders; requested platform builds must include these decoders or
  explicitly declare/skip the corresponding fixture. Fixtures are generated by
  `tests/tools/generate_audio_io_assets.sh` (ffmpeg dev-time only); the test
  runtime has no ffmpeg dependency.
- **Resampling:** file decode with `targetSampleRate` checks 22050→48000
  upsampling and 96000→48000 downsampling for exact expected frame counts,
  sample rate, 440 Hz frequency/amplitude accuracy, equality with direct
  `AudioBus::createBySampleRateConverting`, determinism, and stereo
  mix-to-mono + resample.
- **Long clips and loops:** a 3 s 48 kHz clip decodes with exact length/finite
  audio; a PCM16 ramp clip looped `loopCount=15` repeats every sample exactly
  across boundaries (including last/first loop edge), renders the exact total
  frame count, and retires to silence after the final repeat.
- **Corrupt/truncated/missing files and memory buffers:** missing paths,
  empty/short memory buffers, garbage `.wav`/`.flac`/`.mp3`/`.opus`/`.ogg`
  files, truncated WAVs at header/data boundaries, and corrupt RIFF size /
  channel count / sample rate / bit depth / missing-data cases return null
  deterministically. Non-WAV truncated codecs may return null or partially
  decoded finite audio (codec-dependent) but must be repeatable and never
  crash. Repeated failure/recovery cycles leave open file descriptors stable.
- **Decoder wrapper fixes (`AudioFileReader.cpp`):** file decode now reads
  through RAII byte storage, validates RIFF/WAVE structure and chunk bounds for
  WAV before decoding, dispatches libnyquist memory decoders after validation,
  checks `AudioData` shape/sample-rate/channel bounds, and deletes audio data
  on every failure path (fixing `AudioData` leaks in exception/empty paths and
  leaked libnyquist `FILE*` handles on corrupt files). `MakeBusFromMemory`
  rejects buffers shorter than the magic-scan minimum, validates WAV buffers,
  and catches decoder exceptions returning null deterministically.

## HRTF and spatial objective quality

`hrtf_objective_quality_test` (labels `rigor;hrtf;quality;spatial;objective`)
exercises the checked-in IRCAM `assets/hrtf` assets at 48 kHz with impulse and
continuous multisine stimuli:

- **ITD/ILD and spectral symmetry:** front `(0,0,-1)` is centered (`|ITD| <= 1`
  sample, `|ILD| < 0.25 dB`, left/right impulse spectra cosine `> 0.9995`);
  azimuths `±15°`, `±45°`, `±90°` show the expected ITD/ILD sign and smooth
  monotonic progression from left to right; lateral left/right spectra differ
  (cosine `< 0.95`) and the near-ear spectral centroid is brighter than the
  shadowed ear; front elevations `±45°` remain centered and finite.
- **Spectral continuity and interpolation:** nearby azimuth spectra are more
  similar than far ones (front→15°/45°/90° cosine bounds), and sweeping across
  adjacent HRTF azimuth grid bins (`1.875°` spacing) plus half-bin midpoints
  stays smooth: consecutive spectral cosine `>= 0.995`, ILD step `<= 2 dB`,
  ITD step `<= 2` samples, and bounded total ILD span.
- **Moving source/listener continuity:** a continuous 8-partial multisine
  source moves `-45° -> +45°` (source moved while listener fixed), and a fixed
  source is re-panned by moving the listener across the front. Both finite,
  bounded, click-free crossfades (max first-difference bounded relative to
  static baseline), no dropout blocks, and the moving-source tail converges to
  the static target ILD within `0.6 dB` and ITD within 3 samples.
- **EqualPower fallback:** HRTF model without a loaded database returns finite
  silence (documented safe fallback), while `EQUALPOWER` panning remains
  unaffected by failed HRTF loads and matches analytic left/right/front gains.
  HRTF does not automatically crossfade to EqualPower in this baseline.
- **Missing/corrupt diagnostics and reload/teardown:** missing/malformed HRTF
  directories return false, leave `defaultHRTFDatabase()` null, and render
  finite silence on HRTF panners; a same-context `valid -> corrupt -> valid`
  reload sequence returns `true,false,true`, reproduces fresh-baseline output
  within `1e-6`, and releases the loader/static pointer on teardown.

**Manual perceptual listening checks are intentionally separate from CI** and
documented in `tests/manual/HRTF_LISTENING.md` (headphone setup, center image,
lateralization, elevation, smooth motion, head-shadow spectrum, HRTF vs
EqualPower, failed-load and reload/teardown observations).

## Resource and performance budgets

`resources_performance_test` (labels `rigor;resources;performance;budget`)
defines and gates headless resource budgets for representative graphs and
clip workloads. Measurements are deterministic in workload, with wall-clock
gates scaled for debug/sanitizer builds and documented platform variance.

### Methodology and reports

- **CPU / realtime factor:** offline null-device graphs render `128`-frame
  quanta using a preallocated destination bus (same `pull_graph` path as the
  audio callback), after 256 warm-up quanta. Each workload is measured over 3
  trials of `1500` quanta (750 for HRTF) and the **minimum** elapsed time is
  used; `realtime_factor = audio_seconds / cpu_seconds`, `cpu_percent =
  100 * cpu_seconds / audio_seconds`.
- **Timing scale:** Release gates use the base budgets below. Debug builds
  relax budgets by `4x`; ASan/UBSan/TSan builds relax them by `25x` (minimum
  realtime-factor budgets are divided by the scale; maximum time budgets are
  multiplied). Timing gates are intentionally conservative envelopes for
  shared CI runners rather than benchmark claims.
- **Reporting:** set `LABSOUND_PERF_VERBOSE=1` to print every metric/budget row
  and `LABSOUND_PERF_REPORT=/path/report.json` to write a JSON report containing
  `timing_scale`, each metric, unit, direction (`min`/`max`/`report`), budget,
  and pass/fail result. Attach reports when comparing platforms or
  investigating a regression.

### CPU / realtime-factor budgets

| Workload | Release budget (min realtime factor) | Local macOS arm64 Release measurement |
| --- | --- | --- |
| `dry`: Oscillator -> Gain -> StereoPanner -> destination | `>= 20x` | ~1500x (`~0.067%` CPU) |
| `filter_delay_noise`: Noise -> Biquad(bandpass) -> Delay(3 ms) -> Gain -> StereoPanner | `>= 10x` | ~960x (`~0.10%` CPU) |
| `compressor_convolver`: Oscillator -> DynamicsCompressor -> Convolver(512-tap decay IR) | `>= 4x` | ~387x (`~0.26%` CPU) |
| `hrtf_panner`: ConstantSource -> HRTF Panner (loaded IRCAM assets) | `>= 2x` | ~704x (`~0.14%` CPU) |

Each workload also gates finite, bounded, audible output on the final quantum.

### Latency / tail budgets

Reported node queries are taken with a `ContextRenderLock` **after** rendering
a few quanta: Delay DSP kernels, DynamicsCompressor's pre-delay frames, and the
HRTF panner instance are created/configured on first process, so querying them
before any render reports lazy/default zeros (or DynamicsCompressor's default
256-frame pre-delay instead of the processed 288-frame value).

| Node / empirical check | Budget | Measured baseline (48 kHz, macOS arm64 Release) |
| --- | --- | --- |
| Gain, StereoPanner, EqualPower Panner latency/tail | `<= 0.001 ms` | `0 / 0 ms` |
| BiquadFilter latency / tail | `<= 0.001 ms` / `<= 250 ms` (and `>= 200 ms` after process) | `0 ms` / `250 ms` |
| DelayNode(max 0.1 s) latency / tail | `<= 0.001 ms` / `<= 100 ms` (and `>= 90 ms` after process) | `0 ms` / `100 ms` |
| DynamicsCompressor latency / tail | `<= 6 ms` (`288` frames @ 48k) / `<= 1 ms` | `6.0 ms` / `0 ms` |
| HRTF Panner latency / tail | `<= 6 ms` / `<= 10 ms` (and lower bounds `>= 5 / >= 7 ms` after process) | `5.333 ms` (256 frames) / `7.333 ms` (352 frames) |
| Convolver reported latency / tail quirk | `<= 0.001 ms` reported baseline | reports `0 / 0 ms` (known baseline; override returns 0) |
| DelayNode 5 ms impulse onset / tail | onset in `[200, 241]` frames / tail `<= 1` frame | onset `239` frames / `1` frame |
| Convolver impulse latency / tail end | onset `>= 8192` and `<= 8192` frames; tail end `<= 8192 + 8 + 2` frames | onset `8192` frames; tail end `8199` frames |

These budgets pin the known latency/tail contracts (for example Convolver's
fixed 8192-frame partition latency is enforced empirically alongside its
reported-zero quirk) without replacing the exact node oracle tests.

### Memory footprint budgets

Memory uses allocator in-use byte statistics (`malloc_zone_statistics` on
macOS, `mallinfo` on glibc Linux, falling back to current RSS elsewhere) so
freed decoder temporaries and allocator high-water do not hide a held
allocation.

| Workload | Budget (Release/non-sanitizer) | Measured baseline |
| --- | --- | --- |
| Load and hold 10 s stereo 48 kHz PCM16 WAV (`480000` frames; decoded bus `3.662 MiB`) | allocation delta `>= 0.8 * decoded_data` and `<= decoded_data + 12 MiB` | `3.688 MiB` delta |
| Build/process representative effects graph (compressor + 2048-tap Convolver + 1 s Delay + Gain + StereoPanner) | allocation delta `<= 32 MiB` | `~0.53 MiB` delta |

RSS/allocator gates are skipped in sanitizer builds (ASan/TSan allocator
interposition/quarantine changes accounting) while metrics are still reported.

### Handle / load-time budgets

| Workload | Release budget | Measured baseline |
| --- | --- | --- |
| 10 s stereo PCM16 WAV decode (5 loads, average) | `<= 100 ms` average | `~1.0 ms` |
| Checked-in `ref_440.flac` decode (5 loads, average) | `<= 50 ms` average | `~0.17 ms` |
| Offline graph build (context + 5 nodes/connections + 16 quanta render, average of 8) | `<= 50 ms` average | `~0.12 ms` |
| Open file descriptors after 10 clip loads | delta `<= 2` FDs | `0` |

### Platform variance notes

- The base budgets are conservative envelopes, not absolute performance
  targets. Shared/virtualized CI runners, x86 vs Apple silicon, compiler
  version, CPU frequency scaling, and background load can move wall-clock
  metrics by an order of magnitude; the minimum-of-3 measurement and generous
  margins reduce false failures while still catching major regressions
  (accidental per-callback allocation, lost kernel bypass, pathological
  convolution changes, etc.).
- Sanitizer jobs run the same workload validity, latency/tail, FD, and scaled
  timing gates; memory allocation-delta gates are skipped because sanitizer
  runtime overhead changes allocator accounting. Use Release CI or a platform
  report to compare performance budgets seriously.
- Latency/tail numbers are sample-rate dependent where specified (288-frame
  compressor pre-delay, 256-frame HRTF FFT half-size at 48 kHz, 8192-frame
  Convolver partition). The test uses 48 kHz for deterministic comparisons.
- Report output is JSON with raw metrics so platform baselines can be compared
  without changing thresholds; any intentional budget change must update this
  table and the test rationale. Hardware driver/device realtime behavior and
  long-run p99/underrun behavior remain covered by the manual device smoke
  checklist in `tests/manual/REALTIME_DEVICE_SMOKE.md`.

## Node-specific wiring notes

- **PeakComp baseline (`peakcomp_node_oracle_test`, labels `oracle;node;peakcomp;baseline`)**
  — PeakCompNode is LabSound/two-big-ears-specific, not a textbook standard;
  current behavior is adopted as the baseline contract and characterized by a
  block-aware reference in this test. Documented current behavior:
  - Parameter defaults: `threshold=0 dB`, `ratio=1`, `attack=0.001 ms`,
    `release=0.001 ms`, `makeup=0 dB`, `knee=0`.
  - Threshold conversion: `v <= 0 ? 10^(0.05*v) : 0` (dB to linear; positive
    threshold maps to linear 0, i.e. full-scale threshold).
  - Ratio conversion: `v >= 1 ? 1/v : 1`.
  - Attack/release are milliseconds: values `< 0.001` clamp to 1 microsecond,
    otherwise `v*0.001` seconds; makeup is `10^(0.05*v)` linear gain.
  - Knee values in `[0,1]` set smoothing time `0.02*v` seconds; out-of-range
    values leave the previous knee value (fresh node = 0, hard knee).
  - The envelope is the signed sum of source channels (not abs/peak/max);
    opposite-phase stereo channels cancel in the detector.
  - Gain is `clamp((threshold + ratio*(env-threshold))/env, 0, 1)`, applied to
    all output channels and multiplied by makeup.
  - Recursive release/attack/knee state is copied once per render block from
    the last sample of that block (`[1]` = previous block state inside the
    sample loop), so slow attack/release/knee behavior is block-size dependent;
    with default 1 microsecond time constants the response is effectively
    instantaneous per sample. Runtime params are read once per process block.
  - `reset()` is currently a no-op for recursive state; a fresh node/context is
    the clean reset baseline. Baseline tests cover defaults/neutral unity,
    makeup dB law, threshold/ratio static curve (including negative thresholds
    and positive-threshold mapping), dynamic attack/release/knee against the
    block-aware reference, stereo signed-sum envelope (in-phase compression vs
    opposite-phase cancellation), extremes/bounds and zero-input silence.
  - Oracle-found fix: `PeakCompNode` parameter accessors
    (`threshold()/ratio()/attack()/release()/makeup()/knee()`) dereferenced a
    null back-pointer; constructor now sets `internalNode`.
- **DynamicsCompressor baseline (`dynamicscompressor_node_oracle_test`,
  labels `oracle;node;dynamicscompressor;baseline`)** — WebKit-derived ad hoc
  compressor; current behavior is adopted as the baseline contract and
  characterized in tests/documentation:
  - Node params/defaults: threshold `-24 dB`, knee `30 dB`, ratio `12`,
    attack `0.003 s`, release `0.250 s`, reduction readback `0 dB`; params are
    read once per process block; output conforms to active input channels.
  - Fixed kernel defaults not exposed by the node: look-ahead pre-delay
    `0.006 s` (288 frames at 48 kHz = reported latency), metering release
    `0.325 s`, 4-stage emphasis filters with stage gain `4.4 dB`, stage ratio
    `2`, anchor normalized `15000/22500`, release zones `[0.09, 0.16, 0.42,
    0.98]`, post-gain `0 dB`, effect blend `1` (fully wet), 32-frame detector
    divisions.
  - Static curve: linear below threshold; exponential knee
    `linearThreshold + (1-exp(-k*(x-linearThreshold)))/k` up to
    `threshold+knee` dB with stiffness `k` found by 15-step geometric search
    matching slope `1/ratio`; constant `1/ratio` slope above; fixed full-range
    makeup `(1/saturate(1,k))^0.6` (not unity; boosts quiet signals, e.g.
    ~+3.66 dB for defaults). DC steady output matches
    `sign(x)*saturate(|x|)*makeup`.
  - Detector/dynamics: pre-emphasis (4 zero-pole stages; DC gain unity) ->
    compressor -> inverse de-emphasis (DC gain unity); stereo-linked detector
    uses `max(abs(L),abs(R))` (opposite-phase channels do not cancel);
    pre-delayed signal is gain-applied from the undelayed detector; detector
    release `2.5 ms`; attack clamps to `>= 1 ms`; adaptive 4-zone polynomial
    release; gain warp `sin(pi/2 * compressorGain)`.
  - Reduction readback is dB of the post-warp detector gain (peak/min hold with
    `0.325 s` release); it includes a startup attack dip (e.g. ~-0.79 dB for
    low-level signals) and takes several seconds to settle to the static value.
  - `reset()` clears pre/post filter and compressor kernel state.
  - Baseline tests cover metadata/defaults, ratio=1 static curve, DC static
    curve over levels and threshold/knee/ratio sweeps against independent
    curve math, settled metering readback, 288-frame pre-delay latency,
    stereo-linked max-abs detection/opposite-phase behavior, dynamic
    step/reduction recovery, and extreme/silence finiteness.
- **SFXR baseline (`sfxr_node_oracle_test`, labels `oracle;node;sfxr;baseline`)**
  — SFXR is an ad hoc "fantasy" sound-effect generator ported from
  DrPetter's sfxr/jsFXr; current behavior is adopted as the baseline contract
  and locked with characterization tests. Documented current behavior:
  - Node shape: scheduled source with no inputs and one mono output; `name()`
    is `SFXR`. Settings: `preset` enum `Default(0), Coin(1), Laser(2),
    Explosion(3), Power Up(4), Hit(5), Jump(6), Select(7), Mutate(8),
    Random(9)` (default `Default`); `waveType` enum `Square(0), Sawtooth(1),
    Sine(2), Noise(3)` (default `Square`). Invalid enum indices are ignored.
    `AudioSetting` ignores same-value writes, so setting `preset` to its
    current value is a no-op (e.g. selecting `Default` on a fresh node does
    not restore edited parameters; use `setDefaultBeep()`).
  - Parameters (defaults; ranges in brackets): envelope `attack=0`,
    `sustain=0.3`, `sustainPunch=0`, `decay=0.4` (all `[0,1]`); pitch/tone
    `startFrequency=0.3`, `minFrequency=0`, `slide=0` (`[-1,1]`),
    `deltaSlide=0`, `vibratoDepth=0`, `vibratoSpeed=0`, `changeAmount=0`
    (`[-1,1]`), `changeSpeed=0`, `squareDuty=0`, `dutySweep=0` (`[-1,1]`);
    repeat/phaser `repeatSpeed=0`, `phaserOffset=0` (`[-1,1]`),
    `phaserSweep=0` (`[-1,1]`); filters `lpFilterCutoff=1`,
    `lpFilterCutoffSweep=0` (`[-1,1]`), `lpFilterResonance=0`,
    `hpFilterCutoff=0`, `hpFilterCutoffSweep=0` (`[-1,1]`); unspecified
    ranges are `[0,1]`. `AudioParam::setValue` rejects NaN/Inf but does not
    clamp finite out-of-range values; the engine clamps internal duty to
    `[0,0.5]`, lowpass coefficient to `[0,0.1]`, highpass coefficient to
    `[1e-5,0.1]`, and final output to `[-1,1]` (NaN bypasses the clamp
    comparisons).
  - Synthesis rate/scale baseline: the SFXR engine always runs its fixed
    44.1 kHz-style sample clock (one internal envelope/pitch step per output
    frame, 8x waveform supersampling) and ignores the context sample rate.
    The emitted sample sequence is identical at 44.1 kHz and 48 kHz contexts
    (48 kHz playback is therefore ~48/44.1 sharper than `frequencyInHz`);
    envelope seconds helpers assume 44100. Master volume is fixed at `0.05`,
    `sound_vol=0.5`, output is `mean(supersamples) * 0.05` before clamping.
    `process()` reads settings/params once per render block (raw `value()`,
    not sample-accurate smoothing/automation); any changed value calls
    `ResetSample(false)`, which resets phase=0, filter/phaser state, envelope,
    repeat timer, and regenerates noise—so a live parameter edit restarts the
    envelope mid-sound. `reset()` is a no-op; `tailTime`/`latencyTime` are 0.
  - Waveforms: `Square` uses internal duty
    `clamp(0.5 - 0.5*squareDuty, 0, 0.5)` (swept by
    `-dutySweep*0.00005`/frame), so `squareDuty=0` is a 50% square,
    `0.5` is 25% positive / 75% negative, and `1` is 0% (constant negative
    DC); samples are `+0.5` when `phase/period < duty`, else `-0.5`.
    `Sawtooth` is `1 - 2*fp`; `Sine` is `sin(2*pi*fp)`; `Noise` indexes a
    32-entry `rand()`-filled buffer by `phase*32/period`, refilled at each
    period wrap.
  - Pitch/slide/min-frequency: base period
    `fperiod = 100/(startFrequency^2+0.001)` supersamples (8 per output
    frame), `period = int(fperiod)` (minimum 8); per-frame slide multiplies
    `fperiod` by `1 - slide^3*0.01` (+ `deltaSlide` changes that multiplier by
    `-deltaSlide^3*1e-6`/frame). `minFrequency` sets
    `fmaxperiod = 100/(minFrequency^2+0.001)`; exceeding it clamps period and,
    if `minFrequency>0`, stops the sample early. Vibrato speed is
    `vibratoSpeed^2*0.01`, depth `vibratoDepth*0.5`, multiplying period by
    `1 + sin(vib_phase)*depth`. Arpeggio triggers once after
    `int((1-changeSpeed)^2*20000 + 32)` frames (`0` when speed=1), multiplying
    period by `1 - amount^2*0.9` for `amount>=0` or `1 + amount^2*10` for
    negative. `repeatSpeed` resets pitch/duty/vibrato/arp timers (not phase,
    filter, or envelope) every `int((1-repeatSpeed)^2*20000 + 32)` frames,
    disabled at 0.
  - Envelope: stage lengths are `int(p^2 * 100000)` frames for attack, sustain,
    decay (independent of context rate). Attack gain is `t/lenA`; sustain gain
    is `1 + 2*sustainPunch*(1 - t/lenS)` (peak `1+2*punch`, decaying to 1);
    decay gain is `1 - t/lenD`; after decay the sample stops and the buffer is
    zeroed. With nonzero sustain/decay lengths the default beep has 25001
    nonzero frames (sum lengths + 1; default lengths 0 + 9000 + 16000).
    Because lengths use `p^2`, negative envelope parameters behave like their
    positive magnitudes. Baseline division-by-zero quirk: `sustain` length 0
    yields one NaN transition frame at the attack/sustain boundary; `decay`
    length 0 yields two NaN frames; attack=sustain=decay=0 yields three NaN
    frames then silence (tests characterize this rather than requiring
    finite output for zero-length sustain/decay). Random/mutate/randomize
    presets use libc `rand()`, so a platform-dependent draw can also hit a
    zero-length sustain/decay envelope; those cases assert bounded/no-Inf and
    allow the documented NaN transition frames.
  - Filters/phaser quirks: lowpass cutoff `1` bypasses (`fltp=sample`);
    otherwise state-variable filter with `fltw=cutoff^3*0.1`, swept by
    `1 + lpFilterCutoffSweep*1e-4` per frame, and
    `fltdmp=min(0.8, 5/(1+resonance^2*20)*(0.01+fltw))`. Resonance only
    affects synthesis when cutoff < 1 (cutoff 0 mutes); the `filter_on` flag is
    unused. Highpass is never a true bypass: `flthp = cutoff^2*0.1` is clamped
    every frame to `[1e-5, 0.1]` and swept by `1 + hpFilterCutoffSweep*0.0003`,
    so cutoff 0 still clamps to `1e-5`, producing a slow leaky differentiator
    (default square droops ~4e-6/frame inside a half cycle and edges overshoot
    to peak ~0.05027). Phaser writes the current sample then adds
    `phaser_buffer[(ipp-iphase+1024)&1023]`; at `phaserOffset=0` `iphase=0`,
    so it reads the freshly written slot and doubles the sample (default
    square ±0.5 becomes ±~0.05 after scaling). Nonzero offset uses
    `sign(offset)*offset^2*1020` delay and `sign(sweep)*sweep^2` per-frame
    phase increment, mixing an initially-empty delayed copy (first frame
    ~half amplitude).
  - Presets/random caveat: `Default` (and `setDefaultBeep()`) is deterministic
    and matches node defaults. `Coin/Laser/Explosion/Power Up/Hit/Jump/Select`
    use libc `rand()` (`rnd/frnd`, global unseeded state) so exact parameters
    and waveforms depend on process/call history; only documented invariants
    are tested (e.g. Explosion is always Noise, Jump always Square, presets
    1–7 have zero attack). `mutate()` perturbs a random subset of parameters
    by ±0.05; `randomize()` randomizes parameters while preserving
    `waveType`, resets `minFrequency=0`, and extends envelope times if very
    short. Both use `rand()` and are tested only for finite/bounded/audible
    output and preserved waveType.
  - Conversion-helper baseline: `envelopeTimeInSeconds(p)=p^2*100000/44100`
    and inverse `sqrt(t*44100/100000)`; `frequencyInHz(p)=(p^2+0.001)*3528`
    and inverse `sqrt(max(0, hz/3528 - 0.001))` (at 0 round-trip maps 0 Hz to
    3.528 Hz); vibrato uses `vibMagic=44100*10/64`,
    `vibratoInHz(s)=68.90625*s^2` with consistent inverse.
    `filterFreqInHz(p)` returns 44100 for `p>=1`, else
    `352800 * flurp(p^3/10)`; `filterFreqInSfxrUnits(hz)` returns 1 for
    `hz>=44100`, else `cbrt(hz/(hz+352800))`—it omits the factor 10 inside the
    cube root, so 1000 Hz round-trips to ~99.7 Hz (exact only at the endpoint).
    `setStartFrequencyInHz`/`setVibratoSpeedInHz` use those inverse helpers.
  - Baseline tests cover metadata/defaults/ranges/enum names and helper
    conversions; deterministic default beep duration/droop/overshoot/restart;
    sample-rate-independent sample sequence; deterministic Square/Sawtooth/
    Sine vs rand()-backed Noise bounds; envelope p^2 length law, attack ramp,
    sustain punch; startFrequency/slide/minFrequency early stop; squareDuty
    mapping; repeat/arpeggio/vibrato; lowpass/highpass/phaser quirks and
    sweeps; delayed start (0.05 s→2400 frames at 48k), live-change envelope
    reset, stop/restart and teardown/restart; preset/mutate/randomize
    invariants and same-value no-op; max/min/out-of-range/negative/NaN
    parameter edges including the zero-envelope NaN quirk.
- **Node oracle tests (`*_node_oracle_test`, labels `oracle;node;<name>`)** —
  independent math/FFT references for the straightforward analytical nodes:
  `oscillator`, `noise`, `polyblep`, `supersaw`, `sampledaudio`, `adsr`,
  `biquadfilter`, `convolver`, `delay`, `gain`, `panner`, `stereopanner`,
  `audiodestination` (plus `pwm_node_oracle_test`). They use analytic
  waves/envelopes/transfer functions, direct convolution/DFT references, or
  test-side waveform models, not LabSound self-comparison. `peakcomp`,
  `dynamicscompressor`, and `sfxr` are characterized as documented baseline
  contracts (below).
  Oracle-found fixes:
  - `OscillatorNode` FastSine phase wrapping (was `phase -= 0.5*pi` instead of
    full `2*pi` wrap, producing a unipolar hump) and missing amplitude/bias
    application in the FastSine branch.
  - `PannerNode` distanceModel default/effect initialization now agrees
    (linear distance model enum 0 no longer silently remains inverse).
  - `AudioNodeOutput::setNumberOfChannels` now clears `m_inPlaceBus`, fixing a
    crash when channel count changes mid-render (e.g. stereo merger into a
    mono destination).
  - `SampledAudioNode` delayed `start(when)` offset now uses remaining delay
    inside the render quantum (start time hits the exact sample frame).
- **Diagnostics/errors (`diagnostics_errors_smoke_test`)** — failure-path smoke:
  unknown/null node ids and registry-null factories, buildGraph exceptions,
  invalid wiring connect/disconnect, missing and malformed sample/impulse/HRTF
  assets (via `TempDir` garbage files), invalid enum names/indices and
  NaN/Inf/unknown parameters, unsupported 3-channel input into StereoPanner
  (finite/no crash), clean teardown, and successful recovery in later
  fixtures. `AudioSetting` now rejects out-of-range enum indices for enum
  settings; fixture `setParam` rejects non-finite values and enum/uint setting
  helpers reject invalid enum indices with diagnostics.
- **Logging (`logging_smoke_test`, `logging_policy_test`)** —
  `logging_smoke_test` verifies the `lab::` logger API and `LAB_LOG_*` macros:
  the default `WARN` level, all six levels reaching the
  `lab::log_set_write` callback with level/message fidelity, level filtering,
  `lab::LabSoundAssertLog` routing, registry registration diagnostics, and
  scheduler state transitions. `logging_policy_test` is a source-policy guard
  that rejects direct `printf`/`fprintf`/`puts`/`putchar`/`std::cout`/
  `std::cerr`/`std::clog`/`ASN_PRINT` and unprefixed legacy `LOG_*` macros in
  LabSound `src/` and `include/` (excluding the logger backend and vendored
  RtAudio); library diagnostics must use
  `LAB_LOG_TRACE`/`LAB_LOG_DEBUG`/`LAB_LOG_INFO`/`LAB_LOG_WARN`/
  `LAB_LOG_ERROR`/`LAB_LOG_FATAL` or `lab::LabSoundLog`.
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
  Triangular Pulse, Trapezoid Fixed/Variable, Sine, Falling Sawtooth);
  frequency/detune/amplitude/bias params (440 Hz / 0 cents / 1.0 / 0.0
  defaults, detune range `[-4800, 4800]`, bias range `[-1000000, 100000]`).
  Frequency, detune, amplitude, and bias are sample-accurate AudioParams
  supporting `setValueAtTime`/automation and audio-rate modulation (for example
  oscillator -> gain -> `frequency`).
  `polyblep_node_oracle_test` verifies all waveform laws (including the
  band-limited-by-construction pure `SINE` type and LabSound
  `FALLING_SAWTOOTH`), static ±1200-cent detune law, frequency/detune/amplitude
  `setValueAtTime` steps, an oscillator -> gain -> frequency FM sideband ratio,
  delayed-start partial-quantum offset rendering, alias reduction vs naive
  saw/square, and edge rates/frequencies.
  Fixes: `PolyBLEPNode::processPolyBLEP` previously read `frequency()->value()`
  once per quantum (ignoring timelines/connections), lacked `detune`, wrote at
  double the start offset for delayed starts, and had no pure sine waveform.
  Phase increments are clamped to `[0, 0.5]` (Nyquist) for finite, well-defined
  behavior at extreme/modulated parameter values. Fixed the missing `Rectangle`
  entry in the enum name table that shifted setting-name lookups after Square.
- **SuperSaw (`SuperSaw_1_0`, `supersaw_node_smoke_test`)** — scheduled source,
  one output/no inputs, must `start(when)`. `sawCount` Integer setting (default
  1), frequency/detune params (440 Hz / 1). Internally mixes `sawCount`
  `OscillatorNode` sawtooth voices (now band-limited PolyBLEP RAMP waveforms
  through the OscillatorNode->PolyBLEPNode mapping); the oracle uses an
  independent per-voice PolyBLEP saw reference. Fixed `stop()` by honoring the
  scheduler active offset/length in `SupersawNode::process`.
- **SFXR (`SFXR_1_0`, `sfxr_node_smoke_test`)** — scheduled source, one
  output/no inputs, must `start(when)`. `preset`/`waveType` enum settings
  (waveType Square/Sawtooth/Sine/Noise); output clamped to [-1, 1]. Smoke tests
  use only deterministic Default preset and waveform names; see the SFXR
  baseline section above for the full characterization contract.
- **ADSR (`ADSR_1_0`, `adsr_node_smoke_test`)** — one input/one output;
  source -> ADSR -> destination. `gate` AudioParam starts 0 (closed, silent);
  gate > 0 triggers envelope. Envelope times/levels and `oneShot` are settings
  (constructor defaults: oneShot true, attack 1.125, attackLevel 1, decay
  0.125, sustain 0.125, sustainLevel 0.5, release 0.125); smoke overrides with
  short times to observe attack/sustain/release and tail decay. Envelope shape
  remains piecewise-linear (no exponential target-ratio mode). Explicit
  `ADSRState` tracking (`IDLE`/`ATTACK`/`DECAY`/`SUSTAIN`/`RELEASE`) drives
  `state()` and `finished()`; `finished()` is true only while idle (initially
  or after release completes), and `reset()` returns the node to idle with the
  gate closed. Zero, negative, or non-finite times/levels and zero-duration
  segments are sanitized/clamped without division-by-zero or NaN output.
- **BiquadFilter (`BiquadFilter_1_0`, `biquadfilter_node_smoke_test`)** — one
  input/one output; source -> filter -> destination. `type` enum setting
  (None = bypass/pass-through, Low/High/Band Pass, Low/High Shelf, Peaking,
  Notch, All Pass, plus LabSound Low Shelf Q / High Shelf Q extensions;
  default Low Pass), frequency (350), Q (1), gain (0), detune (0) params.
  Fixed `FilterType::NONE` to explicitly copy input to output instead of
  leaving stale coefficients from the previous type. `biquadfilter_node_oracle_test`
  also verifies shelf gain polarity/plateaus (`lowshelf` boosts/cuts lows,
  `highshelf` highs), flat default `gain=0` shelves, W3C shelf Q-ignoring,
  Q-shelf transition-shape control, and analytic `getFrequencyResponse`
  magnitude/phase plus out-of-range NaN and length-mismatch errors.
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
- **Oscillator (`Oscillator_1_0`, `oscillator_node_smoke_test`,
  `oscillator_periodic_wave_test`)** — scheduled source with one output and no
  inputs; `type` is an enum setting (`None`, `Sine`, `FastSine`, `Square`,
  `Sawtooth`, `Falling Sawtooth`, `Triangle`, `Custom`) and `frequency`,
  `detune`, `amplitude`, `bias` are parameters. It must be started with
  `start(when)` before rendering (an unstarted oscillator is silent). The
  default graph connects output 0 directly to the destination. Standard
  waveforms map onto the shared `PolyBLEPNode` synthesis path:
  `SINE`/`FAST_SINE` -> `PolyBLEPType::SINE`, `SQUARE` -> `SQUARE`, `SAWTOOTH`
  -> `RAMP`, `FALLING_SAWTOOTH` -> `FALLING_SAWTOOTH`, `TRIANGLE` ->
  `TRIANGLE`; `NONE` and `CUSTOM` without an attached `PeriodicWave` render
  silence. `setPeriodicWave()` attaches a `PeriodicWave` and selects `CUSTOM`;
  `Custom` renders its band-limited wavetables using the same per-sample
  frequency/detune/amplitude/bias control values and shared phase as the
  PolyBLEP path. `oscillator_node_oracle_test` locks the subclass/mapping
  equivalence sample-for-sample against `PolyBLEPNode`, plus band-limited alias
  reduction, frequency/detune/amplitude/bias laws, FM sidebands, delayed start,
  and lifecycle. `oscillator_periodic_wave_test` covers context/direct
  `PeriodicWave` construction, Fourier real/imag waveforms, normalization and
  `disableNormalization`, phase continuity across waveform switching, alias
  reduction, validation errors, and 44.1/48/96 kHz rendering; the smoke test
  covers registry defaults, waveform types, frequency/amplitude, start/stop,
  teardown, and restart.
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
  distance. `PannerNode::setListener()` optionally overrides the context
  listener per panner (null resets to the context listener); independent
  listeners leave the context listener untouched, and no-listener paths are
  safe. See `panner_node_smoke_test.cpp` for defaults, position panning,
  distance attenuation, source stop silence, unconnected-input silence,
  teardown, and restart. A smoke-found origin-panning defect (normalizing the
  zero source-listener vector before the degenerate check produced NaNs and
  hard-right panning) was fixed in `PannerNode::getAzimuthElevation`. Per-panner
  listener harvesting is adapted from `juliusikkala/LabSound` commits
  `cac3955b`/`6fa311c2`, kept backward-compatible with the context listener.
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
