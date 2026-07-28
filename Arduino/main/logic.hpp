#pragma once

#include "user/WifiSettings.h"
#include "user/Settings.h"
#include "runtime_variables.hpp"

#include "wifi.hpp"
#include "debounce.hpp"

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
// VIBRATION MOTOR
//
// Driven through a DRV8833 H-bridge:
//   MOTOR1 = HIGH, MOTOR2 = LOW  -> spin
//   both LOW                     -> coast (off)
// Only one direction is ever used; an ERM pancake motor does not care.
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

bool motor_running = false;
unsigned long motor_stop_time = 0;

void motor_start() {
  if (!vibration_enabled) {
#ifdef DEBUG_MOTOR
    Serial.println("Motor: vibration disabled, skipping");
#endif
    return;
  }

#ifdef DEBUG_MOTOR
  Serial.print("Motor: START on pins ");
  Serial.print(MOTOR1);
  Serial.print("/");
  Serial.println(MOTOR2);
#endif

  digitalWrite(MOTOR1, HIGH);
  digitalWrite(MOTOR2, LOW);
  motor_running = true;
}

void motor_stop() {
  digitalWrite(MOTOR1, LOW);
  digitalWrite(MOTOR2, LOW);
  motor_running = false;
  motor_stop_time = 0;
}

// Starts the motor and schedules it to stop. Requires update_motor() to keep
// being called, so it must not be used while the main loop is blocked.
void vibrate(unsigned int duration_ms) {
  if (!vibration_enabled) return;
  motor_start();
  motor_stop_time = millis() + duration_ms;
}

// Vibrates for exactly duration_ms and returns with the motor already off.
// Safe during setup and inside blocking sequences; use sparingly elsewhere.
void vibrate_blocking(unsigned int duration_ms) {
  if (!vibration_enabled) return;

  motor_start();
  delay(duration_ms);
  motor_stop();
}

// Stops a scheduled vibration once its duration has elapsed.
void update_motor() {
  if (motor_running && motor_stop_time > 0 && millis() >= motor_stop_time) {
    motor_stop();
  }
}


// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
// BUTTON
//
// One physical button, three gestures, distinguished by three debouncers with
// increasing hold times. Each fires as soon as its own interval is reached.
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

const unsigned long updateInterval = 10;  // Debounce sampling interval: 10 ms (100 Hz)
unsigned long lastUpdate = 0;

static void button_longer_press(bool pressed, bool released);
static void button_long_press(bool pressed, bool released);
static void button_short_press(bool pressed, bool released);

static ButtonDebounce button_input_short(50, button_short_press);
static ButtonDebounce button_input_long(800, button_long_press);
static ButtonDebounce button_input_longer(9000, button_longer_press);

unsigned long last_button_press = 0;
uint8_t press_count = 0;
bool beep_incremental = false;  // Rising pitch while holding towards the 9 s gesture


// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
// ASSISTED THRESHOLD CALIBRATION
//
// Started with a 9 s press. The user records a relaxed phase and a clenching
// phase; each is reduced to an exponential moving average of the SVM score.
// The suggested threshold sits 30 % of the way from the clenching average back
// towards the relaxed one, matching what the training script recommends.
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

bool calibration_active = false;     // The whole procedure is running
bool calibration_recording = false;  // Currently averaging incoming scores
bool calibrating_clenching = true;   // false = relaxed phase, true = clenching phase
float ema_relaxed = 0, ema_clenching = 0;
float min_clenching_score = 0;
const float alpha = 0.1f;

static void emacalc(float& EMA, float x) {
  EMA = (alpha * x) + ((1 - alpha) * EMA);
}


// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
// DETECTION STATE MACHINE
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

bool eventInProgress = false;
unsigned long eventStart = 0;
unsigned long lastPositive = 0;
int beepCounter = 0;
unsigned long lastButtonTime = 0;

unsigned long filteringStart = 0;
unsigned long lastSampleTime = 0;
unsigned long samplePeriod = initialFilteringWindow / filteringSamples;
bool filteringSamplesArray[filteringSamples] = { false };
uint8_t sampleIndex = filteringSamples - 1;

bool started_sent = false;  // A CLENCH_START was reported and still needs its CLENCH_STOP

