# CI matrix, upgrade gate, and release checks

This document describes what CI proves, how pinned commits and baselines are
upgraded, and which checks must be run locally/manually before a release or a
change in production support claims. The bounded production claim itself lives
in `docs/SUPPORT_MATRIX.md`.

## Configured CI matrix

| Workflow / job | Runner | Configurations | What it runs / proves |
| --- | --- | --- | --- |
| `.github/workflows/cmake-macos.yml` — `test` | `macos-latest` (macOS hosted runner) | `Debug`, `Release` | Full CTest suite: smoke/oracle/regression, parameter sweep, golden corpus gate, soak, sanitizer-policy-free default build, realtime callback audit, HRTF objective quality, codec/media I/O, resource/performance budgets, texture/CLI tests, and the pinned-upgrade metadata check before configure |
| `.github/workflows/cmake-macos.yml` — `library-only` | `macos-latest` (macOS hosted runner) | `Release` | `LABSOUND_BUILD_TESTS=OFF`, `LABSOUND_BUILD_TOOLS=OFF`, `--target install`; verifies installed headers and library artifacts (consumer/library build mode) |
| `.github/workflows/cmake-ubuntu.yml` — `test` | `ubuntu-latest` (Linux x86_64) | `Debug`, `Release` | Installs PulseAudio headers and runs the full CTest suite as above |
| `.github/workflows/cmake-ubuntu.yml` — `library-only` | `ubuntu-latest` (Linux x86_64) | `Release` | Library-only build/install mode as above |
| `.github/workflows/pinned-upgrade-gate.yml` — `pinned-gate` | `ubuntu-latest` | Default branch/PR | `python3 tests/tools/verify_pinned_gate.py`: dependency pins, golden baseline commit existence/ancestry, tolerance policy/scenario artifacts, required matrix/workflow guardrails |
| `.github/workflows/sanitizers.yml` — `asan-ubsan` | `ubuntu-latest` | `RelWithDebInfo` + ASan/UBSan | Full suite under ASan + UBSan (`halt_on_error=1`) |
| `.github/workflows/sanitizers.yml` — `lsan` | `ubuntu-latest` | `RelWithDebInfo` + standalone LSan | Full suite leak-checked (Linux/glibc) |
| `.github/workflows/sanitizers.yml` — `tsan` | `ubuntu-latest` | `RelWithDebInfo` + TSan | Full suite under ThreadSanitizer |
| `.github/workflows/sanitizers.yml` — `asan-ubsan-macos` | `macos-latest` | `RelWithDebInfo` + ASan/UBSan | Full suite under ASan + UBSan (Apple Clang; no `-fsanitize=leak`) |

Retained platform build workflows (`cmake-windows.yml`, `cmake-android.yml`,
`cmake-ios.yml`) are compile/cross-compile smoke workflows only. They are not
claimed as runtime/hardware support coverage; see `docs/SUPPORT_MATRIX.md` and
the manual device checks below. CI never opens real audio hardware.

## Pinned commits and upgrade gate criteria

The repository deliberately pins both dependency revisions and the golden
behavior baseline:

- **libnyquist:** `LABSOUND_LIBNYQUIST_GIT_TAG` in `cmake/libnyquist.cmake`
  (`00d0b53d488bc7ee07ebfe2455a4417df03d924e` at time of writing); this
  revision includes the WAV chunk-bounds patch previously applied by
  `cmake/patch_libnyquist.cmake` (kept as an idempotent compatibility fallback)
  plus WAV encoder, Ogg Vorbis, and FLAC decoder leak fixes.
- **miniaudio:** `LABSOUND_MINIAUDIO_GIT_TAG` in `cmake/miniaudio.cmake`
  (`9634bedb5b5a2ca38c1ee7108a9358a4e233f14d` at time of writing).
- **Golden baseline:** `tests/golden/v1/manifest.json` `labsound_commit`
  (`ab05c6a6a4d039b2df6f530638e49d7c90dc9e06` at time of writing) plus the
  tolerance policy and checked-in scenario WAV/JSON artifacts.

`tests/tools/verify_pinned_gate.py` enforces that dependency pins are full
40-character hashes, the golden baseline commit exists in history and is an
ancestor of `HEAD`, the tolerance policy/scenarios are complete, and the
required matrix workflows remain present. Golden output equality itself is
enforced by `golden_corpus_gate_test` in every full-suite job.

### Upgrading a dependency pin (libnyquist / miniaudio)

Do not tweak a pin to track `master` silently. An intentional upgrade requires:

1. Change the pin to a full 40-character commit hash in the relevant
   `cmake/*.cmake` file; keep local source override support
   (`LIBNYQUIST_SOURCE_DIR` / `MINIAUDIO_SOURCE_DIR`) working.
2. Configure a clean build so the pinned commit is actually fetched (or test
   against an equivalent local checkout of that exact commit) on macOS arm64
   and Linux x86_64.
3. Run the full suite in `Debug` and `Release`, the full ASan+UBSan matrix,
   standalone LSan, and TSan. Re-check any sanitizer waiver scoped to the
   dependency (for example the libFLAC UBSan waiver in
   `tests/sanitizers/README.md`); remove/re-evaluate it if the new revision
   fixes the finding.
4. Re-run media codec fixtures (`audio_io_codecs_test`), golden gate,
   parameter sweep, resource budgets, and the manual realtime device smoke
   where the dependency affects playback. Refresh fixtures/corpus only if the
   output change is intentional and reviewed.
