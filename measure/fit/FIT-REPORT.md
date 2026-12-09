# LufsMaxx fit report

LufsMaxx's tuning constants are fitted to renders of the test signal through the reference
limiter: 8 renders in rounds 1 and 2, 23 in round 3. Round 1 was the first fit. Round 2 refits the
tuning after three engine changes. Round 3 adds 15 renders and three engine mechanisms, and refits.

Scores come from `measure/fit/harness.py` (the same as `compare.py`). A score of 0 means identical
measurements. Null depth is the level of LufsMaxx minus reference, relative to the reference.
All numbers are for the full kit, uncropped, 48 kHz.

## Round 3

### Result

Round 2 is the round 2 baked tuning (`git show 447f402:measure/fit/fitted-tuning.json`), round 3
the new bake. Both run on the round 3 engine (the new mechanisms are off in round 2's tuning).
Mix null is the null depth of the `mix` segment (music-like material) in dB.

| Group | Render | Round 2 | Round 3 | Mix null, round 2 | Mix null, round 3 |
|---|---|---:|---:|---:|---:|
| core | base | 0.497 | 0.440 | -22.0 | -22.9 |
| core | char0 | 0.652 | 0.446 | -22.1 | -23.1 |
| core | char2.5 | 0.485 | 0.454 | -19.8 | -19.7 |
| core | char5 | 0.542 | 0.493 | -18.2 | -18.6 |
| core | char7.5 | 0.552 | 0.522 | -17.9 | -19.7 |
| core | char10 | 0.893 | 0.596 | -20.8 | -21.6 |
| core | gain6 | 0.963 | 0.957 | -12.4 | -11.8 |
| core | truepeak | 0.645 | 0.445 | -22.7 | -23.5 |
| core | tp_char10 | 0.933 | 0.654 | -21.5 | -21.9 |
| softclip | softclip | 0.048 | 0.047 | -35.6 | -36.8 |
| softclip | softclipL50 | 0.593 | 0.593 | -25.9 | -26.8 |
| softclip | softclipM | 0.458 | 0.041 | -25.8 | -37.1 |
| softclip | softclipH | 0.988 | 0.057 | -21.8 | -37.5 |
| lift | upward3 | 0.822 | 0.773 | -22.4 | -23.4 |
| lift | upward6 | 0.983 | 0.687 | -20.9 | -23.3 |
| lift | upward | 1.454 | 1.009 | -15.1 | -22.7 |
| punch | transient50 | 0.920 | 0.503 | -20.6 | -21.2 |
| punch | transient | 0.990 | 0.696 | -19.6 | -20.0 |
| punch | transient200 | 1.433 | 0.987 | -17.0 | -17.5 |
| stereo | stereo | 0.585 | 0.528 | -22.6 | -23.5 |
| stereo | stereoT100 | 0.551 | 0.458 | -22.5 | -23.1 |
| stereo | stereoS100 | 0.682 | 0.567 | -22.0 | -23.3 |
| stereo | stereo50 | 0.628 | 0.568 | -22.4 | -23.3 |
| **core** | | **0.708** | **0.578** | | |
| **softclip** | | **0.620** | **0.299** | | |
| **lift** | | **1.119** | **0.834** | | |
| **punch** | | **1.137** | **0.756** | | |
| **stereo** | | **0.613** | **0.532** | | |
| **all 23 (RMS)** | | **0.813** | **0.601** | | |

- Every render is better or level; softclipL50 moves by less than 0.001 (0.593). The 8 batch-1
  renders alone: 0.806 (round 2) to 0.589.
- The mix nulls deeper in 21 of 23 renders. gain6 (-12.4 to -11.8 dB) and char2.5 (-19.8 to -19.7)
  are slightly shallower; upward gains 7.6 dB, softclipM and softclipH 11 and 16 dB.
- Worse segments inside a better render (each a trade-off its own fitter accepted):
  upward3 chord_step 0.96 to 1.86, upward xover_mid and xover_high 0.2 to 0.7-0.8 and
  noise_step 1.53 to 2.06, char7.5 bursts_1k 0.76 to 1.23.

### Hold-out (music, never fitted against)

| | Round 2 | Round 3 | Reference |
|---|---:|---:|---:|
| Null, both channels (dB) | -3.45 | -3.37 | |
| Null L / R (dB) | -3.55 / -3.35 | -3.47 / -3.27 | |
| 1 s windows, median / 90th percentile / worst (dB) | -2.19 / -0.62 / +0.36 | -2.10 / -0.54 / +0.44 | |
| Integrated loudness (LUFS) | -3.21 | -3.00 | -2.97 |
| True peak (dBTP) | +3.55 | +3.87 | +3.95 |

- Loudness is now 0.03 LU from the reference (round 2: 0.24 LU), true peak 0.08 dB (round 2: 0.40).
- The null is 0.08 dB shallower. Layer by layer (each added to the ones before): core -3.45 to
  -3.45, soft clip, lift and stereo no change, Punch -3.45 to -3.37 dB and -3.18 to -3.00 LUFS. With
  the drive switched off (driveMaxDb 0) the merged tuning gives -3.45 dB and -3.19 LUFS. So the Punch
  drive brings the level to the reference's but does not put it in the same places.
- No joint refinement was done: the hold-out is never fitted against, and no group got worse.

### Joint check and bake

- Merged (layers 1 to 7), every one of the 23 renders equals its own fitter's result to 3
  decimals, and every group equals its layer's score (core 0.578, softclip 0.299, lift 0.834, punch
  0.756, stereo 0.532). No feature layer moves another group: each render switches on one feature,
  and the Punch drive and link timing leave Punch-off and equal-independence renders bit for bit
  unchanged. So no joint refinement was needed. Layer 8 set nothing and is deleted; its round 1 and
  round 2 notes are in the sections below.
