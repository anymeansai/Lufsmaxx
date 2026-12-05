# LufsMaxx DSP design

LufsMaxx is a mastering limiter: a four-band look-ahead limiter whose smoothing
speed is chosen by a psychoacoustic audibility estimate, followed by a wideband
catch limiter. Around it sit a low-level lift, a soft clipper and a transient
emphasis stage (Punch) between the band stage and the catch limiter.

This document is the contract every module is written against.

## Ground rules

1. **Original code, measured constants.** Every constant that shapes the sound
   lives in a `...Tuning` struct with a generic engineering default. Final
   values come from fitting against measured renders, or from public standards
   (ITU-R BS.1387 for the ear model, ITU-R BS.1770 for loudness and true peak).
   Do not hard-code magic numbers inside process code.
2. **Unity-ceiling domain.** The engine multiplies the input by the user Gain,
   so inside the engine the ceiling is always 1.0 (0 dB). The Output setting is
   one multiply at the very end. Modules never see Gain or Output.
3. **Streaming and block-size invariant.** `process(n)` must give bit-identical
   output for any split of the same input into blocks (n from 1 to maxBlock).
   Modules that work on frames (FFT) buffer internally and report the delay.
4. **Real-time safe.** No allocation, locks, I/O or exceptions in `process`.
   Everything is sized in `prepare`. Denormals: the host wrapper sets FTZ/DAZ,
   but states must still decay to exact zero (flush below 1e-30).
5. **Fixed latency.** A module's `latency()` never depends on user settings.
   A stage that is switched off still delays by the same amount.
6. **Sample rates** 44.1 to 192 kHz. Times are in seconds and converted with
   `round(t * fs)`. `rateFactor(fs)` is 1, 2 or 4 for FFT and partition sizes.
7. **Channels** 1 or 2 (`kMaxChannels`).
8. **Precision.** Audio buffers are `float`. Recursive accumulators that must
   not drift (running sums, rotators) use `double` and are re-synchronised.
9. C++20, no dependencies beyond the standard library in `dsp/`.

## Signal flow

All of this happens in the unity-ceiling domain.

```
in --[x gain]--> DcBlocker --> Lift --> SoftClip --> MultibandStage --> Punch --> CatchLimiter --[x output]--> out
```

| Stage | What it does | Latency |
|---|---|---|
| DcBlocker | first-order high-pass, optional | 0 |
| Lift | raises quiet material by up to `liftDb`; can also cut around loud material | look-ahead, fixed |
| SoftClip | 4x oversampled wave-shaper with a mix control | oversampler delay, fixed |
| MultibandStage | 4 linear-phase bands share one ceiling; per-band look-ahead envelopes; Punch drive | split + selector + envelope look-ahead + drive look-ahead (tuning only) |
| Punch | bounded boost on attacks, only where the signal is near the ceiling | look-ahead, fixed |
| CatchLimiter | wideband linked look-ahead limiter, then a hard clip at 1.0 | envelope look-ahead + true-peak filter |

The engine reports the sum as plug-in latency. Bypass and Delta use a dry path
delayed by the same amount.

## Modules

### LookaheadEnvelope (`Envelope.h`)

Turns a demand signal `d[n] >= 0` (dB of reduction needed at each sample) into a
smooth gain-reduction curve `g[n] >= 0` (dB) with look-ahead.

With `W = round(holdSec * fs)`:

1. Hold: `h[n] = max(d[n-2W .. n])`.
2. Activity: `a[n]` is a one-pole follower of `(h[n] > activityFloorDb ? 1 : 0)`
   with separate rise and fall time constants. It is near 0 for isolated peaks
   and near 1 while limiting is sustained or dense.
3. Release: `y[n] = max(h[n], c[n] * y[n-1])`, `c[n] = cFast + a[n] * (cSlow - cFast)`,
   where `cFast`, `cSlow` are `exp(-1/(tau*fs))` for the fast and slow release
   time constants (`tau <= 0` gives 0, an instant release). Flush `y` to 0 below 1e-30.
