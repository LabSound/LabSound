# Manual realtime audio-device smoke evidence (per platform)

This checklist is **manual and hardware-dependent**. CI runs the deterministic
headless audit `realtime_callback_audit_test` (offline `AudioDevice_Null`, the
mock backend, and a test callback device) and does **not** open real audio
devices. Before a release or platform qualification, record smoke evidence here
for every supported platform/backend combination that ships.

## Evidence record (fill one row per platform/backend run)

| Field | Value |
| --- | --- |
| Platform / arch | e.g. macOS arm64, Linux x86_64, Windows x86_64, iOS arm64, Android arm64 |
| Backend / API | RtAudio CoreAudio, miniaudio WASAPI, miniaudio ALSA/Pulse, etc. |
| Git commit | full SHA tested |
| OS / driver version | OS build and audio driver/API version |
| Output device | name, transport (built-in/headphones/USB/HDMI), channels |
| Input device (if duplex) | name, channels |
| Sample rate / callback buffer | e.g. 48000 Hz / 128 frames |
| Tester / date | name and UTC date |
| Artifacts | logs, recording, CPU/RSS samples, screenshots or file paths |

## Platform coverage required

| Platform | Backends / APIs that must be smoked | Minimum device setup |
| --- | --- | --- |
| macOS (arm64, x86_64) | RtAudio CoreAudio (default); miniaudio CoreAudio if shipped | Built-in output + wired/USB headphones; 44.1 and 48 kHz stereo |
| Linux (x86_64, arm64) | RtAudio ALSA (default build); RtAudio Pulse/JACK where configured; miniaudio ALSA/Pulse if shipped | Default ALSA/Pulse sink + USB/headphone; 44.1 and 48 kHz stereo |
| Windows (x86_64) | miniaudio WASAPI (default); RtAudio WASAPI if shipped | Default WASAPI playback + USB headphones; 44.1 and 48 kHz stereo |
| iOS (arm64) | miniaudio CoreAudio | Built-in speaker and headphones/Bluetooth route; 44.1/48 kHz |
| Android (arm64) | miniaudio OpenSLES/AAudio | Built-in speaker and wired/Bluetooth route; 48 kHz |

If a platform/backend combination is not shipped, mark it "not shipped" with a
link to the build/matrix definition instead of leaving it blank. Platform
compile/CI evidence is not a substitute for device playback evidence.

## Smoke checklist (run on every required platform/backend)

| ID | Check | Procedure | Pass criteria / evidence |
| --- | --- | --- | --- |
| R1 | Device enumeration | Enumerate devices with the backend and select default output | Expected device list and default flags; no crash/log error; record device name |
| R2 | Start / audible output | Create realtime context, play a 440 Hz sine and a short voice/sample clip | Audible clean output, no immediate glitch/crackle; process responsive |
| R3 | Peak / clipping behavior | Play full-scale and intentionally over-full-scale (`gain > 1`) signal | Backend/output clips to `[-1, 1]` without crash or runaway values; note distortion only at clipping |
| R4 | Suspend / resume | While playing, call `AudioContext::suspend()`, wait, call `resume()`; repeat 10+ times | Output stops during suspend, time/transport does not silently advance, resume continues cleanly; no hang/deadlock; record timing |
| R5 | Start / stop / close lifecycle | Start/stop/close/recreate context and device 100 times, including stop then immediate start | No hang, stale audio, crash, or leaked device handles; record cycle time/log |
| R6 | Device reinitialize / route change | Call `backendReinitialize()` or trigger default-device/route change (unplug/replug, Bluetooth route switch) | Recovers to audible output on valid device; clean failure/log if no device; no crash |
| R7 | Runtime graph update | While playing, queue connect/disconnect/parameter changes and `onended` events | Edits apply on callback thread, events dispatch on update thread, no click/zipper beyond documented disconnect fade, no deadlock |
| R8 | Multiple contexts / devices | If backend supports it, create two contexts simultaneously (miniaudio); for RtAudio test sequential contexts only | miniaudio: both independent streams play/teardown; RtAudio: document single global context limitation, no concurrent devices |
| R9 | Input / duplex (if input shipped) | Open input + output, run microphone loopback/monitor, exercise capture ring overflow | Audio routes correctly, input does not crash/USE unfilled data; note dropped/latent input under overflow |
| R10 | Long soak | 10+ minutes continuous playback with motion/graph/parameter updates and repeated suspend/resume | No drift/crash/hang, stable CPU/RSS (record before/after), no growing glitches; attach logs/measurements |

## Realtime evidence notes

- LabSound does not expose built-in underrun/peak/transport counters in the
  public API. For R3/R4/R10 record peak/clipping via a capture/recording or OS
  audio meter, note any audible underrun/dropout, and rely on
  `SamplingInfo`/`currentTime()` checks for transport. The test callback
  harness in `realtime_callback_audit_test` covers expected counter behavior;
  hardware backend status flags (RtAudio `status`, miniaudio flags) are
  currently ignored by LabSound.
- Quiet LabSound logging (`lab::log_set_quiet(1)`) or install a lock callback before
  enabling console/file logging on realtime threads; the process-global logger
  is not internally locked by default.
- Do not perform file I/O, allocation, blocking locks, or logging in
  application audio callbacks. In particular `AudioDevice_Mockaudio` writes a
  WAV file from its callback when its capture buffer fills and is for
  test/dev use only.
- RtAudio uses a process-global `RtAudio` instance; do not create/destroy
  multiple RtAudio devices concurrently. miniaudio reference-counts a shared
  context and is the multi-device option to verify in R8.
- Record any failure with the exact commit, backend/API, OS/device, sample
  rate/buffer, and whether the failure is audible, a crash/hang, or a log-only
  diagnostic. Reduce device-specific failures to a deterministic test where
  possible before closing the release item.
