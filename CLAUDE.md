# CLAUDE.md

Project context for AI coding assistants. Human-facing setup and usage lives in
[README.md](README.md); deeper design notes are under [docs/](docs/).

## What this is

Jaw Clenching Project — KIT Ubiquitous Computing, WS 2025/26.

An Arduino Uno R4 WiFi reads surface EMG from the *temporalis* muscle, transforms each 64-sample
window into a spectrum, classifies it with a linear SVM trained on the wearer's own data, and
escalates from warning beeps to an alarm when clenching persists. Events stream to a Processing
logger over UDP multicast.

There is no test suite and no CI. Verification is a compile plus a hardware check.

## Layout

```
Arduino/main/                          firmware — open main.ino in the Arduino IDE
  main.ino                             startup, then loop_fft / loop_wifi / loop_logic
  fft.hpp                              sampling, Hamming window, FFT, SVM inference
  logic.hpp                            detection state machine, alarm, button, motor
  wifi.hpp                             BLE provisioning, UDP multicast / TCP link
  runtime_variables.hpp                shared state + the host event protocol
  debounce.hpp                         debouncer behind the three button gestures
  user/Settings.h                      all tunables: timings, GPIO, SVM weights, tunes
  user/Notes.h                         note frequency table, vibration durations
  user/WifiSettings.h                  credentials — GITIGNORED, copy the .example
Processing/main_logger/                session logger + live spectrum
Processing/fft_recorder_for_training/  training data capture
data_classification_training.py        SVM training
docs/                                  architecture and signal-processing notes
```

## Building and verifying

```bash
arduino-cli compile --fqbn arduino:renesas_uno:unor4wifi Arduino/main
```

Requires the `arduino:renesas_uno` core plus the `Arduino_CMSIS-DSP` and `ArduinoBLE` libraries.
The CMSIS-DSP architecture warning is expected and harmless.

Baseline to compare against: **228,496 bytes flash (87%), 16,152 bytes RAM (49%)**. Flash is the
tight one — a change adding several KB needs justification.

The Processing sketches have no headless compiler. To type-check them without installing
Processing, wrap the `.pde` in a class extending a stub `PApplet` and run `javac`; see
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md#verifying-the-processing-sketches).

## Invariants — breaking these is silent, not loud

- **`freq_bin` uses integer division on purpose.** `samplingFrequency / samples` evaluates to `15`,
  not `15.625`, and that decides how many low bins get cleared as noise. The shipped SVM weights
  were trained against exactly that binning. Making it a float division silently invalidates the
  model without any compile error.
- **`classification_threshold` is load-bearing, not a sensitivity knob.** The weights are fit on
  standardised features but applied to raw magnitudes, so the decision boundary is *not* at zero.
  At threshold 0 the classifier performs at chance. See
  [docs/SIGNAL-PROCESSING.md](docs/SIGNAL-PROCESSING.md#the-traindeploy-space-mismatch).
- **Changing `samples` or `samplingFrequency` requires retraining.** One weight per bin;
  `Settings.h` has a `static_assert` on the count.
- **Event codes in `runtime_variables.hpp` are a wire format.** Mirrored in `main_logger.pde` and
  used by an external Android app. Append only — never renumber or reuse.
- **Packets are dispatched by length, not by a header.** Before adding a fixed-size packet, verify
  it cannot collide with a spectrum packet (`samples / 2 * 4` bytes) or a classification batch (a
  multiple of 9). Both parsers must change together.
- **Keep a batch under ~1400 bytes** (`elements_size * 9`, currently 1350) or the UDP packet
  fragments and reception fails.
- **`BLE.setLocalName("BruxismDetector")` is an identifier, not a label.** The companion phone app
  scans for that exact string. Do not rename it during rebranding.
- **`vibrate()` is non-blocking and needs `update_motor()` to keep running.** It is unsafe wherever
  the main loop is blocked — use `vibrate_blocking()` there. `main.ino` has `startup_wait()` for
  exactly this reason.
- **`vibration_enabled` defaults to `false`** and is switched on at runtime, so a board without the
  DRV8833 attached behaves like a buzzer-only build. Code must not assume the motor is present.

## Conventions

- Comments and identifiers in English.
- Firmware is `.ino` plus `.hpp` headers, no `.cpp`. The IDE compiles it as one translation unit
  and the headers depend on that.
- **Include order in `main.ino` matters**: `wifi.hpp` → `fft.hpp` → `logic.hpp`. `fft.hpp` calls
  into `wifi.hpp`, and `wifi.hpp` forward-declares the `logic.hpp` symbols it needs. Adding a
  cross-module call means adding an `extern`, not reordering includes.
- User-tunable knobs go in `user/Settings.h` with the unit and effect in a comment; internal state
  goes in `runtime_variables.hpp`.
- Debug output belongs behind a flag (`DEBUG_MOTOR`, `TESTING_TONES`), never in the hot path — the
  detection loop runs every ~64 ms.
- Serial is **500000 baud**.
- `user/WifiSettings.h` is gitignored. Never commit credentials; edit `WifiSettings.h.example`.

## Where the bodies are buried

Documented rather than fixed, because fixing them changes tuned behaviour:

- `initialFilteringWindow = 100` ms is nominal and unreachable — one FFT window alone takes 64 ms,
  so a full six-sample majority vote really takes **≈390 ms**.
- `count >= 2 * (filteringSamples / 3)` uses integer division, so "two thirds" is only exact when
  `filteringSamples` is a multiple of 3.
- `sampleIndex` starts at `filteringSamples - 1`, so the first vote after boot fires on a single
  real sample. Harmless: it can never reach the threshold, so the first vote is always negative.
- `arm_cmplx_mag_f32` treats CMSIS's packed DC and Nyquist as one complex pair, mashing them into
  bin 0. Harmless because bin 0 is zeroed as noise anyway.
- The training script's cross-validation accuracy is measured in standardised space, so it is
  optimistic relative to the classifier that actually ships.

## Attribution

Based on [LollosoSi/bruxism-detector](https://github.com/LollosoSi/bruxism-detector) (GPL-3.0),
which contributed the firmware architecture, the UDP protocol and the Processing tooling. Keep the
attribution in the README and the LICENSE file intact.
