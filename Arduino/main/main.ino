/*
 * Jaw Clenching Project — Arduino Uno R4 WiFi firmware
 *
 * Reads a surface EMG signal from the temporalis muscle, turns each 64-sample
 * window into a frequency spectrum, and classifies it with a linear SVM.
 * Sustained clenching is answered with warning beeps first and an alarm after,
 * while every event is streamed to the host over the network.
 *
 * Module layout:
 *   user/Settings.h        all tunable parameters, SVM weights and alarm tunes
 *   user/WifiSettings.h    network credentials (gitignored, see .h.example)
 *   runtime_variables.hpp  shared state and the host event protocol
 *   fft.hpp                sampling, FFT and SVM inference
 *   wifi.hpp               BLE provisioning, UDP multicast / TCP host link
 *   logic.hpp              detection state machine, alarm, button, motor
 *
 * KIT — Ubiquitous Computing, WS 2025/26
 */

#include <Arduino.h>

#include "user/WifiSettings.h"
#include "user/Settings.h"

#include "runtime_variables.hpp"
#include "wifi.hpp"
#include "fft.hpp"
#include "logic.hpp"

// delay() replacement for the startup sequence: the main loop is not running
// yet, so a scheduled vibration would never be stopped without this.
static void startup_wait(unsigned long ms) {
  unsigned long until = millis() + ms;
  while (millis() < until) {
    update_motor();
  }
}

void setup() {
  Serial.begin(500000);

  // Motor pins first, so the startup chime can already use them
  setup_logic();

  // Rising chime: the device is powered and the outputs work
  tone(BUZZER, Notes::C6, Notes::DottedEighth / 2);
  vibrate(Notes::DottedEighth / 2);
  startup_wait(Notes::DottedEighth);

  tone(BUZZER, Notes::E6, Notes::DottedEighth / 2);
  startup_wait(Notes::DottedEighth);

  tone(BUZZER, Notes::G6, Notes::DottedEighth / 2);
  vibrate(Notes::DottedEighth / 2);
  startup_wait(Notes::Half);

  setup_fft();
  setup_wifi();  // Blocks until the network is up, or reboots trying

  reset_tune();

  // Final note plus a long pulse: the network is up and the device is armed
  tone(BUZZER, Notes::C7, Notes::DottedEighth / 2);
  vibrate_blocking(150);
}

void loop() {
  loop_fft();     // Collect one window and reduce it to a spectrum
  loop_wifi();    // Handle host commands
  loop_logic();   // Classify, run the state machine, drive the outputs
}