- In `fitted-tuning.json`, 80 of 140 values differ from the struct defaults (round 2: 59 of 127).
- After the bake into `dsp/src/FittedTuning.cpp`:
  - `bake.py check` passes.
  - A render with no `--tuning` equals one with `--tuning measure/fit/fitted-tuning.json` bit for
    bit: whole kit at base settings, whole kit with everything on (True Peak, Character 7, Tight,
    Lift 8 dB, soft clip High 80 %, Punch 150 %, independence 60 / 30 %, Gain +3, DC filter), and
    the hold-out music at its settings with random block sizes against blocks of 512.
  - The harness with no tuning file gives the round 3 column exactly (all 23: 0.600759).
  - ctest 17 of 17 (`LUFSMAXX_SKIP_TIMING=1`), fit harness tests 10 of 10.
  - `test_engine`'s Punch drive test compared its 6 dB drive with the shipped tuning, which now has
    a drive of its own (4.3 dB): it now compares with driveMaxDb 0 explicitly (+0.50 dB on hot noise).
- Latency is unchanged: 3483 samples at 48 kHz (72.6 ms); 3371 / 6932 / 13807 at 44.1 / 96 / 192
  kHz. The drive's 20.6 ms look-ahead lies inside the selector's latency, which is the longer path.
- Soft clip High has a knee start of exactly 0. The engine reads 0 as "no linear part", the bake
  writes 0.0, and the plug-in starts from the same `fittedTuning()`; softclipH scores 0.057 with it.

### What changed in the engine (round 3)

Three mechanisms, all off at their struct defaults (`docs/DESIGN.md` has the details):

1. **Sustain lift in the speed selector** (`multiband.selector.sustain*`). The longer limiting
   lasts, the slower the release, more so at a higher Character, on tonal material only.
   Fitted: lift 7, curve 3.25, rise 0.212 s, fall 0.3 s; plus slow release 2.83 to 81.6 ms.
2. **Lift cut and ease** (`lift.cut*`). The lift also cuts around loud material (up to 0.477 of
   the amount, over 2.68 dB above `noneAboveDb`), gives part of the cut back while the level stays
   loud (0.671, 22.4 ms), and comes back in two stages (quick share 0.446 at 65 ms).