bool alarm_running = 0;
unsigned long alarm_start = 0;
bool confirm_android_alarm_stopped = false;

// Set by the host: beep forever without ever escalating / stay completely silent.
bool do_not_alarm = false;
bool do_not_beep = false;

unsigned long last_tone_ms = 0;

void alarm_stopped_confirmed() {
  confirm_android_alarm_stopped = false;
}

// Buffers one classification, flushing to the host when the batch is full.
void add_to_elements(bool b, float f) {
  data_elements[elements_cursor++] = { millis(), b, f };

  if (elements_cursor == elements_size) {
    send_elements_batch(data_elements);
    elements_cursor = 0;
  }
}

void trigger_alarm() {
  alarm_running = true;
  beepCounter = maxBeepCount;
  eventInProgress = false;
  alarm_start = millis();
  if (is_using_android) {
    need_alarm_confirmation = true;
  }
}

// The conditioning stimulus: loud enough to make the jaw relax, quiet enough
// not to wake the user.
void warning_beep() {
  if (do_not_beep)
    return;

  Serial.println("Beep!");
  send_event(BEEP);

  // The phone plays it instead, at a volume the user picked
  if (do_not_beep_if_android && is_using_android) {
    return;
  }

  if (buzzer_enabled) {
    tone(BUZZER, 2600, warning_beep_duration);
  }

  // Blocking on purpose so the pulse lines up with the beep
  if (vibration_enabled) {
    vibrate_blocking(Vibration::WarningPulse);
  } else if (buzzer_enabled) {
    delay(warning_beep_wait);
  }
}

// Advances the alarm tune one note per call, or waits for the phone to handle
// the alarm and falls back to the buzzer if it stays silent for too long.
inline void loop_alarm() {
  if (alarm_running) {

    if (!is_using_android || alarm_even_with_android) {
      if (millis() - last_tone_ms >= tunes[playtune]->waits[tone_sel]) {
        if (++tone_sel >= tunes[playtune]->tone_num) {
          tone_sel = 0;

          // The tune failed to wake the user max_replays times: try another one
          if ((++replays) % max_replays == 0) {
            replays = 0;
            reset_tune(true);
          }
        }

        if (buzzer_enabled) {
          tone(BUZZER, tunes[playtune]->tones[tone_sel], tunes[playtune]->durations[tone_sel]);
        }

        // Non-blocking so the note keeps its own timing
        if (vibration_enabled) {
          vibrate(tunes[playtune]->durations[tone_sel]);
        }

        last_tone_ms = millis();
      }
    } else {
      if (need_alarm_confirmation)
        send_event(ALARM_START);

      if ((millis() > (alarm_start + android_alarm_timeout))) {
        // The phone never acknowledged: take over locally
        is_using_android = false;
        confirm_android_alarm_stopped = true;
      }
    }
  } else if (confirm_android_alarm_stopped) {
    send_event(CONFIRM_ANDROID_ALARM_STOPPED);
  }
}

/** Runs the detection state machine on one classification.
 *
 * Individual classifications are far too noisy to act on, so filteringSamples
 * of them are collected over initialFilteringWindow milliseconds and a clench
 * is only accepted when at least two thirds came back positive. That majority
 * vote costs up to filteringSamples / samplingFrequency of latency.
 *
 * Once an event is running the escalation is: wait filteringDelay to rule out
 * a false positive, beep after firstBeepDelay, keep beeping every beepInterval
 * and fire the alarm after maxBeepCount beeps.
 */
