# LufsMaxx fit report

LufsMaxx's tuning constants were fitted to 8 renders of the test signal through the reference
limiter. This report compares the struct defaults with the fitted tuning.

Scores come from `measure/fit/harness.py` (the same as `compare.py`). A score of 0 means identical
measurements. Null depth is the level of LufsMaxx minus reference, relative to the reference.
All numbers are for the full kit, uncropped, 48 kHz.

## Result

| Render | Default | Fitted |
|---|---:|---:|
| base | 0.878 | 0.583 |
| char5 | 0.937 | 0.560 |
| char10 | 1.128 | 0.957 |
| truepeak | 0.866 | 0.581 |
| softclip | 0.442 | 0.074 |
| transient | 2.563 | 1.340 |
| stereo | 0.921 | 0.645 |
| upward | 2.201 | 1.487 |
| **all 8 (RMS)** | **1.420** | **0.890** |

Every render is better than with the defaults.

## Files

- `measure/fit/fitted-tuning.json`: the complete fitted tuning, as `--print-tuning` prints it.
  50 of 116 values differ from the struct defaults.
- `measure/fit/fitted-1-crossover.json` to `fitted-8-joint.json`: the layers, with notes.
  Layer 7 (Style caps) is a rule, not a measurement. Layer 8 is the joint check after the merge.
- `measure/fit/struct-defaults.json`: the struct defaults, saved before the bake.
- `measure/fit/bake.py`: merges the layers into `fitted-tuning.json` and writes
  `dsp/src/FittedTuning.cpp`. `bake.py check` compares the renderer's `--print-tuning` with the JSON.

To redo the numbers:

```
python3 measure/fit/harness.py eval --tuning measure/fit/struct-defaults.json   # default
python3 measure/fit/harness.py eval                                             # fitted (now built in)
python3 measure/fit/harness.py holdout --tuning measure/fit/struct-defaults.json
python3 measure/fit/harness.py holdout
```

## Joint check after the merge

The merged layers reproduced each feature fit's own score, except char10. It went from 0.958
(after the lift fit) to 1.051 once the punch layer was added. The punch look-ahead adds latency in
front of the speed selector, even with Punch off. That moves the selector's analysis grid against the
signal. In char10 one quantised reading flipped: chord_step `settle_up_ms` 0 to 15 ms (reference 0).

A scan of `multiband.punch.lookaheadSec` over all 8 renders found a good range from 7.2 to 7.4 ms
(overall 0.8897 to 0.8899). At 7.1 ms char5 flips instead; at 7.5 ms char10 flips. The fit uses
7.3 ms, the middle. The transient render changes by 0.0006. The pre-rise is 14.6 ms against the
measured 15 ms.

## Bake

- `dsp/src/FittedTuning.cpp` holds the values; `fittedTuning()` is declared in `Tuning.h`.
- `lufsmaxx::Limiter` starts from `fittedTuning()`. `setTuning()` still replaces it.
  Module tests keep using `Tuning{}`. `test_engine` now tests the fitted engine and checks both.
- The renderer starts from `fittedTuning()` too, so `--print-tuning` prints `fitted-tuning.json`
  exactly.
- A render with no `--tuning` equals a render with `--tuning measure/fit/fitted-tuning.json` bit for
  bit (whole kit, base settings and an everything-on setting).
- ctest (Release): 17 of 17 pass. The fit harness tests: 5 of 5 pass.
- Latency grows from 3029 to 4021 samples at 48 kHz (63.1 to 83.8 ms). At 44.1 / 96 / 192 kHz it is
  3865 / 8008 / 15957 samples. The causes are the lift look-ahead (5 to 10.1 ms) and the punch
  look-ahead (2 to 7.3 ms). Both delay the signal even when their stage is off.

## Hold-out (music, never fitted against)

| | Default | Fitted | Reference |
|---|---:|---:|---:|
| Null, both channels (dB) | -3.33 | -3.44 | |
| Null L / R (dB) | -3.43 / -3.23 | -3.54 / -3.35 | |
| 1 s windows, median (dB) | -2.07 | -2.18 | |
| 1 s windows, 90th percentile (dB) | -0.48 | -0.65 | |
| 1 s windows, worst (dB) | +0.55 | +0.27 | |
| Integrated loudness (LUFS) | -2.90 | -3.56 | -2.97 |
| True peak (dBTP) | +4.38 | +2.05 | +3.95 |