3. **Punch drive inside the band stage** (`multiband.punch.drive*`). While one band is limited the
   others come up, and everything stays up for a moment when the limiting stops. Fitted: up to
   4.3 dB at 100 %, hold 0.15 ms, rise 0.28 ms, release 17 ms, look-ahead 20.6 ms. The boost after
   the band stage was refitted with it: 3.5 dB, hold 29.4 ms.

Refitted with no engine change: Character law (tolerance -4.95 - 1.325 c dB), soft clip drives and
a new shared degree-10 knee (Mid +3.67 dB, High +6.02 dB, measured), stereo link detector
(1.2 / 50 / 140 ms, ratio 2.5 to 3.55).

### What still differs, and how audible it probably is

Ranked by how likely a listener is to hear it in a level-matched blind A/B. "Audible" here is a
judgement from the size of the difference; no listening test was run.

1. **Heavier limiting (Gain +6 dB).** On the mix LufsMaxx comes out 0.8 LU louder than the
   reference (-4.47 against -5.29 LUFS) with 1.1 dB less crest (4.93 against 6.07 dB): the
   reference limits harder on average but keeps more peaks. Chord settle 55 ms against 10.
   Likely audible as a denser, flatter sound when the limiter is pushed. Not addressed by any layer.
2. **Release after bursts at low Character** (bursts_1k and dense_bursts 0.8 to 1.3 in every
   limiter render). The reference releases a lone 100 or 400 ms burst within 1 ms and a dense train
   slowly (0.1 dB recovery 11.7 ms); LufsMaxx does the opposite (6.3 ms and 1.8 ms). Possibly audible
   on drum-heavy material as more grit on dense passages and a short dip after isolated hits.
3. **Character 10** (char10 0.596, tp_char10 0.654). Loud noise and chords release faster than in
   the reference (chord release 5 ms against 35 ms; noise settle). Possibly audible as a little
   more movement on sustained tonal material at the top Character settings. The char10 gain rests
   on one quantised reading (see the `_fragile` note in `fitted-2-core.json`).
4. **Lift.** After loud 1 kHz bursts the reference's gain is back within 1 ms and then holds still
   for about 50 ms; LufsMaxx's comes back gradually (3 dB in 28 ms at Lift 3 dB) with no hold. After
   a loud noise step the reference settles at once, LufsMaxx 20 ms late (Lift 10 dB). The reference
   scales the lift in linear gain, LufsMaxx in dB, so the cut under a 60 Hz burst is a little too
   deep at 3 dB (-0.61 against -0.53 dB) and too shallow at 10 dB (-1.81 against -3.19 dB). Likely
   audible at 6 to 10 dB as a different "breathing" on quiet-loud material.
5. **Punch at 100 to 200 %.** The reference lifts other bands under a steady loud bass (2 to 4 dB)
   and the other channel (+3.7 dB) but not a bed in the same channel; one linked drive cannot.
   After long bursts the reference is +7 dB at 1 ms, LufsMaxx +3 dB. Likely audible at 200 % as a
   different tonal balance under sustained bass; small at 50 %.
6. **Stereo independence with sustain independence above 0.** When one channel limits alone, the
   reference hard-clips it (left 60 Hz burst -8.07 dB); LufsMaxx limits it smoothly (-9.62 dB). The
   other channel dips 6.1 dB against the reference's 3.7. Audible only on material where one
   channel is much louder than the other, as a 1.5 dB level difference and less distortion.
7. **Smaller, probably inaudible:** softclipL50 (the band limiter after a half-mix soft clip; chord
   settle 5 ms against 0), the base mix 0.2 LU quieter, soft clip float32 ripple of up to 1.2e-5
   near the ceiling (about -100 dB).
8. **Hold-out music.** Loudness and true peak now match closely, but the null (-3.37 dB) and the
   1 s windows (median -2.10 dB) show the per-sample gain still differs from the reference's. Whether
   that is audible on music is not known from these measurements; it is the main open question for a
   blind A/B.

### Proposed engine changes (from the round 3 fitters, none made)

