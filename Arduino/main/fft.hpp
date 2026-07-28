#pragma once

#include "user/WifiSettings.h"
#include "user/Settings.h"
#include "runtime_variables.hpp"

// CMSIS-DSP: hardware-accelerated FFT and vector math for the Cortex-M4 in the
// Renesas RA4M1 on the Uno R4 WiFi.
#include <arm_math.h>

arm_rfft_fast_instance_f32 fftInstance;

// Lowest frequency (Hz) kept in the spectrum. Everything below is dominated by
// mains hum, electrode movement and DC drift, so it is zeroed before the SVM.
static constexpr float noise_floor_hz = 60.0f;

// Linear SVM inference: score = w . x + b, then compare against the threshold.
// The dot product runs on the raw FFT magnitudes, exactly like the training
// script scores them, so weights and threshold from Settings.h apply directly.
int classify(float input[], float& sum) {
  sum = 0;
  arm_dot_prod_f32(input, weights, weight_length, &sum);  // SIMD-optimized dot product
  sum += bias;

  if (stream_FFT) {
    Serial.println(sum);
    send_evaluation_result(sum, sum >= classification_threshold ? 1 : 0);
  }

  return sum >= classification_threshold ? 1 : 0;
}

// Reads one window of EMG samples from the analog input.
// Blocking by design: it paces itself to samplingFrequency, so a full window
// takes samples / samplingFrequency seconds (64 / 1000 Hz = 64 ms by default).
void collect_samples() {
  for (uint16_t i = 0; i < samples; i++) {
    vReal[i] = analogRead(analog_pin);
    delayMicroseconds(1000000 / samplingFrequency);
  }
}

inline void setup_fft() {
  arm_rfft_fast_init_f32(&fftInstance, samples);

  for (int i = 0; i < samples; i++) {
    hammingWindow[i] = 0.54f - 0.46f * arm_cos_f32((2.0f * 3.14159265359f * (float32_t)i) / ((float32_t)samples - 1.0f));
  }
}

inline void loop_fft() {
  collect_samples();

  // Window, transform, then convert the complex spectrum to magnitudes.
  // Every step works in place on vReal to keep RAM usage flat.
  arm_mult_f32(vReal, hammingWindow, vReal, samples);
  arm_rfft_fast_f32(&fftInstance, vReal, vReal, 0);
  arm_cmplx_mag_f32(vReal, vReal, samples / 2);

  // Discard the low-frequency bins (see noise_floor_hz).
  for (uint16_t i = 0; i < (samples / 2) && (freq_bin * i) <= noise_floor_hz; i++) {
    vReal[i] = 0;
  }
}