The null is only a little deeper. LufsMaxx is now 0.59 LU quieter than the reference; with the
defaults it was 0.07 LU louder. The fitted soft clip has less drive, the speed floor (see below)
makes the limiter slower at Character 1, and our Punch adds less level than the reference's.
The kit shows the same: on the mix segment, base is 0.29 LU quieter and transient 0.49 LU quieter
than the reference. The true peak is 1.9 dB lower than the reference's.

## Per render

Segments with a score of at least 0.05 in either tuning. Null depths in dB.

### base: 0.878 -> 0.583

| Segment | Score default | Score fitted | Null default (dB) | Null fitted (dB) |
|---|---:|---:|---:|---:|
| steps_1k | 2.713 | 0.041 | -33.1 | -43.5 |
| bursts_1k | 1.400 | 1.159 | -24.4 | -22.2 |
| bursts_80 | 0.556 | 0.736 | -27.3 | -28.0 |
| dense_bursts | 1.049 | 1.012 | -21.5 | -22.3 |
| xover_low | 0.633 | 0.256 | -35.5 | -37.7 |
| xover_mid | 1.455 | 0.403 | -37.1 | -36.8 |
| xover_high | 1.126 | 0.143 | -29.6 | -40.6 |
| noise_step | 0.176 | 1.404 | -29.6 | -12.1 |
| chord_step | 0.715 | 1.013 | -24.9 | -22.5 |
| lowburst_highbed | 0.270 | 0.272 | -25.2 | -25.5 |
| stereo_link | 0.386 | 0.262 | -26.6 | -29.8 |
| tone_5k_hot | 0.068 | 0.051 | -39.1 | -41.5 |
| mix | 0.338 | 0.708 | -26.3 | -19.6 |

### char5: 0.937 -> 0.560

| Segment | Score default | Score fitted | Null default (dB) | Null fitted (dB) |
|---|---:|---:|---:|---:|
| steps_1k | 2.201 | 0.027 | -44.4 | -47.1 |
| bursts_1k | 1.599 | 0.870 | -27.6 | -27.0 |
| bursts_80 | 0.586 | 0.559 | -24.5 | -25.3 |
| dense_bursts | 1.140 | 1.227 | -23.0 | -21.9 |
| xover_low | 0.680 | 0.252 | -38.1 | -41.2 |
| xover_mid | 1.714 | 0.690 | -37.9 | -37.4 |
| xover_high | 1.107 | 0.139 | -32.4 | -43.4 |
| noise_step | 1.201 | 1.211 | -13.2 | -13.6 |
| chord_step | 0.763 | 0.973 | -21.9 | -19.1 |
| lowburst_highbed | 0.160 | 0.153 | -29.8 | -32.3 |
| stereo_link | 0.332 | 0.277 | -31.8 | -32.0 |
| mix | 1.312 | 0.790 | -14.2 | -18.4 |

### char10: 1.128 -> 0.957

| Segment | Score default | Score fitted | Null default (dB) | Null fitted (dB) |
|---|---:|---:|---:|---:|
| steps_1k | 1.681 | 0.056 | -39.4 | -40.8 |
| bursts_1k | 1.862 | 2.110 | -28.1 | -27.8 |
| bursts_80 | 0.857 | 0.706 | -23.4 | -24.3 |
| dense_bursts | 1.861 | 1.839 | -19.7 | -18.0 |
| xover_low | 0.739 | 0.231 | -39.3 | -41.6 |
| xover_mid | 1.679 | 0.361 | -37.4 | -42.2 |
| xover_high | 1.092 | 0.140 | -35.9 | -43.5 |
| noise_step | 2.737 | 2.548 | -10.1 | -12.3 |
| chord_step | 1.542 | 1.595 | -22.6 | -21.8 |
| lowburst_highbed | 0.164 | 0.145 | -29.6 | -33.7 |
| stereo_link | 0.421 | 0.453 | -30.4 | -32.5 |
| mix | 0.578 | 0.708 | -21.1 | -19.9 |