1. **Tonal tolerance** (core). Two tunables, default 0: tolerance = A + B c + t (A_tonal +
   B_tonal c), with t the tonality the selector already computes for the tonal floor (pink noise
   0.08, mix 0.76, chord and tones 1). One straight tolerance line follows the noise but not the
   tonal and mixed material. The chord would still need more (sustain lift or cap at mid Character).
2. **`lift.linearShare`** (lift), 0 to 1, default 0. At 1: gain = 1 + (10^(amount/20) - 1) x fade x
   share, instead of 10^(amount x fade x share / 20); `staticGainDb` the same. The gain stays above 0
   while cutShare < 0.46. Then refit the lift on all three amounts. Measured: the reference's share
   agrees between 3, 6 and 10 dB to 0.003 when computed this way.
3. **Sustain-only stereo link, and the free channel sets the speed** (stereo), two parts.
   (a) `MultibandStage::applyControls`: analyse linked when sustain independence is below
   `selectorLinkBelow`, whatever the transient independence. (b) SpeedSelector, unlinked analysis:
   a channel with no demand in the frame takes the fastest candidate with no floor and no sustain
   lift. Estimated stereo group 0.532 to 0.441. Open: with both channels limiting, take the min or
   the mean (today) of the channels; the kit cannot tell them apart.
4. **Punch drive per band or per channel** (punch), raised as an open question: a drive lift that
   depends on band level, or a catch limiter that is not linked across channels, so that quiet other
   bands and the other channel come up without the loud channel's own bed. Also: the drive's
   symmetric smoothing halves a step (post-burst +3 dB against +7).
5. **Soft clip** (no change proposed). Open: keep the degree-10 knee (float32 ripple about -100 dB)
   or go back to a lower degree (Mid and High then null at only -95 to -107 dB).

### Files

- `measure/fit/fitted-1-crossover.json` to `fitted-7-styles.json`: the layers, with notes and each
  fitter's before and after scores. `round3-*.json` hold the first fits of the three mechanisms;
  their values are merged into layers 2, 4 and 5 and are no longer read by the bake.
- `measure/fit/fitted-tuning.json` and `dsp/src/FittedTuning.cpp`: the bake. Project version 0.4.0.

## Round 2

### Result

| Render | Defaults | Round 1 (old engine) | Round 1 | Round 2 |
|---|---:|---:|---:|---:|
| base | 0.888 | 0.583 | 0.585 | 0.497 |
| char5 | 0.941 | 0.560 | 0.724 | 0.542 |
| char10 | 1.101 | 0.957 | 0.941 | 0.893 |
| truepeak | 0.900 | 0.581 | 0.582 | 0.645 |
| softclip | 0.442 | 0.074 | 0.074 | 0.048 |
| transient | 1.416 | 1.340 | 1.221 | 0.990 |
| stereo | 0.930 | 0.645 | 0.647 | 0.585 |
| upward | 2.201 | 1.487 | 1.486 | 1.454 |
| **all 8 (RMS)** | **1.204** | **0.890** | **0.881** | **0.806** |

- Defaults is `struct-defaults.json`. Round 1 is the round 1 baked tuning
  (`git show f4e515d:measure/fit/fitted-tuning.json`). Both columns run on the round 2 engine.
  Round 1 (old engine) is the round 1 result below. Moving Punch alone flipped one chord_step
  reading in char5 (0.560 to 0.724).
- 7 of 8 renders are better than round 1. truepeak is worse only through chord_step (1.01 to 2.05).
  That is a quantised settle-time reading that flips. See "What still does not match", item 1.
- Better (round 1 to round 2, same engine):
  - noise_step: base 1.40 to 0.20, truepeak 1.38 to 0.37, transient 3.05 to 1.58, char10 2.54 to 2.29.
  - mix: base 0.71 to 0.56, truepeak 0.71 to 0.52.
  - char5 chord_step 2.25 to 0.95.
  - transient dense_bursts 1.14 to 0.63.
  - xover_mid: base 0.40 to 0.25, char5 0.69 to 0.32.