void trigger_system(int classification, float& result, unsigned long currentTime) {
  add_to_elements(classification, result);

  bool filteringResult = false;
  bool filteringComplete = false;

  if (currentTime - lastSampleTime >= samplePeriod) {
    lastSampleTime = currentTime;
    filteringSamplesArray[sampleIndex++] = classification;
    if (sampleIndex == filteringSamples) {
      filteringComplete = true;
      uint8_t count = 0;
      for (uint8_t i = 0; i < filteringSamples; i++)
        if (filteringSamplesArray[i])
          count++;
      filteringResult = count >= (2 * (filteringSamples / 3));
      sampleIndex = 0;
      if (stream_FFT) {
        Serial.print(filteringSamples);
        Serial.print(" in ");
        Serial.print(currentTime - filteringStart);
        Serial.print("ms\tResult: ");
        Serial.println(filteringResult);
      }

      filteringStart = currentTime;
    }
  }

  // Ignore everything during the grace period, between majority votes, and
  // while the alarm already has the user's attention.
  if (currentTime - lastButtonTime < gracePeriod || !filteringComplete || alarm_running) {
    return;
  }

  if (filteringResult) {

    if (!eventInProgress) {
      if (currentTime - lastPositive < eventTimeout) {
        // Back within the timeout: same episode, keep the beep count
        eventInProgress = true;
        Serial.println("Event resumed!");
        send_event(CONTINUED);

      } else {
        eventStart = currentTime;
        eventInProgress = true;
        beepCounter = 0;
        Serial.println("New event started");
        send_event(DETECTED);
      }
    }
    lastPositive = currentTime;

    if (currentTime - eventStart > filteringDelay) {
      if (currentTime - eventStart > firstBeepDelay + beepCounter * beepInterval) {
        // With do_not_alarm the counter is never allowed to reach the alarm,
        // so the device keeps beeping for as long as the clench lasts.
        if (beepCounter < maxBeepCount || do_not_alarm) {
          if (beepCounter == 0) {
            send_event(CLENCH_START);
            started_sent = true;
          }
          warning_beep();  // Silent if do_not_beep is set

          beepCounter++;
        } else if (!alarm_running) {
          Serial.println("Alarm triggered!");

          trigger_alarm();
          send_event(ALARM_START);
        }
      }
    }

  } else {
    // Only close the event once it has stayed negative for eventTimeout
    if (eventInProgress && (currentTime - lastPositive > eventTimeout)) {
      eventInProgress = false;
      if (started_sent) {
        Serial.println("Event ended");
        send_event(CLENCH_STOP);

        started_sent = false;
      }
    }
  }
}


// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
// ENTRY POINTS
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

void setup_logic() {
  pinMode(BUTTON, INPUT_PULLUP);

  pinMode(MOTOR1, OUTPUT);
  pinMode(MOTOR2, OUTPUT);
  motor_stop();  // Make sure the driver starts in a known, idle state

#ifdef DEBUG_MOTOR
  Serial.print("Motor pins initialized: MOTOR1=");
  Serial.print(MOTOR1);
  Serial.print(", MOTOR2=");
  Serial.println(MOTOR2);
  Serial.print("vibration_enabled=");
  Serial.println(vibration_enabled);
#endif
}

inline void loop_logic() {
  update_motor();

  float result = 0;
  if (!calibration_recording) {
    trigger_system(classify(vReal, result), result, millis());
  } else {
    // During calibration the score only feeds the running average
    classify(vReal, result);

    emacalc(calibrating_clenching ? ema_clenching : ema_relaxed, result);

    if (calibrating_clenching) {
      if (result < min_clenching_score || min_clenching_score == 0)
        min_clenching_score = result;
    }
  }

  if (stream_FFT)
    send_to_udp();

  loop_alarm();

  unsigned long now = millis();
  if (now - lastUpdate >= updateInterval) {
    lastUpdate = now;
    bool btread = !digitalRead(BUTTON);  // Active low: INPUT_PULLUP
    button_input_short.update(btread);

    // Setup gestures are only available in the first two minutes, so a sleepy
    // press in the middle of the night cannot start a calibration by accident.
    if (millis() < 120000) {
      button_input_long.update(btread);
      button_input_longer.update(btread);

      // Rising pitch after 3 s of holding, as a progress cue towards the 9 s gesture
      if (beep_incremental && millis() - last_button_press > 3000) {
        tone(BUZZER, map(millis() - last_button_press, 3000, 10000, 1500, 1700), 30);
        delay(100);
      }
    }
  }
}


// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
// BUTTON GESTURES
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

