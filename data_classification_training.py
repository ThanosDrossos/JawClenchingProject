"""Train the linear SVM that runs on the device.

Input : clenching.csv and non_clenching.csv, produced by the Processing sketch
        Processing/fft_recorder_for_training. One row per FFT window, one
        column per frequency bin.
Output: the weights, bias and threshold to paste into
        Arduino/main/user/Settings.h, plus svm_weights.txt as a backup.

Run it from the directory holding the two CSV files:

    python data_classification_training.py

KIT - Ubiquitous Computing, WS 2025/26
"""

import numpy as np
import pandas as pd
from sklearn.svm import SVC
from sklearn.preprocessing import StandardScaler
from sklearn.model_selection import cross_val_score

# The device only implements a linear kernel: inference there is a single dot
# product plus a bias (see classify() in fft.hpp). Other kernels would need the
# support vectors on the board, which does not fit the available flash.
KERNEL = "linear"

# The threshold is placed between the two class means, biased towards the
# clenching side so that a light clench still triggers while noise does not.
# Same factor the on-device assisted calibration uses.
THRESHOLD_BIAS = 0.3

clenching = pd.read_csv("clenching.csv", header=None).values
non_clenching = pd.read_csv("non_clenching.csv", header=None).values

print(f"Loaded {len(clenching)} clenching and {len(non_clenching)} non-clenching windows, "
      f"{clenching.shape[1]} bins each")
if len(clenching) == 0 or len(non_clenching) == 0:
    raise SystemExit("Both classes need samples. Record again with the Processing sketch.")

X = np.vstack((clenching, non_clenching))
y = np.array([1] * len(clenching) + [0] * len(non_clenching))

# Standardising puts every bin on a comparable scale, which keeps the solver
# well conditioned. Note the asymmetry this creates: the weights come out of
# standardised space, while the device applies them to raw FFT magnitudes.
# That is why the score statistics below are deliberately computed on the raw
# data — they are what the board will actually see, so the threshold derived
# from them is directly usable. Dropping the scaler changes the weights and
# invalidates the threshold currently in Settings.h.
scaler = StandardScaler()
X_scaled = scaler.fit_transform(X)

# Informative only: shows how separable the data is and whether a richer kernel
# would have done noticeably better, which usually points at poor recordings.
print("\nCross-validated accuracy by kernel:")
for k in ["linear", "poly", "rbf", "sigmoid"]:
    scores = cross_val_score(SVC(kernel=k), X_scaled, y, cv=5)
    marker = "  <- used on the device" if k == KERNEL else ""
    print(f"  {k:8s}: {scores.mean():.3f}{marker}")

model = SVC(kernel=KERNEL)
model.fit(X_scaled, y)

weights = model.coef_[0]
bias = model.intercept_[0]

with open("svm_weights.txt", "w") as f:
    f.write(", ".join(f"{w:.8f}" for w in np.append(weights, bias)))


def decision_scores(samples):
    """Reproduce exactly what fft.hpp computes: dot(weights, bins) + bias."""
    return np.dot(samples, weights) + bias


clenching_scores = decision_scores(clenching)
non_clenching_scores = decision_scores(non_clenching)

mean_clenching = np.mean(clenching_scores)
mean_non_clenching = np.mean(non_clenching_scores)

suggested_threshold = mean_clenching - abs(mean_non_clenching - mean_clenching) * THRESHOLD_BIAS

print("\n// Classification score stats:")
print(f"// Clenching     -> min: {np.min(clenching_scores):.6f}, max: {np.max(clenching_scores):.6f}, "
      f"mean: {mean_clenching:.6f}, deviation: {np.std(clenching_scores):.6f}")
print(f"// Non-Clenching -> min: {np.min(non_clenching_scores):.6f}, max: {np.max(non_clenching_scores):.6f}, "
      f"mean: {mean_non_clenching:.6f}, deviation: {np.std(non_clenching_scores):.6f}")

# The two ranges must not overlap. If they do, no single threshold separates
# them and the electrodes or the recording need attention rather than the model.
if np.max(non_clenching_scores) >= np.min(clenching_scores):
    print("\n// WARNING: the two score ranges overlap, so no threshold separates them cleanly.")
    print("// Reposition the electrodes, add conductive gel, move away from chargers, and record again.")

print("\n// Halfway threshold:")
print(f"classification_threshold = {(np.max(non_clenching_scores) + np.min(clenching_scores)) / 2:.0f};")

print("\n// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -")
print("\n\n// Copy this into Arduino/main/user/Settings.h\n")

print("static const float weights[] = {", ", ".join(f"{w:.8f}" for w in weights), "};")
print(f"static const float bias = {bias:.16f};")

print("\n// Suggested threshold:")
print(f"int classification_threshold = {suggested_threshold:.0f};")
print("\n// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -")
print(f"\n// {len(weights)} weights. Settings.h asserts this equals samples / 2.")