- Worse:
  - bursts_1k: base and truepeak 1.16 to 1.37, char5 0.87 to 1.11. char10 is better, 1.83 to 1.13.
  - chord_step: char10 1.60 to 2.60.
  - lowburst_highbed: base 0.28 to 0.34.

### Hold-out (music, never fitted against)

| | Defaults | Round 1 | Round 2 | Reference |
|---|---:|---:|---:|---:|
| Null, both channels (dB) | -3.36 | -3.44 | -3.45 | |
| Null L / R (dB) | -3.46 / -3.26 | -3.54 / -3.35 | -3.55 / -3.35 | |
| 1 s windows, median (dB) | -2.12 | -2.18 | -2.19 | |
| 1 s windows, 90th percentile (dB) | -0.51 | -0.65 | -0.62 | |
| 1 s windows, worst (dB) | +0.48 | +0.26 | +0.36 | |
| Integrated loudness (LUFS) | -3.00 | -3.56 | -3.21 | -2.97 |
| True peak (dBTP) | +3.98 | +2.05 | +3.55 | +3.95 |

Both columns run on the round 2 engine. LufsMaxx is now 0.24 LU quieter than the reference
(round 1: 0.59 LU). Its true peak is 0.4 dB under the reference's (round 1: 1.9 dB). The null
depth has hardly moved.

### What changed in the engine

1. **Tonal floor** (SpeedSelector). The speed floor is scaled by how tonal the input is. Tonality
   comes from the spectral flatness between `floorLowHz` and `floorHighHz`.
   - Fitted values: mix 1, band 100 Hz to 16 kHz. With 8 kHz, the 12 kHz tone in isp_fs4 read as
     noise.
   - Effect: noise gets no floor. Steady tones keep floor 1, and steps_1k THD stays at -141 dB
     (reference -138).
   - That made room for a new Character law: tolerance -5 - 1.4 c dB (was 6 - 2 c).
   - Noise gain at Character 1 / 5 / 10 is now -0.99 / -1.44 / -4.82 dB. The reference has
     -0.85 / -1.38 / -4.89, and round 1 had -2.37 / -2.37 / -2.97. This was round 1's main
     trade-off (its item 1 below).
2. **Punch after the band stage, with a level gate.** The order is now
   MultibandStage -> Punch -> CatchLimiter. The boost opens between -6 and 0 dB re the ceiling.
   - Sync impulses and lowlevel_* in the transient render now null below -140 dB. In round 1 the
     impulses got +2 dB (score 2.08).
   - Fitted values: boost 5 dB (was 2.5), look-ahead 1.3 ms (was 7.3), hold 32 ms.
3. **Two-stage lift release** (`lift.quickShare`, `lift.releaseQuickSec`). The fit sets
   quickShare to 0, so the lift still releases in one stage. See item 2 below.

Refitted with no engine change:
- Core: activity rise 4 ms and fall 0.3 s, slow release up to 0.1 s, fast release up to 0.6 ms,
  onset bonus 12 dB over 0.1 s.
- Lift: attack 1.84 ms, slow release 877 ms, sustain 69.7 ms, look-ahead 10.9 ms.

### Joint check and bake

- Layers 3 (soft clip), 6 (true-peak margin) and 7 (Style caps) were re-checked on the new core
  and kept unchanged.
  - softclip improves from 0.074 to 0.048.
  - truepeak stays within 0.002 for margins from 0.02 to 0.08 dB. 0.055 still matches isp_fs4,
    and no margin changes the chord_step flip.
  - selectorLinkBelow 1.5 still scores worse on stereo (0.602 against 0.585).
  - The Balanced cap did not change, so the Style rule holds.
- Merged, every render equals its layer's own result, and no reading flipped. Layer 8 now sets
  nothing; its notes record the check. Its round 1 punch look-ahead value is gone, because Punch
  no longer sits in front of the selector.
- `struct-defaults.json` has the 11 new fields at their struct defaults. No existing default
  changed. In `fitted-tuning.json`, 59 of 127 values differ from the struct defaults.