4. Attack: `g[n]` = Hann-weighted mean of `y` over the last `2W+1` samples
   (`W = 0`: no smoothing).
5. Alignment: extra pure delay so that the total latency is `alignSamples`.

Guarantee (brick wall): `g[n] >= d[n - latency]` for every n. Tests must check it.

### EnvelopeBank (`Envelope.h`)

`K` LookaheadEnvelopes with graded speed, all aligned to the slowest one, fed
the same demand. `blend()` crossfades linearly between neighbouring candidates
with a per-sample fractional index `f` in `[0, K-1]`. A linear blend of aligned
candidates keeps the brick-wall guarantee.

Candidate 0 is the fastest (`W = 0`, release instant): its output is the demand
itself, delayed. Candidate `K-1` is the slowest. Hold and release times are
spaced geometrically between the tuned minimum and maximum.

### PsychoModel (`PsychoModel.h`)

Masking threshold of one channel, frame by frame, from the power spectrum of a
Hann-windowed STFT frame. It follows the FFT ear model of ITU-R BS.1387 (PEAQ):
outer and middle ear weighting, grouping into quarter-Bark bands, internal
noise, level-dependent frequency spreading, forward masking, and the masking
offset. Two tunable refinements sit on top: a tonality-dependent offset
(noise-like maskers mask more than tonal ones) and extra masking around onsets.

`groupToBands()` applies the same ear weighting and band grouping to a
distortion spectrum so it can be compared with the mask.

### SpeedSelector (`SpeedSelector.h`)

Decides how fast the envelopes may be. It runs its own EnvelopeBank on the
wideband demand `max(0, 20 log10 |x|)`, applies each candidate's gain to the
(delayed) input, and for every analysis frame measures how audible each
candidate's distortion is: the noise-to-mask ratio between the distortion
spectrum (candidate output minus the level-matched input) and the PsychoModel
mask of the input.

It picks the fastest candidate whose score is under the tolerance set by
Character, interpolates a fractional index, applies the floor and the Style
cap, smooths the index and outputs one value per sample for all channels and
bands. `latency()` says how far the index lags its input.

Tonal floor. The floor in force is
`indexFloor * (1 - mix + mix * t^floorTonalityExponent)`, `mix = floorTonalityMix`.
`t` is the tonality of the input: the spectral flatness (dB) of each analysis
frame between `floorLowHz` and `floorHighHz`, power summed over the channels,
mapped from `floorNoiseFlatnessDb` (`t = 0`) to `floorToneFlatnessDb` (`t = 1`),
limited to `[0, 1]` and smoothed per hop by a one-pole of `floorSmoothSec`.
`t` starts at 1 (the full floor) and digitally silent frames leave it unchanged.
Steady tones then keep the floor that keeps them free of ripple, while noise and
dense music can use the fast candidates. `mix = 0` is the constant floor.

Sustain lift (round 3). The longer limiting goes on, the slower the candidates the
index is held to, and more so at a higher Character. At the end of every hop a
follower `s` (0..1) moves towards 1 with `sustainRiseSec` if the hop held any
limiting, towards 0 with `sustainFallSec` if it did not. The floor in force is
raised by `sustainLift * (character / 10)^sustainLiftCurve * s * w`, where `w` is
the tonal-floor weight above (`1 - mix + mix * t^floorTonalityExponent`), so noise
gets no lift. Unlike the floor, the lift is a soft bound: the Style cap compresses
it like any other decision. This gives the release that grows after long bursts
and with Character on tonal material; the audibility scores cannot ask for it
themselves, because a faster release always leaves less gain change behind once
the loud part has ended. `sustainLift = 0` is no lift, bit for bit.

Cost. Above 50 kHz the analysis runs at the base rate `fb = fs / rateFactor(fs)`
(44.1 or 48 kHz) after a decimation filter; only the index output runs at the
full rate, so the cost per second is the same at every sample rate. The
transforms of one frame are spread evenly over the hop that follows it, so no
single `process()` call carries all of them.

### Crossover (`Crossover.h`)