### truepeak: 0.866 -> 0.581

| Segment | Score default | Score fitted | Null default (dB) | Null fitted (dB) |
|---|---:|---:|---:|---:|
| steps_1k | 2.643 | 0.054 | -34.7 | -42.1 |
| bursts_1k | 1.438 | 1.160 | -24.4 | -22.4 |
| bursts_80 | 0.554 | 0.736 | -27.3 | -28.0 |
| dense_bursts | 1.033 | 1.009 | -22.3 | -22.4 |
| xover_low | 0.611 | 0.255 | -35.5 | -37.6 |
| xover_mid | 1.423 | 0.350 | -37.3 | -37.6 |
| xover_high | 1.112 | 0.183 | -33.7 | -39.5 |
| noise_step | 0.295 | 1.384 | -25.4 | -11.8 |
| chord_step | 0.714 | 1.012 | -24.9 | -22.5 |
| lowburst_highbed | 0.269 | 0.272 | -25.2 | -25.5 |
| stereo_link | 0.385 | 0.262 | -26.6 | -29.8 |
| isp_fs4 | 0.057 | 0.060 | -40.7 | -40.2 |
| tone_5k_hot | 0.143 | 0.131 | -34.6 | -35.5 |
| mix | 0.282 | 0.714 | -27.0 | -20.3 |

### softclip: 0.442 -> 0.074

| Segment | Score default | Score fitted | Null default (dB) | Null fitted (dB) |
|---|---:|---:|---:|---:|
| sync_start | 0.385 | 0.000 | -25.9 | -111.6 |
| sweep_low | 0.396 | 0.000 | -25.8 | -110.6 |
| steps_1k | 1.124 | 0.043 | -33.3 | -43.8 |
| ramp_100 | 0.491 | 0.000 | -30.5 | -119.6 |
| bursts_1k | 0.288 | 0.038 | -32.3 | -43.7 |
| bursts_80 | 0.277 | 0.000 | -33.3 | -123.9 |
| dense_bursts | 0.347 | 0.045 | -29.0 | -43.1 |
| xover_low | 0.061 | 0.000 | -40.1 | -125.9 |
| xover_mid | 0.074 | 0.059 | -40.1 | -48.0 |
| xover_high | 0.250 | 0.137 | -35.6 | -39.6 |
| noise_step | 0.302 | 0.227 | -28.3 | -27.8 |
| chord_step | 0.200 | 0.003 | -30.9 | -64.7 |
| lowburst_highbed | 0.325 | 0.001 | -35.3 | -84.6 |
| stereo_link | 0.260 | 0.000 | -39.5 | -125.9 |
| tone_5k_hot | 0.103 | 0.053 | -36.6 | -42.4 |
| lowlevel_steps | 1.016 | 0.000 | -27.7 | -119.1 |
| lowlevel_bursts | 0.381 | 0.000 | -25.9 | -139.5 |
| mix | 0.258 | 0.163 | -28.9 | -33.2 |
| sync_end | 0.429 | 0.001 | -24.5 | -84.3 |

### transient: 2.563 -> 1.340

| Segment | Score default | Score fitted | Null default (dB) | Null fitted (dB) |
|---|---:|---:|---:|---:|
| sync_start | 5.071 | 2.076 | 0.0 | -9.8 |
| sweep_low | 0.827 | 0.240 | -16.7 | -29.5 |
| steps_1k | 2.929 | 0.212 | -27.4 | -40.0 |
| ramp_100 | 0.439 | 0.095 | -34.3 | -42.1 |
| bursts_1k | 2.003 | 1.436 | -19.2 | -18.8 |
| bursts_80 | 2.085 | 1.181 | -19.9 | -23.9 |
| dense_bursts | 2.867 | 0.900 | -15.0 | -17.5 |
| xover_low | 2.234 | 2.471 | -32.0 | -32.1 |
| xover_mid | 0.855 | 0.717 | -35.9 | -36.0 |
| xover_high | 1.188 | 0.201 | -29.4 | -39.0 |
| noise_step | 3.744 | 2.398 | -12.1 | -8.4 |
| chord_step | 2.147 | 2.159 | -22.2 | -22.0 |
| lowburst_highbed | 3.276 | 1.099 | -14.0 | -17.8 |
| stereo_link | 2.674 | 1.222 | -22.5 | -24.4 |
| isp_fs4 | 0.373 | 0.258 | -28.7 | -34.6 |
| tone_5k_hot | 0.133 | 0.079 | -33.2 | -37.7 |
| lowlevel_steps | 1.670 | 0.430 | -29.5 | -46.1 |
| lowlevel_bursts | 2.494 | 1.417 | -11.1 | -23.0 |
| mix | 1.050 | 0.851 | -16.6 | -18.2 |
| sync_end | 5.071 | 2.113 | 0.0 | -9.5 |

