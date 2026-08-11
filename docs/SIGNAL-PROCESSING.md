# Signal processing and the classifier

How a raw EMG voltage becomes a "clenching" decision, and which parts of that chain are load-bearing.

## The model is 32 numbers

The whole classifier is [`classify()`](../Arduino/main/fft.hpp):

```cpp
arm_dot_prod_f32(input, weights, weight_length, &sum);  // 32 multiply-accumulates
sum += bias;
return sum >= classification_threshold ? 1 : 0;
```

A linear SVM. All of the intelligence sits in *what the 32 inputs are* and *how the weights were
chosen* — the inference itself is one dot product, which is what makes it fit inside the sampling
budget on a 48 MHz Cortex-M4.

## Feature extraction

Each classification consumes one **64-sample window at 1 kHz = 64 ms of signal**.

Raw EMG amplitude is a poor feature: it depends on electrode adhesion, skin moisture and how much
conductive gel was used, all of which vary night to night. The *frequency content* is far more
stable — active motor units fire in a characteristic band (roughly 80–230 Hz for the temporalis,
which is the band `main_logger` highlights in red).

The pipeline per window:

1. **Hamming window.** The 64 samples contain a non-integer number of signal periods; cutting them
   off abruptly smears energy across every bin. The taper suppresses that leakage.
2. **Real FFT** via CMSIS-DSP, in place, using the Cortex-M4 DSP instructions → 32 magnitude bins,
   **15.625 Hz apart**.
3. **Zero bins 0–4** (0–62.5 Hz). This removes DC drift, electrode-movement artifacts and — 
   relevant in Germany — the 50 Hz mains line, which would otherwise dominate the spectrum.

Those 32 magnitudes are the feature vector.

### Two details worth knowing

**`freq_bin` truncates.** `const float freq_bin = samplingFrequency / samples` is an *integer*
division: 1000 / 64 evaluates to 15, not 15.625, before being stored in a float. That value decides
the cutoff loop, so bins 0–4 get cleared rather than 0–3. The shipped weights were trained against
exactly this behaviour, so "correcting" it changes the feature vector and silently invalidates the
model. It is deliberate and commented as such.

**DC and Nyquist share bin 0.** CMSIS packs the DC term in slot 0 and Nyquist in slot 1, then
interleaved real/imaginary pairs. `arm_cmplx_mag_f32` over 32 complex pairs therefore computes
`sqrt(DC² + Nyquist²)` into bin 0. Harmless here, because bin 0 is zeroed as noise anyway — but it
would matter if the cutoff were ever removed.

## Training

[`data_classification_training.py`](../data_classification_training.py) takes two recordings — one
clenching, one deliberately noisy relaxed data including movement, swallowing and coughing — 
standardises each bin to zero mean and unit variance, and fits `SVC(kernel='linear')`.

Linear is not a modelling preference. Any other kernel requires the support vectors on the board at
inference time, which does not fit the available flash. The script still reports cross-validated
accuracy for `poly`, `rbf` and `sigmoid` as a diagnostic: if a non-linear kernel scores far better,
the recordings are usually the problem rather than the model.

Both classes should have a comparable number of rows. A lopsided set biases the model toward
whichever class was recorded longer.

## The train/deploy space mismatch

This is the most important non-obvious property of the system.

The weights are fit on **standardised** features, but the device applies them to **raw** magnitudes.
Those are not the same classifier. Expanding the algebra:

```
f(z) = Σ wⱼ·zⱼ + b                    where zⱼ = (xⱼ − μⱼ) / σⱼ
     = Σ (wⱼ/σⱼ)·xⱼ + (b − Σ wⱼμⱼ/σⱼ)
```

So the correct raw-space weights are `wⱼ/σⱼ`, not `wⱼ`. The firmware deploys `wⱼ` directly.

Measured on synthetic data with a realistic per-bin variance spread (σ ratio 5.65×):

| | |
| --- | --- |
| Cosine between deployed and correct weight vector | **0.88** — same rough direction, different hyperplane |
| Deployed form at threshold **0** (textbook SVM rule) | **50%** — chance |
| Deployed form at its **tuned threshold** | **100%** |

**`classification_threshold` is therefore load-bearing, not a sensitivity knob.** It is what
rescues a weight vector applied in the wrong space, and it is why the shipped value is 402 rather
than 0. Without calibration the pipeline does not work at all.

It survives because standardisation only rescales each axis, so the direction stays approximately
right; recalibrating the threshold along that direction restores separation. It is not the
max-margin solution for raw space, but it separates.

Two consequences:

- The **cross-validation accuracy the script prints is optimistic** — measured in standardised
  space, on the classifier that was trained, not the one that ships.
- The **score statistics and suggested threshold are honest** — deliberately computed on raw scores,
  because that is what the board sees.

### If you ever want the principled version

```python
weights = model.coef_[0] / scaler.scale_
bias    = model.intercept_[0] - (model.coef_[0] * scaler.mean_ / scaler.scale_).sum()
```

After that, threshold 0 is correct and the deployed classifier is genuinely the trained one. This
changes every weight, so it means retraining and recalibrating once. It was left alone deliberately
so the working `Settings.h` stays valid.

## Temporal filtering

A single 64 ms window is far too noisy to act on. `trigger_system()` collects **6 classifications
and requires ≥4 positive**:

```cpp
filteringResult = count >= (2 * (filteringSamples / 3));   // 6/3 = 2, so ≥4 of 6
```

The integer division means "two thirds" is only exact when `filteringSamples` is a multiple of 3 — 
at 7 it would be 4/7 ≈ 57%.

`initialFilteringWindow = 100` ms is nominal and unreachable: one FFT window alone takes 64 ms, so a
full vote is **≈390 ms**. Detection latency to the first warning beep is about **1.4 s** of
sustained clenching, dominated by `filteringDelay`.

`sampleIndex` is initialised to `filteringSamples - 1`, so the very first vote after boot fires on a
single real sample. It can never reach 4, so the first vote is always negative — a harmless warm-up
artifact.

## Runtime threshold tuning

`classification_threshold` is intentionally not `const`. The host can set it live over the network
(`SET_EVALUATION_THRESHOLD`, 3 bytes) while the device streams scores, which makes it possible to
find a working value without reflashing. It resets to the compiled value on reboot.

The device also has an on-board assisted calibration (9 s button hold) that records a relaxed and a
clenching phase, reduces each to an exponential moving average of the score, and suggests a
threshold 30% of the way from the clenching mean back toward the relaxed one — the same rule the
training script uses.

## Limitations

- **Not validated.** No comparison against polysomnography or any clinical reference. The detector
  reports what its classifier believes, checked only against the wearer's own labelling.
- **Per-user by construction.** EMG amplitude varies far too much between people for a shared model.
  The weights in `Settings.h` were trained on one person and are a placeholder.
- **The threshold drifts with electrode placement.** A slightly different position between nights
  changes the score scale. Recalibrating is much quicker than retraining.
- **No temporal features.** The classifier sees one window's frequency content and nothing else;
  all reasoning about duration happens afterwards in the state machine.