5. Record the old/new commit hashes, rationale, and verification results in the
   commit message and update `docs/SUPPORT_MATRIX.md` if supported codecs or
   limitations change.

### Upgrading the golden baseline

The golden corpus is a behavior baseline, not an auto-updating snapshot:

1. Refresh only for an intentional DSP/behavior change using
   `tests/tools/refresh_golden_corpus.sh` (or
   `LABSOUND_GOLDEN_REFRESH=1 LABSOUND_GOLDEN_COMMIT=$(git rev-parse HEAD)`).
2. Review the `manifest.json`, `metrics.json`, and per-scenario WAV diff. The
   pinned `labsound_commit` must remain a real commit in history (the gate
   checks existence/ancestry). Never update the pin without the matching
   reviewed corpus changes.
3. Re-run `golden_corpus_gate_test` plus the parameter sweep, spec/oracle,
   performance budgets, and sanitizer matrices. The gate's negative mutation
   checks (gain drift, click, frame shift, channel mismatch) must remain
   active; do not loosen tolerance policy or remove scenarios to hide a
   regression.
4. Update `tests/README.md` and `docs/SUPPORT_MATRIX.md` for any changed
   behavior, quirk, or supported capability.

### Upgrading tolerances, budgets, or support claims

- Golden tolerance changes are deliberate policy changes: update the manifest,
  document rationale in `tests/README.md`/`SUPPORT_MATRIX.md`, and keep the
  negative gate checks.
- Performance budgets live in `tests/resources_performance_test.cpp` and are
  documented in `tests/README.md`; do not divide budgets to make a regression
  pass. Use a platform report (`LABSOUND_PERF_REPORT`) to justify changes.
- A new platform/backend/device claim needs CI coverage where possible plus the
  required manual evidence below; update `docs/SUPPORT_MATRIX.md` and state
  explicitly what is still not claimed.

## Required local / manual checks not covered by CI

1. **Real hardware audio device smoke (mandatory per platform/backend release):**
   CI uses offline/mock/null devices only. Run
   `tests/manual/REALTIME_DEVICE_SMOKE.md` on every shipped platform/backend
   (macOS CoreAudio RtAudio/miniaudio, Linux ALSA/Pulse/JACK/miniaudio, Windows
   WASAPI miniaudio/RtAudio, iOS/Android routes) and retain the completed
   evidence table/logs. Cover start/stop, suspend/resume, peak/clipping,
   route/hotplug/reinitialize, multi-context limits, duplex/input if shipped,
   and a 10+ minute soak.
2. **Subjective HRTF listening:** run `tests/manual/HRTF_LISTENING.md` with
   headphones for perceptual checks; CI only runs objective HRTF metrics
   (`hrtf_objective_quality_test`). Keep listening results separate from CI
   gates.
3. **Platforms/backends not in the CI runtime matrix:** Windows/iOS/Android
   compile workflows do not prove runtime behavior. Perform platform build +
   device smoke manually before claiming support. MSVC sanitizer options are
   intentionally rejected by CMake; run Visual Studio's platform ASan or
   equivalent locally when changing Windows-specific code.
4. **Apple leak checking:** Apple Clang does not support standalone LSan and
   ASan `detect_leaks=1` is unavailable on macOS arm64 CI. Run the platform
   `leaks` tool (or a Linux LSan build) for leak-sensitive changes.
5. **Long-running soak and performance reports:** default CI soak counts are
   short. For release qualification run `soak_lifecycle_test` with raised
   `LABSOUND_SOAK_*` counts, and collect
   `LABSOUND_PERF_REPORT=... LABSOUND_PERF_VERBOSE=1
   resources_performance_test` reports on representative target hardware.
   Compare budgets and platform notes in `tests/README.md`; CI timing budgets
   are deliberately scaled for sanitizer/debug builds and shared runners.
6. **Upgrade gate / corpus refresh review:** dependency pin updates and golden
   corpus refreshes on a developer machine must follow the criteria above; CI
   enforces metadata/ancestry and golden equality but cannot judge whether a
   DSP change is intentional.

## Local reproduction commands

```sh
# Pinned-commit upgrade metadata gate
python3 tests/tools/verify_pinned_gate.py

# Release full suite (Debug uses the same command with -DCMAKE_BUILD_TYPE=Debug)
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j 4
ctest --test-dir build-release --output-on-failure

# Library-only mode (workflow parity)
cmake -S . -B build-library -DCMAKE_BUILD_TYPE=Release \
    -DLABSOUND_BUILD_TESTS=OFF -DLABSOUND_BUILD_TOOLS=OFF \
    -DCMAKE_INSTALL_PREFIX="$PWD/install"
cmake --build build-library --target install -j 4

# Sanitizer configurations
cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DLABSOUND_ENABLE_ASAN=ON -DLABSOUND_ENABLE_UBSAN=ON
ASAN_OPTIONS=abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
    ctest --test-dir build-asan --output-on-failure
cmake -S . -B build-tsan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DLABSOUND_ENABLE_TSAN=ON
TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1 \
    ctest --test-dir build-tsan --output-on-failure

# Structured performance report
LABSOUND_PERF_VERBOSE=1 LABSOUND_PERF_REPORT=/tmp/labsound-perf.json \
    build-release/bin/resources_performance_test
```

On Linux, configure the desired backend (`-DLABSOUND_PULSE=ON` by default,
`-DLABSOUND_ASOUND=ON`, or `-DLABSOUND_JACK=ON`). On platforms without
installed libnyquist/miniaudio packages, the pinned FetchContent revisions are
used automatically.
