# Architecture

Design notes for people changing the code. User-facing setup is in the [README](../README.md);
the classifier itself is covered in [SIGNAL-PROCESSING.md](SIGNAL-PROCESSING.md).

## System shape

```
  ┌─────────────────────────── Arduino Uno R4 WiFi ────────────────────────────┐
  │                                                                            │
  │  EMG shield ──► A0 ──► fft.hpp ──► logic.hpp ──► buzzer / vibration motor   │
  │                          │            │                                    │
  │                          └────────────┴──► wifi.hpp                        │
  └────────────────────────────────────────────────┬───────────────────────────┘
                                                   │ UDP multicast 239.255.0.1
                          ┌────────────────────────┴────────────────────────┐
                          │                                                 │
                 Processing main_logger                    (optional) Android app
                 CSV session + RAW logs                     alarm hand-off, config
```

## Firmware modules

The sketch is one translation unit: `main.ino` plus `.hpp` headers, no `.cpp` files. That is a
constraint of the Arduino IDE build, not a style choice, and it explains the include coupling below.

| Module | Owns | Notable exports |
| --- | --- | --- |
| `main.ino` | Startup sequence, main loop | `startup_wait()` |
| `fft.hpp` | Sampling, windowing, FFT, inference | `classify()`, `loop_fft()` |
| `logic.hpp` | Detection state machine, alarm, button, motor | `trigger_alarm()`, `warning_beep()`, `vibrate()` |
| `wifi.hpp` | BLE provisioning, transport, command dispatch | `send_event()`, `send_bytes()` |
| `runtime_variables.hpp` | Shared mutable state, event codes, buffers | `vReal[]`, event constants |
| `debounce.hpp` | Edge detection with a configurable hold time | `ButtonDebounce` |

### Include order is load-bearing

`main.ino` includes in this order, and it cannot be changed casually:

```
user/WifiSettings.h → user/Settings.h → runtime_variables.hpp → wifi.hpp → fft.hpp → logic.hpp
```

The dependency graph is genuinely circular at the module level and is broken with `extern`
declarations rather than headers:

- `fft.hpp` calls `send_evaluation_result()`, which lives in `wifi.hpp` — hence `wifi.hpp` first.
- `wifi.hpp` calls `trigger_alarm()`, `warning_beep()`, `vibrate()` and `button_short_press()`,
  which live in `logic.hpp` — declared as `extern` near the top of `wifi.hpp`.
- `logic.hpp` includes `wifi.hpp` itself, guarded by `#pragma once`.

Adding a new cross-module call means adding an `extern` declaration alongside the existing ones,
not reordering the includes.

## The main loop and its timing budget

```cpp
void loop() {
  loop_fft();    // blocks ~64 ms collecting one window, then transforms it
  loop_wifi();   // drains at most one inbound packet
  loop_logic();  // one classification, state machine, outputs
}
```

`collect_samples()` paces itself with `delayMicroseconds(1000000 / samplingFrequency)`, so one
iteration is **at least 64 ms** with the shipped settings. Everything downstream inherits that
period:

| Quantity | Nominal | Actual |
| --- | --- | --- |
| One classification | — | ~64 ms (one FFT window) |
| Majority-vote window | 100 ms (`initialFilteringWindow`) | **≈390 ms** — six windows |
| Event start → first beep | — | ~1.4 s, dominated by `filteringDelay` |

The 16 ms sample gate inside `trigger_system()` (`initialFilteringWindow / filteringSamples`)
therefore never actually blocks — each loop iteration contributes exactly one vote. The nominal
value is kept because changing it would alter tuned behaviour for no benefit.

This is also why debug output must stay behind a flag: `Serial.print` at 500000 baud inside the
detection path adds latency to every window.

## Detection state machine

Lives in `trigger_system()` in `logic.hpp`.

```
        ┌──────────┐  ≥4 of 6 votes positive   ┌───────────────┐
        │   idle   │──────────────────────────►│ event running │
        └──────────┘                           └───────┬───────┘
             ▲                                         │
             │  negative for eventTimeout (8 s)        │ held past filteringDelay (1 s)
             └─────────────────────────────────────────┤
                                                       ▼
                                          warning beep, every beepInterval (2 s)
                                                       │ after maxBeepCount (4)
                                                       ▼
                                                     alarm
                                                       │ button press
                                                       ▼
                                          gracePeriod (5 s), detection paused
```