- Checks after the bake into `dsp/src/FittedTuning.cpp`:
  - `bake.py check` passes.
  - A render with no `--tuning` equals one with `--tuning measure/fit/fitted-tuning.json` bit for
    bit (whole kit, base settings and an everything-on setting).
  - ctest 17 of 17 (`LUFSMAXX_SKIP_TIMING=1`), fit harness tests 5 of 5.
- Latency drops from 4021 to 3483 samples at 48 kHz (83.8 to 72.6 ms). At 44.1 / 96 / 192 kHz it
  is 3371 / 6932 / 13807 (was 3865 / 8008 / 15957).

### What still does not match

1. **Release after long bursts and on tonal material.** The release is slow only while activity
   is within about 1 % of 1, and any long burst drives it there.
   - The 400 ms burst recovers in 7.1 ms at every Character. The reference takes 1.0 / 6.5 / 20.1 ms.
   - After the dense train, 0.1 dB recovery takes 1.9 / 1.9 / 6.6 ms. The reference takes
     11.7 / 13.5 / 19.4 ms.
   - Tonal material sits on the floor at every Character, so chord_step settle_down stays at 5 ms
     (reference 0 / 10 / 20 ms). This causes char10 chord_step 2.60 and the truepeak flip.
2. **Negative lift.** Around loud bursts the reference's upward stage cuts as well as boosts.
   - At a +6 dB 1 kHz burst its gain is -3 to -4 dB. It only gets back above 0 dB after about
     25 ms. Ours only boosts.
   - The same cut shows in noise_step, the mix, lowburst_highbed and stereo_link (dips of 11 to
     14 dB).
   - A quick release share gives lift back where the reference has cut, so the fit sets it to 0.
   - Results: upward chord_step 3.2, lowburst_highbed 2.9, stereo_link 2.2.
3. **Punch on loud noise and long bursts.**
   - Loud noise comes out at -0.99 dB against the reference's +1.34, because the catch limiter
     takes any boost back.
   - After long 1 kHz bursts the reference lifts by +7 dB. Ours does not.
   - The frequency-dependent rise (a 3 kHz tone under 60 Hz bursts, the xover_low probes; transient
     xover_low 2.46) cannot come from one broadband gain.
4. **Hold-out.** LufsMaxx is still 0.24 LU quieter and has a 0.4 dB lower true peak. The null did
   not deepen (-3.45 dB), so the remaining difference is not level alone.
5. **Unchanged from round 1:** stereo independence (stereo_link 1.42 in the stereo render), true
   peak per frequency, and discrete readings (round 1 items 5 to 7).

## Round 1

### Result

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

### Files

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

### Joint check after the merge

The merged layers reproduced each feature fit's own score, except char10. It went from 0.958
(after the lift fit) to 1.051 once the punch layer was added. The punch look-ahead adds latency in
front of the speed selector, even with Punch off. That moves the selector's analysis grid against the
signal. In char10 one quantised reading flipped: chord_step `settle_up_ms` 0 to 15 ms (reference 0).

A scan of `multiband.punch.lookaheadSec` over all 8 renders found a good range from 7.2 to 7.4 ms
(overall 0.8897 to 0.8899). At 7.1 ms char5 flips instead; at 7.5 ms char10 flips. The fit uses
7.3 ms, the middle. The transient render changes by 0.0006. The pre-rise is 14.6 ms against the
measured 15 ms.

### Bake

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

### Hold-out (music, never fitted against)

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

### Per render

Segments with a score of at least 0.05 in either tuning. Null depths in dB.

#### base: 0.878 -> 0.583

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

#### char5: 0.937 -> 0.560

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

#### char10: 1.128 -> 0.957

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

#### truepeak: 0.866 -> 0.581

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

#### softclip: 0.442 -> 0.074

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

#### transient: 2.563 -> 1.340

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

#### stereo: 0.921 -> 0.645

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

#### upward: 2.201 -> 1.487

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

### What matches well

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

### What does not match, and why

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

### Settings with no reference render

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