// Short press: dismiss the alarm and reset the event state.
// Three short presses in a row end the tracking session.
// While a calibration is running it steps through that procedure instead.
static void button_short_press(bool pressed, bool released) {
  if (!pressed)
    return;

  if (calibration_active) {
    tone(BUZZER, 1000, 100);

    if (calibration_recording) {
      calibration_recording = false;

      if (calibrating_clenching && (ema_relaxed != 0 && ema_clenching != 0)) {
        // Both phases recorded: report and finish
        tone(BUZZER, Notes::E5, 100);
        delay(200);
        tone(BUZZER, Notes::E5, 100);
        delay(150);
        tone(BUZZER, Notes::B6, 250);
        delay(200);

        Serial.print("Calibration results:\nAverage NON CLENCHING: ");
        Serial.print(ema_relaxed);
        Serial.print("\tAverage CLENCHING: ");
        Serial.print(ema_clenching);
        Serial.print("\tmin: ");
        Serial.println(min_clenching_score);

        float suggested_threshold = ema_clenching - (abs(ema_relaxed - ema_clenching) * 0.3f);
        Serial.print("Suggested threshold: ");
        Serial.println(suggested_threshold);

        ema_relaxed = 0;
        ema_clenching = 0;
        min_clenching_score = 0;
        calibration_active = false;
        return;
      }

      // First phase done, ask for the second one
      tone(BUZZER, Notes::As5, 250);
      delay(100);
      tone(BUZZER, Notes::Gs5, 250);

      calibrating_clenching = !calibrating_clenching;

      if (calibrating_clenching) {
        Serial.print("Clench and press button once: ");
      }

      return;
    }

    // Not recording yet: start the current phase
    Serial.println("RECORDING NOW, PRESS TO STOP");
    tone(BUZZER, Notes::G5, 50);
    delay(150);
    tone(BUZZER, Notes::G5, 50);
    delay(50);
    tone(BUZZER, Notes::C6, 50);

    calibration_recording = true;
    return;
  }

#ifdef TESTING_TONES
  alarm_running = !alarm_running;
#else
  if (buzzer_enabled) {
    tone(BUZZER, 1000, 100);
  }
  if (vibration_enabled) {
    vibrate(Vibration::ButtonFeedback);
  }

  if (alarm_running) {
    alarm_start = millis();
    motor_stop();  // Silence the motor immediately, do not wait for update_motor()
  }
  alarm_running = false;
#endif

  reset_tune();

  eventInProgress = false;
  beepCounter = 0;
  lastButtonTime = millis();
  started_sent = false;
  need_alarm_confirmation = false;

  send_event(BUTTON_PRESS);

  // Ending the session is locked for 15 s after an alarm, so that hitting the
  // button while half asleep cannot stop the night's recording.
  if ((millis() - alarm_start) > 15000) {
    if (millis() - last_button_press > 3000) {
      press_count = 0;
      last_button_press = millis();
    } else if (++press_count == 2) {
      press_count = 0;

      // Third press within the window: close the session
      tone(BUZZER, Notes::Gs6, Notes::DottedEighth);
      delay(Notes::DottedEighth);
      tone(BUZZER, Notes::F6, Notes::DottedEighth);
      delay(Notes::DottedEighth);
      tone(BUZZER, Notes::Cs6, Notes::DottedEighth);
      delay(Notes::DottedEighth);
      tone(BUZZER, Notes::Ds6, Notes::DottedEighth);

      send_event(TRACKING_STOP);
    }
  }
}

// 9 s press: start the assisted threshold calibration, relaxed phase first.
static void button_longer_press(bool pressed, bool released) {
  if (pressed) {
    tone(BUZZER, Notes::Ds6, 250);
    delay(100);
    tone(BUZZER, Notes::Gs6, 250);

    calibration_active = true;
    calibration_recording = false;
    calibrating_clenching = false;
    last_button_press = 0;
    ema_relaxed = 0;
    ema_clenching = 0;
    min_clenching_score = 0;
    Serial.print("Relax and press button once: ");
    beep_incremental = false;
  }
}

// 800 ms press: toggle FFT streaming on release. Holding past this point starts
// the rising progress tone towards the 9 s calibration gesture instead.
static void button_long_press(bool pressed, bool released) {
  if (released && !calibration_active) {
    stream_FFT = !stream_FFT;
    tone(BUZZER, stream_FFT ? 2000 : 2400, 50);
    delay(100);
    tone(BUZZER, !stream_FFT ? 2000 : 2400, 50);
    beep_incremental = false;
  } else if (pressed) {
    beep_incremental = true;
    tone(BUZZER, Notes::Ds6, 150);
    delay(100);
  }
}
