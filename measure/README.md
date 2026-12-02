# Measurement tools

These tools read a limiter's behaviour off renders of one fixed test signal.
They are used to fit LufsMaxx's tuning constants to reference renders.

Install once:

```
pip install -r measure/requirements.txt
```

## 1. The test signal

```
python3 measure/make_test_signal.py
```

This writes `measurement-kit/LufsMaxx-test-48k.wav` (32-bit float, stereo) and
`LufsMaxx-test-48k.json`, the manifest. The manifest says where each segment
starts and what it is for. Levels above 0 dBFS are intentional. The limiter
under test has its threshold at 0 dBFS (Gain 0 dB) and its ceiling at
-0.10 dBFS.

## 2. Renders

A reference render is the test signal played through the reference limiter
and exported at 48 kHz, 32-bit float, full length. A LufsMaxx render comes from
the offline renderer:

```
build-tools/tools/lufsmaxx-render --in measurement-kit/LufsMaxx-test-48k.wav --out lmx.wav \
    [--tuning tuning.json] [--set settings.gainDb=0] [--no-compensate]
```

Latency does not matter. Every render is aligned to the dry file by
cross-correlation before anything is measured. A plug-in delay of up to 2 s is
found. A delay of a fraction of a sample is found too and shifted out. A
channel with inverted polarity is turned back and reported.

Renders must be stereo, like the test signal. A mono render is refused.

Check a DAW export once per session. Export the test signal with no plug-in on
the track and run:

```
python3 measure/analyze.py --check-dry daw-dry.wav
```

It says whether the export is the test signal unchanged: level, polarity,
channel order, mono summing, and resampling or time-stretch (the delay is
measured at the opening and the closing sync impulse separately).

## 3. analyze.py: measure renders

```
python3 measure/analyze.py --manifest M.json --dry dry.wav --render name=path.wav [--render ...] \
    [--ceiling-db -0.1] [--gain-db 0] [--out DIR] [--only seg,seg] [--no-plots]
```

`--manifest` and `--dry` default to the files in `measurement-kit/`.
For each render it writes:

- `DIR/<name>.json`: every measurement.
- `DIR/<name>-*.png`: plots of the sweep response, the static curves, the gain
  around each set of bursts, the band split, programme material, and stereo
  and cross-band coupling.

It also prints one summary line per segment.

All levels are in the limiter's own domain: the ceiling is 0 dB. The tool
removes the output gain (ceiling minus threshold) before measuring. Give the
right `--ceiling-db` when a render used another ceiling.

What is measured, per segment kind (full definitions in the docstrings of
`lmx/measure.py`):

| Kind | Segments | Main results |
|---|---|---|
| impulse | sync_start, sync_end | position, peak, energy within +-64 samples, ringing before and after |
| sweep | sweep_low | response at 1/6-octave points, 30 Hz to 20 kHz; flags points off flat by more than 0.1 dB |
| steps | steps_1k, lowlevel_steps | per step: fundamental in and out, gain, sample peak, THD; threshold |
| ramp | ramp_100 | peak-per-cycle level curve; sample-against-sample curve and its scatter ("memoryless" or "gain-riding") |
| bursts | bursts_1k, bursts_80, dense_bursts, lowlevel_bursts | gain trace; per burst: reduction, look-ahead, fall shape, hold, recovery times to 3, 1 and 0.1 dB, one- and two-exponential release fits; dense train against isolated burst |
| probe | xover_low, xover_mid, xover_high | per probe: gain, loud-tone gain, share of the reduction; split frequency |
| level_step | noise_step, chord_step | 10 ms gain before, during, after; settling times; release fit; added distortion |
| cross_band, stereo | lowburst_highbed, stereo_link | dip of each quiet tone during the low bursts, per channel; coupling and link (0 to 1) |
| isp, tone | isp_fs4, tone_5k_hot | sample peak, true peak at 4x and 16x, gain |
| mix | mix | BS.1770 integrated loudness, peaks, true peak, crest factor, octave-band spectrum change |

Time resolution of the gain traces: about 1 ms at 1 kHz and 12 ms at 80 Hz.
Read look-ahead from the 1 kHz segments.

Nothing is seen for one carrier period after a burst (1 ms at 1 kHz, 12.5 ms
at 80 Hz). A hold or a recovery that ends inside that time is reported as that
time, and marked: `hold_upper_bound` in a fit, and the key names in a burst's
`upper_bounds` list. Read those as "this long or shorter".

When a measurement cannot be trusted, the render's `problems` list says so,
prefixed with the segment name. For example, `stereo_link` reports
`crosstalk_db` and gives no link values when the channels are swapped or mixed.

Exit status: 0 when fine, 2 when a file has a problem (see the WARNING lines),
1 on errors.

## 4. compare.py: compare two renders

```
python3 measure/compare.py --manifest M.json --dry dry.wav --a name=path --b name=path \
    [--out DIR] [--ceiling-db -0.1] [--only seg,seg] [--weight seg=W ...] [--no-plots]
```

A is the render under test. B is the target. Either path may also be a JSON
file written by `analyze.py`; that side is then not measured again, and null
depths are left out.

Per segment it reports:

- null depth: level of A minus B, relative to B, in dB;
- gain-trace difference: RMS and largest, in dB;
- the difference of every single measurement.

It writes `DIR/<A>-vs-<B>.json` and the plots with both renders overlaid. The
last line printed is `score X`.

The score is 0 for identical renders and grows as they drift apart. Each
difference is first turned into dB-equivalent units (times by log ratio,
frequencies by log ratio, shares times 10). Each segment combines its trace
RMS, the RMS of its scalar errors and its null depth. The overall score is
the weighted RMS of the segment scores. The exact rules are at the top of
`lmx/compare.py`.

## 5. From Python (for a fitter)

Run from `measure/`, or put it on `sys.path`.

```python
from lmx import analysis, compare, io
man = io.load_manifest("measurement-kit/LufsMaxx-test-48k.json")
dry, _ = io.load_wav("measurement-kit/LufsMaxx-test-48k.wav", man.fs)
target = io.to_jsonable(analysis.analyze(dry, io.load_wav("ref.wav", man.fs)[0], man)[0])
trial = io.to_jsonable(analysis.analyze(dry, io.load_wav("lmx.wav", man.fs)[0], man)[0])
score = compare.compare(trial, target)["score"]
```

Pass `only=[...]` to `analyze` to measure a few segments and save time. A full
analysis takes about 5 s.

## 6. Tests

```
python3 -m pytest measure/tests -q
```

The tests build synthetic renders in Python with known behaviour (a pure delay
and gain, a clipper, a look-ahead limiter with known look-ahead, hold and
release, a two-band limiter with a known split, linked and unlinked stereo)
and check that the measurements recover it within stated tolerances.
`test_robustness.py` covers broken exports and limiters at the edges of what
the detectors can see. The tests take about 75 s.