Linear-phase FIR split into 4 bands. The three lower bands are FIR filters of
odd length `N`; the top band is the input delayed by `(N-1)/2` minus the others,
so the bands sum to the delayed input exactly (to float rounding). Convolution
is FFT-based and partitioned; `latency()` includes any partition delay.

### BandAllocator, StereoLinker, TransientDetector (`BandAllocator.h`)

Per sample and channel, the allocator decides how much each band must come down
so that the signed band sum stays inside the ceiling, changing as little as
possible: bands whose sign opposes the overshoot are left alone; the others
share what is left by weighted water-filling (a band that already fits its
share is untouched, the rest are scaled to their share). Output is a demand in
dB per band, `>= 0`.

StereoLinker moves each channel's band demand toward the largest demand across
channels by a link amount. TransientDetector produces a 0..1 weight that blends
the sustain and transient link amounts.

### MultibandStage (`MultibandStage.h`)

Wires Crossover, SpeedSelector, BandAllocator, StereoLinker and one
EnvelopeBank per band and channel. Aligns the selector index with the band
gain it steers. Applies the band gains to the delayed bands and sums them.
With True Peak on, the ceiling handed to the allocator is lowered where the
oversampled peak of the band sum exceeds the sample peak.

Repair pass. The envelopes also lower bands that pulled the sum back (hold,
attack, linking), which can push the sum past the ceiling again. A last
allocation on the bands exactly as they leave the gains takes that back out per
sample, in the bands that push, with no envelope. `repairOvershoot` (0..1)
blends it in: 1 keeps the stage's output inside the ceiling, 0 leaves the rest
to the catch limiter.

Punch drive (round 3, `PunchDrive` in `Punch.h`, tuned under `multiband.punch.drive*`).
The part of Punch that acts inside the band stage, with the engine's Punch switch
and amount. Its input is the largest band-sum magnitude across channels (after the
true-peak ceiling). Per sample:

1. Overshoot `o = max(0, 20 log10 level)`, held over `driveHoldSec`: `h`.
2. Memory `m` follows `h`, up with `driveRiseSec`, down with `driveReleaseSec`.
3. Raw boost `amount * min(driveMaxDb, |h - m|)`: zero for steady limiting and for
   material that is not limited, large where the limiting changes (an attack, the
   gaps between the peaks of a loud low tone, the end of a loud passage).
4. Hann mean over `2*Ld+1` samples (`Ld = driveLookaheadSec`); the bands and the
   ceiling wait `Ld` to meet it.

The boost is one linear gain for every band of every channel, applied before the
allocator. A band that must come down takes its boost straight back (its demand
grows by the boost); the others keep it. So while one band is limited the rest of
the spectrum comes up, and when the limiting stops everything stays louder for a
moment. The output stays inside the ceiling all the same. `driveMaxDb = 0` removes
the drive and its delay. Otherwise the band path is `Lx + Lt + Ld + Le`, Punch on or
off (it depends on the tuning only); the stage's latency is the longer of that and
the selector's, so `Ld` adds latency only where the band path is the longer one
(with the round 3 tuning it is not: 3483 samples at 48 kHz, as before).

### Punch (`Punch.h`)

Transient emphasis after the band stage, before the catch limiter. (Since round 3
Punch also has a drive inside the band stage; see MultibandStage. The amount
scales both parts linearly in dB.) Per sample:

1. Detector: the largest `|x|` across channels feeds a fast and a slow one-pole
   follower; their ratio in dB, from `sensitivityDb` over `rangeDb`, is the
   transient strength 0..1.
2. Gate: the same peak, held over the `2*LA+1` samples the smoothing spans, in
   dB re the ceiling, opens the boost from 0 at `gateStartDb` to 1 at
   `gateStartDb + gateRangeDb` (a range of 0 or less makes it a switch).
3. Boost: strength x gate x amount x `maxBoostDb`, held for `holdSec`, then
   Hann-smoothed over `2*LA+1` samples (`LA = lookaheadSec`); the audio is
   delayed by `2*LA` so the ramp is complete when the attack arrives. The
   gain is always `>= 1`.

