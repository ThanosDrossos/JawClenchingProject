#pragma once

#include "user/WifiSettings.h"
#include "user/Settings.h"

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
//
// Mutable state shared between the firmware modules.
// Everything that is tuned by the user lives in user/Settings.h instead.
//
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

// NETWORK STATE

// When true the raw FFT spectrum and every classification score are streamed to
// the network and to Serial. Toggled with a long button press; used for
// recording training data and for tuning the classification threshold.
bool stream_FFT = false;

// One classification result. Sent to the host in batches of elements_size.
// Packed so the layout matches the byte-for-byte parser on the host side
// (4 + 1 + 4 = 9 bytes per element, no padding).
#pragma pack(push, 1)
struct data_element {
  unsigned long timestamp;  // 4 bytes, milliseconds since boot
  bool value;               // 1 byte,  classification (clenching / not clenching)
  float fvalue;             // 4 bytes, raw SVM decision score
};
#pragma pack(pop)

unsigned int elements_cursor = 0;
data_element data_elements[elements_size];

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

// EVENT PROTOCOL
//
// Single-byte codes exchanged with the host (Processing logger or Android app).
// Most travel device -> host; the ones marked [in] are commands the host sends
// to the device on the control port. The numbering is part of the wire format,
// so codes must never be renumbered or reused.

const uint8_t CLENCH_START = 0;   // A clenching event passed the filter and started
const uint8_t CLENCH_STOP = 1;    // The clenching event ended
const uint8_t BUTTON_PRESS = 2;   // Button pressed  [also in: remote button press]
const uint8_t ALARM_START = 3;    // Alarm started   [also in: trigger the alarm]
const uint8_t BEEP = 4;           // Warning beep    [also in: play a warning beep]
const uint8_t UDP_ALARM_CONFIRMED = 5;  // Acknowledgement of a remote alarm trigger
const uint8_t DETECTED = 6;       // First positive detection of a new event
const uint8_t CONTINUED = 7;      // Positive detection continuing a recent event
const uint8_t ALARM_STOP = 8;     // Alarm stopped (host-side bookkeeping only)
const uint8_t TRACKING_STOP = 9;  // Triple button press: close the session
const uint8_t USING_ANDROID = 10;              // [in] the phone app has taken over
const uint8_t EVALUATION_RESULT = 11;          // Score + threshold, sent while streaming
const uint8_t SET_EVALUATION_THRESHOLD = 12;   // [in] set classification_threshold
const uint8_t DO_NOT_BEEP_ARDUINO = 13;        // [in] let the phone beep instead
const uint8_t ALARM_ARDUINO_EVEN_WITH_ANDROID = 14;  // [in] alarm on both devices
const uint8_t CHECK_VERSION = 15;              // [in] reply with the firmware version
const uint8_t CONFIRM_ANDROID_ALARM_STOPPED = 16;    // Phone alarm fallback handshake
const uint8_t DO_NOT_ALARM = 17;               // [in] beep forever, never alarm
const uint8_t DO_NOT_BEEP = 18;                // [in] suppress warning beeps
const uint8_t SET_VIBRATION_ENABLED = 19;      // [in] 2 bytes: code + 0/1
const uint8_t SET_BUZZER_ENABLED = 20;         // [in] 2 bytes: code + 0/1
const uint8_t GET_OUTPUT_SETTINGS = 21;        // [in] ask for the current output state
const uint8_t OUTPUT_SETTINGS_RESPONSE = 22;   // Reply: buzzer and vibration state

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

// ANDROID HAND-OFF STATE
// Set once the phone app announces itself, cleared when it stops responding.

bool is_using_android = false;
bool do_not_beep_if_android = false;
bool need_alarm_confirmation = false;
bool alarm_even_with_android = false;

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

// OUTPUT DEVICES
// Both are switched at runtime by the host via SET_VIBRATION_ENABLED /
// SET_BUZZER_ENABLED. The vibration motor starts disabled so that a board
// without the DRV8833 driver attached behaves exactly like the buzzer-only
// build; enable it from the app, or flip the default here.

bool vibration_enabled = false;
bool buzzer_enabled = true;

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

// FFT BUFFERS

// Width of one FFT bin in Hz.
// NOTE: this is a deliberate integer division. With the shipped settings it
// evaluates to 1000 / 64 = 15 rather than 15.625, which is what decides how
// many low bins get cleared as mains/motion noise below. The SVM weights in
// Settings.h were trained against exactly this binning, so widening it to a
// float division silently invalidates the trained model.
const float freq_bin = samplingFrequency / samples;

float vReal[samples];          // Sample buffer, overwritten in place by the FFT
float hammingWindow[samples];  // Precomputed Hamming window coefficients
int network_send_bytes = (samples / 2) * sizeof(float);  // Size of one spectrum packet

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

// ALARM TUNE PLAYBACK

uint8_t num_tunes = sizeof(tunes) / sizeof(tune*);
int tone_sel = tunes[playtune]->tone_num - 1;
uint8_t replays = 0;

// Rewind the current tune. Pass change = true to also pick a different tune,
// which happens after max_replays loops failed to wake the user.
void reset_tune(bool change = false) {
  if (rotate_tunes || change) {
    playtune = millis() % num_tunes;
  }
  tone_sel = tunes[playtune]->tone_num - 1;
  replays = 0;
}

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