Two independent noise-rejection layers: the majority vote rejects transient misclassifications,
and the escalation timers reject short genuine clenches that are not worth waking up for.

Re-entry within `eventTimeout` resumes the previous event (`CONTINUED`) and keeps the beep counter,
so repeated brief clenches still escalate rather than resetting each time.

## Button gestures

Three `ButtonDebounce` instances on one pin, each with a longer hold time. All three see every
sample; each fires when its own interval is satisfied.

| Instance | Hold | Fires on | Effect |
| --- | --- | --- | --- |
| `button_input_short` | 50 ms | press | Dismiss alarm, reset state; 3× ends the session |
| `button_input_long` | 800 ms | release | Toggle FFT streaming |
| `button_input_longer` | 9000 ms | press | Start assisted threshold calibration |

The long and longer debouncers are only updated while `millis() < 120000`, so setup gestures are
unreachable after the first two minutes — a sleepy press at 3am cannot start a calibration.

Session-ending is additionally locked for 15 s after an alarm, for the same reason.

## Host link

Two transports, chosen once at startup:

- **UDP multicast** (default) — send on `239.255.0.1:4000`, listen on `239.255.0.1:4001`. Any host
  on the LAN can join without knowing the device address. Requires multicast on the network;
  phone hotspots often block it.
- **TCP on port 9334** — selected automatically when credentials arrived over BLE, i.e. when the
  phone app provisioned the device and therefore already knows its address.

BLE advertises a single write/read characteristic during setup only, accepting `SSID"PASSWORD` and
replying with the acquired IP. It is torn down once the network is up, because BLE and WiFi share
one radio and the spectrum stream needs the throughput.

If the network is not up after ~25 s (a `uint8_t` counter wrapping at 100 ms per step), the device
calls `NVIC_SystemReset()` and retries from a clean state.

### Packet framing

There is no header. Packets are told apart by **length**, which is why adding one needs care:

| Length | Meaning |
| --- | --- |
| 1 | Event code |
| 3 | Version reply or output-settings reply, disambiguated by byte 0 |
| 4 | Sampling parameters — resent every 256 spectrum frames for late joiners |
| 11 | Live SVM score, classification and active threshold |
| *n* × 9 | Batch of `data_element` (timestamp `u32`, class `bool`, score `float`, packed) |
| anything else | Raw spectrum, one little-endian float per bin |

With the shipped settings a spectrum is 128 bytes and a batch is 1350, so neither collides with the
short fixed-size replies. Verify that property holds before introducing a new fixed size.

`data_element` is `#pragma pack(1)` so the host can parse it byte-for-byte. UDP loss is acceptable
for spectrum and batch traffic; the alarm trigger is the one command that is explicitly
acknowledged.

## Host tools

**`main_logger`** writes two files per session under `data/RECORDINGS/`: a human-readable event log
and a `RAW/` file with every classification and score. It detects device reboots by watching for
timestamps going backwards and rewrites the offset so the session stays on one timeline.

It also carries the only in-repo way to toggle the device's outputs — keys `v`, `b`, `r`, `i` — 
which matters because `vibration_enabled` defaults to `false` and nothing else here can switch it on.

**`fft_recorder_for_training`** captures the training set. It skips event, reply and batch packets
explicitly so they can never be mistaken for spectrum data and corrupt a training row.

## Verifying the Processing sketches

There is no headless Processing compiler. To type-check a `.pde` without installing Processing,
exploit the fact that Processing's preprocessor just wraps the sketch in a class extending
`PApplet`:

1. Write a stub `processing/core/PApplet.java` declaring the members the sketch uses (`size`,
   `background`, `fill`, `text`, `map`, `millis`, `createWriter`, `width`, `height`, `key`, …).
2. Hoist the sketch's `import` lines to the top, wrap the rest in
   `public class Sketch extends PApplet { … }`, and add `import java.util.*;` — Processing
   auto-imports it.
3. `javac -sourcepath stub;gen gen/Sketch.java`

This catches undefined symbols, type errors and typos. It does not catch runtime or rendering
behaviour, so a real run is still needed before trusting a night's recording.