So Punch only acts where the band stage left the signal near the ceiling, that
is, where limiting happened. The catch limiter after it takes the lifted peaks
back to the ceiling, which leaves dense limited material louder; quiet material
passes untouched (bit for bit). Latency `2*LA`, the same with the stage on or off.

### TruePeakDetector, CatchLimiter (`CatchLimiter.h`)

TruePeakDetector estimates, for every sample, the largest magnitude of the
interpolated waveform around it (never less than the sample itself): a
polyphase Kaiser-windowed FIR, 8x by default with 64 taps per phase
(`TruePeakTuning`). 4x or short filters read peaks near Nyquist up to about
0.7 dB low.

CatchLimiter: demand `max(0, 20 log10 peak)` where peak is the largest sample
magnitude across channels (or, when True Peak is on, the true-peak estimate
plus `truePeakMarginDb`), one fixed LookaheadEnvelope, gain on the delayed
signal, then a hard clip at `+-1.0`. After it no output sample exceeds 1.0,
whatever came before. The detector always runs, so the latency does not depend
on the switch.

### SoftClip (`SoftClip.h`)

4x oversampling through two half-band FIR stages. At 4x: `u = x * drive`,
`w = sign(u) * shape(|u|)`, `out = mix * w + (1 - mix) * x`. The shape is linear
up to a knee start, then a smooth knee that reaches exactly 1.0 with zero slope,
flat above. Three shapes (Low, Mid, High) differ in drive and knee start.
Switching on or off crossfades over a few milliseconds against an equally
delayed clean path.

### Lift (`Lift.h`)

Upward compression as a level-dependent gain: full `liftDb` of boost below a
lower level, tapering to no boost near the ceiling. Peak detector linked across
channels, look-ahead, fast attack, programme-dependent release.

Two-stage release. Two followers chase the same static target with the same
attack. The main one releases at `releaseFastSec` after short peaks and
`releaseSlowSec` after sustained loud passages (`sustainSec` separates them);
the quick one always at `releaseQuickSec`. The applied share is
`quickShare x quick + (1 - quickShare) x main`, so the boost stays within
`[0, liftDb]` (before any cut, below). `quickShare = 0` is the one-stage release.

Cut and ease (round 3). The lift can also cut around loud material. The static
target is the taper (1 for quiet material, 0 near the ceiling) minus
`cutShare x cut`, where `cut` rises from 0 at `noneAboveDb` to 1 at
`noneAboveDb + cutRangeDb` (a half cosine, so the curve leaves `noneAboveDb`
without a corner). Both followers chase this target, so the share runs from
`-cutShare` to 1 and the gain stays within `[-cutShare x liftDb, liftDb]`. While
the level stays in the cut range a negative share is eased: an ease measure follows
the cut part of the held level with `cutEaseSec`, and the cut is scaled by
`1 - cutEase x ease`. The cut is therefore deepest at the onset of loud material,
gives part of itself back while it lasts, and takes it again when the level drops,
before the release brings the boost back. The sustain measure reads the taper
alone, so it stays within 0..1. `cutShare = 0` is boost only, bit for bit.

The boost and the cut are `liftDb x share` in dB. (The reference scales one
amount-independent share in linear gain instead; see FIT-REPORT, round 3.)

### DcBlocker (`DcBlocker.h`)

`y = x - s`, `s += a * (x - s)` in double precision.

### LoudnessMeter (`Loudness.h`)

ITU-R BS.1770-4: K-weighting, 400 ms blocks, momentary, short-term and gated
integrated loudness, and maximum true peak. Used by the plug-in's meters only.

### Limiter (`Limiter.h`)

The engine. Owns every stage, smooths Gain and Output, keeps the dry path for
Bypass and Delta, reports latency and fills the meter frame.

## Tests every module needs

- Block-size invariance: same input, random block sizes, bit-identical output.
- Latency: an impulse or step appears where `latency()` says.
- No allocation in `process` (tests link the allocation guard in `tests/TestUtil.h`).
- Silence in gives exact silence out, and states decay to exact zero.
- All supported sample rates, mono and stereo.
- The module's own guarantees (brick wall, exact band sum, output bound, ...).
