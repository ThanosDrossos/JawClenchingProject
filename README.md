# Jaw Clenching Project

**KIT — Ubiquitous Computing, WS 2025/26 · Thanos Drossos**

A wearable that detects nocturnal jaw clenching — *bruxism* — from a surface EMG signal and
interrupts it before the teeth take damage. Three electrodes across the forehead pick up the activity of the
*temporalis* muscle; an Arduino Uno R4 WiFi turns the signal into a frequency spectrum, classifies
it with a linear SVM trained on the wearer's own data, and responds with escalating feedback.
Every event is streamed to a desktop logger so a night can be reviewed afterwards.

The project is a study in on-device machine learning under tight constraints: the whole classifier
is a 32-element dot product, inference runs inside the sampling budget of a 1 kHz signal, and the
model is trained per user because EMG amplitude varies far too much between people for a shared
one to work.

---

## Contents

- [How it works](#how-it-works)
- [Safety notice](#safety-notice)
- [Repository layout](#repository-layout)
- [Hardware](#hardware)
- [Software prerequisites](#software-prerequisites)
- [Electrode placement](#electrode-placement)
- [Build and run](#build-and-run)
- [Training the model](#training-the-model)
- [Tuning the threshold](#tuning-the-threshold)
- [Button gestures](#button-gestures)
- [Configuration reference](#configuration-reference)
- [Alarm melodies](#alarm-melodies)
- [Network protocol](#network-protocol)
- [Known limitations](#known-limitations)
- [Attribution and licence](#attribution-and-licence)

---

## How it works

```
 EMG electrodes → EMG shield → A0
                                │
                    64 samples @ 1 kHz
                                │
                  Hamming window → FFT (CMSIS-DSP)
                                │
                    magnitudes, bins ≤ 60 Hz cleared
                                │
                  linear SVM: score = w · x + b
                                │
                   score ≥ threshold → "clenching"
                                │
              majority vote: 6 classifications per 100 ms
                                │
   ┌────────────────────────────┴────────────────────────────┐
   │                                                          │
 warning beeps (up to 4, every 2 s)              UDP multicast → desktop logger
   │                                                          │
 alarm melody + vibration                          <date>.csv, <date>_RAW.csv
```

The response is deliberately two-stage. A short warning tone is meant to make the jaw relax
*without* waking the sleeper — the same idea as [classical conditioning](https://en.wikipedia.org/wiki/Classical_conditioning).
Only when four warnings in a row fail does the device play an alarm melody loud enough to wake up,
which then has to be dismissed with the button.

Individual classifications are far too noisy to act on, so six of them are collected over 100 ms
and a clench is only accepted when at least two thirds came back positive. That majority vote is
what makes the detector usable in practice.

## Safety notice

**Never wear the electrodes while the circuit is connected to mains power in any way** — not
through a charger, not through a laptop, not through a desktop. Use a battery. A power bank that
is itself charging from the wall does not count as a battery.

This is a student project, not a medical device. Its output has not been clinically validated and
it must not be used for diagnosis.

## Repository layout

| Path | Description |
| --- | --- |
| `Arduino/main/` | Device firmware. Open `main.ino` in the Arduino IDE. |
| `Arduino/main/user/` | Everything meant to be edited by hand: settings, weights, credentials, note table. |
| `Processing/main_logger/` | Desktop logger. Draws the live spectrum and writes the session CSVs. |
| `Processing/fft_recorder_for_training/` | Records the training set for the SVM. |
| `data_classification_training.py` | Trains the model and prints the code to paste into `Settings.h`. |
| `docs/` | Design notes: [architecture](docs/ARCHITECTURE.md), [signal processing](docs/SIGNAL-PROCESSING.md). |

Firmware modules:

| File | Responsibility |
| --- | --- |
| `main.ino` | Startup sequence and the three-call main loop |
| `fft.hpp` | Sampling, windowing, FFT, SVM inference |
| `logic.hpp` | Detection state machine, alarm, button gestures, vibration motor |
| `wifi.hpp` | BLE provisioning, UDP multicast / TCP host link |
| `runtime_variables.hpp` | Shared state and the host event protocol |
| `debounce.hpp` | Small debouncer used for the three button gestures |
| `user/Settings.h` | Timings, thresholds, GPIO, SVM weights, alarm tunes |
| `user/Notes.h` | Note frequency table and vibration durations |
| `user/WifiSettings.h` | Network credentials — **gitignored**, copy from `.example` |

## Hardware

| Item | Notes |
| --- | --- |
| Arduino Uno R4 WiFi | The firmware uses the Renesas core and the Cortex-M4 DSP instructions |
| [Olimex SHIELD-EKG-EMG](https://www.olimex.com/Products/Duino/Shields/SHIELD-EKG-EMG/open-source-hardware) | EMG front end, output read on `A0` |
| 3 EMG electrodes + pads | Two over the muscle, one reference |
| Passive buzzer, 12 mm | Positive lead to pin **5**, other lead to GND |
| Push button, 12×12 mm | One lead to pin **3**, other to GND (internal pull-up, active low) |
| DRV8833 motor driver + ERM vibration motor | `IN1` to pin **9**, `IN2` to pin **10**. Optional |
| Conductive gel | Ultrasound gel works. Do not run the electrodes dry |
| Elastic headband | Holds the electrodes in place and makes them reusable |
| Battery or power bank | Mandatory during use, see the safety notice |

Enclosures that fit this build: [modular enclosure](https://www.printables.com/model/1251532-bruxism-detector-modular-enclosure)
and a [belt adapter](https://www.printables.com/model/1259715-belt-addon-for-modular-bruxism-detector-enclosure)
for daytime use.

The vibration motor is **disabled on every boot** and switched on at runtime — see
[Configuration reference](#configuration-reference). A board without the driver attached therefore
behaves exactly like a buzzer-only build.

## Software prerequisites

- **Arduino IDE** with the *Arduino UNO R4 Boards* core and the `Arduino_CMSIS-DSP` and
  `ArduinoBLE` libraries
- **Processing 4** for the two desktop sketches
- **Python 3** with `numpy`, `pandas` and `scikit-learn`:
  ```bash
  pip install numpy pandas scikit-learn
  ```

## Electrode placement

Three electrodes: one reference away from the muscle, two over it.

- **Reference** — centre of the forehead, away from the temples.
- **Signal pair** — symmetrically over the temples. To find the spot, put a finger on your temple
  and clench lightly; the right position is where the muscle is felt contracting, sometimes
  visibly so.

Move hair out of the way, and always use conductive gel — dry electrodes give a signal the model
cannot work with.

## Build and run

1. Wire the shield, electrodes, button, buzzer and (optionally) the motor driver.
2. Copy the credentials template and fill in your network:
   ```bash
   cp Arduino/main/user/WifiSettings.h.example Arduino/main/user/WifiSettings.h
   ```
   The real file is gitignored so credentials are never committed. The board joins 2.4 GHz
   networks only; if it cannot connect within ~25 s it reboots and retries.
3. Open `Arduino/main/main.ino` in the Arduino IDE, select **Arduino UNO R4 WiFi**, upload.
4. Train the model and paste the result into `Settings.h` — see below. Until that is done the
   detector runs with the reference weights, which were trained on a different person and will not
   classify your signal correctly.
5. Run `Processing/main_logger` before going to sleep, and keep the computer awake.
6. Put on the electrodes and power the device. Detection is suppressed for the first 5 seconds
   (the grace period), and the escalation is slow enough that settling into bed does not set it
   off: roughly 1.5 s of continuous clenching before the first warning, and four warnings before
   an alarm. Press the button once after lying down to restart the grace period.
7. Three short button presses end the session; the logger saves and closes.

Route the cables so they run straight from your head to the device — mounting it on the wall above
the bed or on a bedside table behind your head lets you turn over without pulling on the electrodes.

Sessions are written to `Processing/main_logger/data/RECORDINGS/`:

| File | Contents |
| --- | --- |
| `<date>.csv` | Event log: clenching start/stop, beeps, alarms, button presses, device resets |
| `RAW/<date>_RAW.csv` | Every classification with its SVM score and timestamp |

Both are semicolon-separated. The RAW file exists so detection strategies can be re-evaluated
offline against a real night without having to record it again.

## Training the model

EMG amplitude depends on skin, electrode placement and anatomy, so the model has to be trained per
person. Do this once, in daylight, sitting still.

1. Long-press the device button until you hear the confirmation beeps. FFT streaming is now on.
   *(This gesture only works during the first two minutes after boot.)*
2. Run `Processing/fft_recorder_for_training`. The window shows how many rows each class has.
3. Press `n` and record the **non-clenching** class: sit still, then move, swallow, cough, look
   around. Everything that must *not* trigger the detector belongs in here.
4. Press any other key to pause.
5. Press `c` and record the **clenching** class. Start already clenching, hold moderately — not as
   hard as you can — and vary the pressure a little.
6. Press any other key to pause, then `s` to save and quit.

Aim for a comparable number of rows in both classes; a lopsided set biases the model toward
whichever class was recorded longer.

7. Move `clenching.csv` and `non_clenching.csv` next to `data_classification_training.py` and run:
   ```bash
   python data_classification_training.py
   ```
8. Paste the printed `weights`, `bias` and `classification_threshold` into
   `Arduino/main/user/Settings.h` and upload again.

The script also reports cross-validated accuracy for several kernels. Only the linear one runs on
the device — the others are there as a diagnostic. If a non-linear kernel scores far better, the
recordings are usually the problem, not the model. The script warns explicitly when the two score
ranges overlap, which means no threshold can separate them.

> Changing `samples` or `samplingFrequency` in `Settings.h` invalidates the trained weights. There
> is one weight per frequency bin, and the bin width decides what each weight means.

## Tuning the threshold

The threshold decides how hard you have to clench before the device reacts. Too low and false
positives will keep you awake; too high and it never fires. Three ways to set it, in increasing
order of effort:

**From the training script.** It prints a suggested value derived from your recordings, placed 30 %
of the way from the clenching mean back toward the relaxed mean. A good starting point that should
still be verified in practice.

**Assisted calibration on the device.** *(Only within the first two minutes after boot.)*
Hold the button for about 9 seconds — past the first beep, which would toggle FFT streaming if you
released there — until the rising tone stops. Then follow the serial console at **500000 baud**:

- Relax the jaw, press once to start recording, move around normally, press again to stop.
- Clench *before* starting, press once to record, press again to stop.
- The console prints both averages and a suggested threshold.

If the relaxed average is close to or above the clenching one, something is wrong with the setup
rather than the threshold — reposition the electrodes, add gel, and move away from chargers and
other sources of interference.

**By hand.** Long-press to enable streaming and watch the scores on the serial console while
clenching and relaxing. Pick a value above the highest relaxed score and below the lowest clenching
one. The desktop logger shows the live score and the active threshold in its bottom-right corner.

The threshold is also settable at runtime over the network, which is what the `SET_EVALUATION_THRESHOLD`
command is for — useful for trying values without reflashing. It resets on reboot.

## Button gestures

One button, distinguished by how long it is held:

| Gesture | Effect |
| --- | --- |
| Short press | Dismiss the alarm, reset the event state, start a 5 s grace period |
| 3× short press | End the tracking session. Locked for 15 s after an alarm so a half-asleep press cannot stop the recording |
| Long press (~0.8 s) | Toggle FFT streaming |
| Hold ~9 s | Start assisted threshold calibration |

The last two are only available during the first two minutes after boot, so a sleepy press in the
middle of the night cannot start a calibration by accident.

## Configuration reference

All of this lives in `Arduino/main/user/Settings.h`.

### Detection and escalation

| Variable | Description |
| --- | --- |
| `filteringDelay` | Ignore an event for its first *n* ms, to rule out false positives |
| `firstBeepDelay` | Delay from event start to the first warning beep |
| `beepInterval` | Time between warning beeps |
| `maxBeepCount` | Warning beeps before the alarm takes over |
| `eventTimeout` | Silence needed before an event counts as finished |
| `gracePeriod` | Detection pause after a button press, to reposition in bed |
| `initialFilteringWindow` | Length of the majority-vote window |
| `filteringSamples` | Classifications collected per window; a clench needs ≥ ⅔ positive |
| `warning_beep_duration` | Length of the warning tone |
| `warning_beep_wait` | Pause after the tone when no vibration motor is fitted |

### Signal processing

| Variable | Description |
| --- | --- |
| `samples` | FFT window size, power of two. **Retrain after changing** |
| `samplingFrequency` | Sample rate in Hz. **Retrain after changing** |
| `weights`, `bias` | Trained linear SVM, from the training script |
| `classification_threshold` | Decision threshold; also settable at runtime |
| `elements_size` | Classifications buffered before a batch is sent. Keep the batch under 1400 bytes or the UDP packet fragments and the host drops it |

### Hardware and debugging

| Variable | Description |
| --- | --- |
| `analog_pin`, `BUTTON`, `BUZZER`, `MOTOR1`, `MOTOR2` | Pin assignments |
| `android_alarm_timeout` | How long to wait for the phone to acknowledge an alarm before taking over |
| `TESTING_TONES` | Uncomment to start/stop a tune with a single button press |
| `DEBUG_MOTOR` | Uncomment to trace vibration motor activity on the serial console |

### Output devices

Buzzer and vibration motor are switched at runtime, not by recompiling. In
`runtime_variables.hpp` the buzzer starts enabled and the motor starts **disabled**, so a board
without the DRV8833 attached behaves like a buzzer-only build.

To toggle them, run the logger and press:

| Key | Effect |
| --- | --- |
| `v` | Toggle the vibration motor |
| `b` | Toggle the buzzer |
| `r` | Re-read the device's output state |
| `i` | Ask for the firmware version |

The current state is shown in the bottom-left corner of the logger window. Flip the defaults in
`runtime_variables.hpp` if you want the motor on from boot.

## Alarm melodies

`Notes.h` defines note frequencies from C4 to B8 and a set of note lengths, so tunes can be written
symbolically. Everything lives in the `Notes` namespace.

```cpp
struct tune {
  int tone_num;                // How many notes
  unsigned int tones[30];      // Frequencies in Hz
  unsigned int durations[30];  // How long each note sounds, ms
  unsigned int waits[30];      // Delay before the next note, ms
};

namespace Notes {
  tune drier{
    4,
    { G6, A6, B6, C7 },
    { Quarter, Quarter, Quarter, Half },
    { Eighth, Eighth, Eighth, Whole * 4 }
  };
}

// Register the tune, then select it by index
tune* tunes[] = { &Notes::drier, &Notes::samsung, &Notes::apple, &Notes::zerb };
uint8_t playtune = 1;
```

Set `rotate_tunes` to pick one at random per alarm. Either way the device switches tune after
`max_replays` unsuccessful loops, on the assumption that a melody you slept through will not work
the next time either. When the vibration motor is enabled it pulses along with the notes.

## Network protocol

The device sends on the multicast group `239.255.0.1:4000` and listens for commands on
`239.255.0.1:4001`. Any host on the LAN can join, which is how the logger attaches without
knowing the device's address. Standard home networks handle this; phone hotspots often do not.

Packets carry no header — they are told apart by length:

| Length | Meaning |
| --- | --- |
| 1 byte | Event code |
| 3 bytes | Firmware version or output-settings reply |
| 4 bytes | Sampling parameters, repeated every 256 spectrum frames so late joiners can sync |
| 11 bytes | Live SVM score, classification and active threshold |
| *n* × 9 bytes | Batch of classifications (timestamp, class, score) |
| anything else | Raw FFT spectrum, one little-endian float per bin |

Event codes are defined once in `runtime_variables.hpp` and mirrored in `main_logger.pde`; the two
lists must stay in sync. Codes are part of the wire format and must never be renumbered.

UDP is lossy, which is acceptable here — a missed spectrum frame does not matter. The one command
that cannot be lost, the alarm trigger, is acknowledged explicitly.

If the credentials arrive over BLE rather than from `WifiSettings.h`, the device switches to TCP on
port 9334 instead and reports its address back over BLE. That path exists for the companion phone
app, which is not part of this repository. BLE is shut down once the network is up, because it
shares a radio with WiFi.

## Known limitations

- **Not validated.** The detector has not been checked against polysomnography or any other
  reference. It reports what its classifier believes, and that belief has only ever been compared
  against the wearer's own labelling.
- **Trained on one person.** The weights in `Settings.h` are a starting point, not a general model.
- **The threshold drifts with electrode placement.** A slightly different position between nights
  changes the score scale. Recalibrating is quicker than retraining.
- **UDP multicast needs a cooperative network.** Phone hotspots frequently block it.
- **The classifier sees frequency content only.** It has no notion of how long something has been
  going on; all temporal reasoning happens in the state machine afterwards.
- **A single window is 64 ms of signal**, so the shortest event the device can react to is bounded
  by the majority-vote window rather than by the FFT.

## Attribution and licence

Built on the open-source [bruxism-detector](https://github.com/LollosoSi/bruxism-detector) by
LollosoSi, which contributed the original firmware architecture, the UDP protocol and the
Processing tooling. This fork adds the vibration feedback path, runtime output control, and the
cleanup and documentation done for the KIT coursework.

The companion Android app and the graphing utility referenced by the upstream project live in that
repository's `Android` and `Grapher` branches and are not part of this one. The firmware keeps its
side of the phone protocol, so the app still works if you choose to use it.

Licensed under GPL-3.0, see [LICENSE](LICENSE).
