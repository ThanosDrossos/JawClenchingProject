#pragma once

#include "Notes.h"

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
//
// Every parameter meant to be adjusted by hand lives in this file.
// Editing anything under "FFT Settings" invalidates the trained SVM weights.
//
// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

// ANDROID

// How long the device waits for the phone to acknowledge an alarm before it
// assumes the app is gone and takes over with its own buzzer.
static constexpr long android_alarm_timeout = 10000;

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

// GPIO

static constexpr int analog_pin = A0;  // EMG shield output
static constexpr int BUTTON = 3;       // Push button to GND, uses the internal pull-up
static constexpr int BUZZER = 5;       // Passive buzzer, other lead to GND
static constexpr int MOTOR1 = 9;       // DRV8833 IN1
static constexpr int MOTOR2 = 10;      // DRV8833 IN2

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

// DEBUGGING

// Uncomment if you want to start/stop a tune by pressing the button once
//#define TESTING_TONES

// Uncomment to trace vibration motor activity on the serial console
//#define DEBUG_MOTOR

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

// TUNES

uint8_t playtune = 1;            // Which tune you want to start with? (see tunes[] array)
bool rotate_tunes = false;       // Randomly pick a tune (will rotate anyway after max_replays loops, the tune failed at waking you up!)
const uint8_t max_replays = 10;  // How many loops of the same tune before rotating

struct tune {
  int tone_num = 1;            // How many notes in the array?
  unsigned int tones[30];      // Frequencies in Hz
  unsigned int durations[30];  // Duration of each note in milliseconds
  unsigned int waits[30];      // Delay between notes in milliseconds
};

namespace Notes {

// NOTICE: All tunes are unofficial and intended to be used as examples. Written by ear
tune drier{
  4,
  { G6, A6, B6, C7 },
  { Quarter, Quarter, Quarter, Half },
  { Eighth, Eighth, Eighth, Whole*4 }
};

tune samsung{
  5,
  { C5, G5, C6, B5, G5 },
  { Quarter, Quarter, Quarter, Quarter, Quarter },
  { DottedQuarter, Eighth, Eighth, DottedQuarter, Half }
};

tune apple{
  13,
  { 1568, 1568, 1865, 1047, 1047, 1865, 1568, 1047, 1397, 1047, 1865, 1047, 1568 },  // Frequencies in Hz
  { 300, 300, 300, 300, 300, 300, 300, 300, 300, 300, 300, 300, 300 },               // Duration of each note in milliseconds
  { 400, 200, 200, 200, 300, 200, 100, 100, 200, 200, 200, 200, 2000 }               // Delay between notes in milliseconds
};

tune zerb{
  20,
  { F6, Gs6, F6, Gs6, F6, As6, Cs7, As6, Cs7, As6, F6, Gs6, F6, Gs6, F6, F6, Gs6, As6, C7, F6 }, // F6, G#6, F6, G#6, F6, A#6, C#7, A#6, C#7, A#6
  { Quarter, Quarter, Quarter, Quarter, Quarter, Quarter, Quarter, Quarter, Quarter, Quarter, Quarter, Quarter, Quarter, Quarter, Quarter, Quarter, Quarter, Quarter, Quarter, Quarter },
  { Quarter, Quarter, Quarter, Quarter, Half, Quarter, Quarter, Quarter, Quarter, Half, Quarter, Quarter, Quarter, Quarter, Half, Quarter, Quarter, Quarter, Quarter, Whole }
};

// End of Notes namespace
}

tune* tunes[] = { &Notes::drier, &Notes::samsung, &Notes::apple, &Notes::zerb };

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

// Beeps and alarms

const unsigned long filteringDelay = 1000;  // Ignore an event for its first 1000 ms (false positives)
const unsigned long firstBeepDelay = 500;   // 500 ms from event start to the first beep
const unsigned long beepInterval = 2000;    // 2000 ms between warning beeps
const int maxBeepCount = 4;                 // Beeps before the alarm takes over
const unsigned long eventTimeout = 8000;    // 8000 ms of silence closes an event
const unsigned long gracePeriod = 5000;     // 5000 ms after a button press, detection is paused

const unsigned long initialFilteringWindow = 100;  // Majority-vote window (ms)
const uint8_t filteringSamples = 6;                // Classifications collected per window

int warning_beep_duration = 100;  // Length of the warning tone (ms)
int warning_beep_wait = 50;       // Pause after the tone when no motor is fitted (ms)

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

// FFT Settings
// Changing either value means the model has to be retrained: the weights below
// have one entry per output bin, and the bin width decides what they mean.

const uint16_t samples = 64;              // Must be a power of 2
const uint16_t samplingFrequency = 1000;  // Hz. Nyquist puts the useful EMG band well inside range

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~

// SVM Settings
// Produced by data_classification_training.py — paste its output here verbatim.
// The threshold is not const: the host can retune it at runtime while streaming.

int classification_threshold = 402;

static const float weights[] = { 0.00000000, 0.00000000, 0.00000000, 0.00000000, 0.00000000, 0.00000000, 0.00000000, 0.00000000, 0.00000000, 0.39874461, 0.39594460, 0.54767830, 0.93142161, -0.04968936, 1.48747833, 0.56952374, -0.69587896, 0.56769400, 1.49291514, -0.03612283, 0.93041034, 0.52303653, 0.35244925, 0.36952407, 0.51868921, 1.04468242, 0.79416547, -0.28252036, 0.11701374, -0.00574407, -0.72486770, 0.13666355 };
static const float bias = 3.51807274;

static const unsigned int elements_size = 150;  // How many classifications should be collected before batch sending to logger. NOTE: More than 1400 bytes will segment the packet and reception will fail., default 150

static const int weight_length = (sizeof(weights) / sizeof(float));
static_assert(samples / 2 == weight_length, "Error: Weights are not as many as samples/2");

// ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~
