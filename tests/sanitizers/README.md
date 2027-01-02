# Sanitizer triage and waiver policy

LabSound sanitizer CI configurations are defined in
`.github/workflows/sanitizers.yml` and enabled by CMake options:

```sh
# Address + UndefinedBehavior sanitizers (combined)
cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DLABSOUND_ENABLE_ASAN=ON -DLABSOUND_ENABLE_UBSAN=ON
cmake --build build-asan -j
ASAN_OPTIONS=abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  ctest --test-dir build-asan --output-on-failure

# LeakSanitizer (GCC/Clang Linux; standalone leak-only configuration)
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

Sanitizer options are mutually exclusive as documented by CMake
(`TSan` cannot combine with `ASan`/`LSan`; choose ASan or standalone LSan).
`LABSOUND_ENABLE_LSAN=ON` requires a compiler supporting `-fsanitize=leak`;
Apple Clang does not support it, so macOS CI uses ASan+UBSan and Linux CI runs
LSan. MSVC sanitizer wiring is intentionally rejected rather than silently
ignored; use Visual Studio's platform ASan option when adding Windows CI.

## Triage workflow

1. Reproduce with a focused CTest target and the exact sanitizer/options from
   CI (`ASAN_OPTIONS`/`UBSAN_OPTIONS`/`LSAN_OPTIONS`/`TSAN_OPTIONS`), keeping
   the full stack trace and failing test name.
2. Classify the finding:
   - **LabSound-owned** (`src/`, `include/`, `third_party/` code compiled by
     this repository): fix it. Do not add a waiver.
   - **Third-party dependency** (for example fetched libnyquist/miniaudio):
     prefer a minimal, documented, idempotent CMake patch applied to the
     fetched source (`cmake/patch_*.cmake`) and add a regression test where
     practical. If a patch is not possible, record a waiver below.
   - **Platform/toolchain limitation** (for example Apple ARM lacks
     `detect_leaks`/`-fsanitize=leak`): document the platform equivalent
     (Linux LSan job, macOS `leaks` tool) rather than suppressing globally.
3. Re-run the focused test and the full sanitizer suite; record the result in
   the findings log below or in the commit message.
4. Waivers must be minimal and auditable: no blanket `detect_leaks=0` or
   disabling sanitizers for a whole job. Each waiver must state the tool and
   configuration, exact finding/signature, root-cause evidence, scope, owner,
   linked issue, and removal condition. Put suppression files under
   `tests/sanitizers/` (or set per-job sanitizer options in the workflow) and
   review them on dependency upgrades. Waivers do not expire silently.

## Findings log

| Finding | Tool / config | Disposition |
| --- | --- | --- |
| `nqr::ScanForChunk` heap-buffer-overflow reading `d[i+1..i+3]` past the end of WAV data (`Common.h:587`), triggered for valid and malformed WAVs | ASan+UBSan on fetched libnyquist | Fixed in pinned libnyquist `00d0b53` (bounds check `i + 3 < count`, previously carried in `cmake/patch_libnyquist.cmake`, which remains an idempotent compatibility fallback); no active waiver |
| Standalone LSan leaks: `SfxrNode::Sfxr` raw `new` leak (4520 B/node), libnyquist WAV encoder `GenerateChunkCodeChar` 4-byte chunk leaks, Vorbis `OggVorbis_File` struct + constructor-throw leaks, and FLAC decoder leak on constructor error path | LSan `report_objects=1:exitcode=23` (Ubuntu) | Fixed in LabSound (SfxrNode `unique_ptr`) and pinned libnyquist `00d0b53` (free WAV chunk codes; RAII for Vorbis/FLAC decoder handles and cleanup on failed decode); no active waiver |
| `PannerNode::setPanningModel(static_cast<PanningModel>(99))` UBSan load-of-invalid-enum report at `PannerNode.cpp:310` | UBSan `halt_on_error=1` (`panner_node_oracle_test`) | Fixed: `PanningModel` now has fixed underlying type (`enum PanningModel : int`) and invalid values still throw `std::invalid_argument`; no waiver |
| FLAC decode UBSan `shift-base` in bundled `third_party/FLAC/src/bitreader.c:425` (`FLAC__int32` signed left shift in `FLAC__bitreader_read_raw_int32`) | UBSan `halt_on_error=1` / `-fno-sanitize-recover=all` in `audio_io_codecs_test` | **Active scoped waiver (third-party):** `cmake/libnyquist.cmake` adds `-fno-sanitize=undefined` to the fetched `libnyquist` target only when `LABSOUND_ENABLE_UBSAN=ON`; ASan/LSan/TSan remain enabled for libnyquist, LabSound and tests stay fully UBSan-instrumented. Evidence: stack in `FlacDecoder.cpp` -> FLAC bitreader; valid FLAC fixture triggers signed shift overflow in third-party code. Owner: test infra; removal condition: upgrade libnyquist/FLAC to a revision fixing the shift or replace the bundled FLAC source, then remove the target option and re-run UBSan+ASan. |
| Realtime callback/control data races: `AudioDestinationNode::_last_info` plain copy read by update/control threads, `AudioContextInterface::_currentTime` plain double, `m_automaticPullNodesNeedUpdating` plain bool, and update-thread `graphKeepAlive`/idle-exit lifecycle | TSan `halt_on_error=1` (`realtime_callback_audit_test`) | Fixed: destination publishes a lock-free atomic `SamplingInfo` snapshot; interface time is `std::atomic<double>`; automatic-pull dirty flag is atomic; update thread stays alive until `close()`/destruction and is joined there; offline dispatch runs every rendered quantum; `suspend`/`resume` null guards fixed. No waiver |
| Callback-path global mutex on every render quantum from `ConcurrentQueue::try_pop` in `AudioSummingJunction::handleDirtyAudioSummingJunctions` | Code audit + allocation/lock audit (`realtime_callback_audit_test`) | Fixed: dirty summing-junction queue uses the lock-free moody `ConcurrentQueue`; steady-state callback allocation audit is zero for the representative graph; no waiver |
| `AudioDevice_Mockaudio::render` double-counted rendered frames (`rendered += kRenderQuantum` plus copied samples) | Functional audit (`realtime_callback_audit_test`) | Fixed: count frames only when copied to output; preallocated buses and atomic transport/buffer-full state; no waiver |
| Apple Clang rejects `-fsanitize=leak` / ASan `detect_leaks=1` | ASan on macOS arm64 | Tool limitation; Linux CI runs standalone LSan job, macOS CI runs ASan+UBSan without leak detection; no code waiver |

The only active waiver is the scoped third-party libFLAC UBSan waiver above;
all ASan/LSan/TSan instrumentation and all LabSound/test UBSan checks remain
unwaived.