### stereo: 0.921 -> 0.645

| Segment | Score default | Score fitted | Null default (dB) | Null fitted (dB) |
|---|---:|---:|---:|---:|
| steps_1k | 2.713 | 0.041 | -33.1 | -43.5 |
| bursts_1k | 1.400 | 1.159 | -24.4 | -22.2 |
| bursts_80 | 0.556 | 0.736 | -27.3 | -28.0 |
| dense_bursts | 1.049 | 1.012 | -21.5 | -22.3 |
| xover_low | 0.633 | 0.256 | -35.5 | -37.7 |
| xover_mid | 1.455 | 0.403 | -37.1 | -36.8 |
| xover_high | 1.126 | 0.143 | -29.6 | -40.6 |
| noise_step | 0.176 | 1.403 | -29.6 | -12.1 |
| chord_step | 0.715 | 1.014 | -24.9 | -22.5 |
| lowburst_highbed | 0.270 | 0.272 | -25.2 | -25.5 |
| stereo_link | 1.331 | 1.259 | -10.6 | -11.1 |
| tone_5k_hot | 0.068 | 0.051 | -39.1 | -41.5 |
| mix | 0.210 | 0.712 | -29.2 | -20.1 |

### upward: 2.201 -> 1.487

| Segment | Score default | Score fitted | Null default (dB) | Null fitted (dB) |
|---|---:|---:|---:|---:|
| steps_1k | 2.964 | 0.810 | -20.2 | -41.5 |
| ramp_100 | 1.807 | 0.191 | -15.7 | -37.5 |
| bursts_1k | 2.461 | 1.886 | -19.4 | -20.1 |
| bursts_80 | 1.935 | 1.023 | -19.8 | -21.5 |
| dense_bursts | 2.749 | 1.885 | -14.5 | -17.2 |
| xover_low | 1.664 | 1.353 | -32.3 | -34.6 |
| xover_mid | 1.312 | 0.469 | -34.7 | -34.6 |
| xover_high | 1.122 | 0.148 | -29.4 | -39.4 |
| noise_step | 2.878 | 1.444 | -11.7 | -12.3 |
| chord_step | 3.179 | 3.242 | -18.8 | -17.2 |
| lowburst_highbed | 3.708 | 3.168 | -11.9 | -15.5 |
| stereo_link | 3.583 | 2.280 | -20.2 | -24.7 |
| isp_fs4 | 0.417 | 0.116 | -25.5 | -34.4 |
| tone_5k_hot | 0.100 | 0.086 | -35.7 | -37.1 |
| lowlevel_steps | 2.550 | 0.788 | -13.5 | -38.7 |
| lowlevel_bursts | 2.564 | 1.597 | -12.2 | -41.5 |
| mix | 1.553 | 1.497 | -13.6 | -14.6 |
| sync_end | 1.039 | 0.129 | -16.4 | -35.0 |

## What matches well

- **Band split.** The split points match within 4 %: 186 / 1570 / 7484 Hz against 185 / 1627 /
  7186 Hz. In base, char5, char10, truepeak and stereo the xover segment scores fall from
  0.61-1.71 to 0.14-0.69.
- **Steady tones.** A steady 1 kHz sine stays clean at every level and Character: THD -140 dB
  against the reference's -138 dB. steps_1k falls from 1.68-2.71 to 0.03-0.06 in the same renders.
- **Soft clip.** The static curve matches to -119 dB and the oversampling filters to -86 dB.
  The softclip render drops from 0.44 to 0.07. 11 of its 20 segments null below -80 dB.
- **Lift static curve.** The step gains match within 0.06 dB (9.42 against 9.36 dB at -13 dB).
  lowlevel_steps nulls at -39 dB (was -14 dB).
- **True-peak ceiling on a 12 kHz tone.** isp_fs4 true peak -0.055 against -0.055 dB.

## What does not match, and why

1. **Programme dependence at Character 1.** The reference is clean on steady tones and still fast
   on noise. LufsMaxx needs a speed floor of 1 to keep tones clean. That floor also slows it on
   noise and music. Noise gain is -2.37 dB against -0.85 dB, and the mix is 0.3 LU quieter.
   noise_step in base went from 0.18 to 1.40 and mix from 0.34 to 0.71. This is the main trade-off
   of the fit. Fixing it needs an engine change: a floor that only applies to tonal material.
2. **Burst release.** The reference releases isolated bursts within 1 ms but dense trains slowly
   (0.1 dB recovery at 11.7 / 13.5 / 19.4 ms at Character 1 / 5 / 10). LufsMaxx releases both fast.
   bursts_1k and dense_bursts score between 0.87 and 2.11 in the limiter renders.
3. **Punch.** The reference's punch only acts where the limiter reduces gain. Ours triggers on any
   onset, so the sync impulse gets about +2 dB (score 2.07). The lift after 20 to 400 ms bursts is
   missing, and loud noise comes out 2.4 dB quieter instead of 1.3 dB louder.
4. **Lift release.** The reference has a two-stage release: it recovers 1 dB in 22 ms after a short
   burst. Ours has one release state and takes 185 ms. upward chord_step stays at 3.2.
5. **Stereo independence.** At 100 % the reference's left 60 Hz burst gain is -8.07 dB; ours stays
   at -9.52 dB. No tunable changes this. The link timing (`multiband.link.*`) cannot be fitted,
   because every render sets the transient and sustain independence to the same value.
6. **True peak on other tones.** The reference leaves each frequency at its own distance below the
   ceiling (1 kHz -0.017, 5 kHz -0.181 dB). One margin cannot do both.
7. **Discrete readings.** Settling and hold times are quantised. A change of 0.1 ms in a look-ahead
   can flip one of them and move a render's score by 0.1 to 0.4. The fitted point sits in the middle
   of a good range where one was found. bursts_80 in base (0.56 to 0.74) is such a flip: a hold
   reading goes missing. Its null got slightly deeper.

## Settings with no reference render

None of these were measured. They follow rules, so that each control keeps its meaning.

- **Style Open, Tight, Hard** (all renders are Balanced). The fit changed the Balanced cap from
  0.6 + 0.04 per Character unit to 0.45 + 0.02 per unit. Tight and Hard get the same factors
  (x0.75 and x0.5): Tight 0.2625 + 0.02 c, Hard 0.1125 + 0.01 c. Open stays uncapped. With the old
  values Tight would allow slower smoothing than Balanced above Character 5. Now the order
  Open > Balanced > Tight > Hard holds at every Character. The shared cap slope is 0.3.
- **Soft clip shapes Mid and High** (only Low was rendered). Same knee polynomial as Low. Drive goes
  up in equal steps of the Low drive: 1.19^2 (+3.0 dB) and 1.19^3 (+4.5 dB). Each knee start is set
  so the shape reaches the ceiling at the same input as Low, -0.20 dBFS. The old defaults followed
  the same rule.
- **Character between the rendered values** (1, 5 and 10). Character enters through two straight
  lines: the noise-to-mask tolerance (6 - 2 c dB, not changed by the fit) and the Style cap above.
  Values in between follow these lines; nothing was fitted per value. 0 to 1 is extrapolated.
- **Other amounts.** Lift was rendered at 10 dB only; other amounts scale the fitted curve. Punch was
  rendered at 100 % only, soft clip mix at 100 % only, stereo independence at 0 and 100 % only
  (the hold-out adds Punch 40 %, mix 47 % and transient independence 35 %, unfitted).
- **Other conditions.** Only Gain 0 dB, Output -0.1 dB and 48 kHz were rendered. Times convert to
  samples at every rate, so other rates follow the same constants.
