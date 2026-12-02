"""Differences between two analysed renders, and one score a fitter can minimise.

Render A is the one under test, render B the one it should match. Per segment
the comparison gives:

  null_db     level of (A - B) relative to B over the segment, in dB. Both renders
              are in the limiter's domain and aligned to the dry file. -200 = identical,
              0 = as different as two unrelated signals of the same level.
  traces      for every gain trace the two analyses share: RMS and largest
              difference in dB
  curves      the same for long lists of numbers that are not traces
              (sweep response, ramp curve)
  scalars     every single number the two analyses share: A, B, A - B and the
              normalised error `err` described below

The score
---------
Every difference is first turned into "dB-equivalent" units, so that different
kinds of numbers can be added up. For a number in dB that is the difference
itself. The other kinds use the rules in `scalar_error`:

  levels, gains (dB, LU)        a - b
  floors (THD, distortion, ringing, scatter)
                                both raised to at least -80 dB first, then (a - b) / 4
  times (ms)                    10 * log10((a + 0.5) / (b + 0.5)): +26 % is 1, twice is 3
  frequencies (Hz)              20 * log10(a / b): +12 % is 1
  ratios                        10 * log10(a / b)
  shares, links, shapes (0..1)  10 * (a - b)
  one side has no reading       6

Each segment then has up to three parts:

  traces    RMS over all its traces and dB curves of (A - B), in dB
  scalars   RMS over its scalars of err, each limited to +-12
  null      20 * log10(1 + 10^(null_db / 20)): the gain error in dB that would leave
            the same residual (-40 dB -> 0.09, -20 dB -> 0.83, 0 dB -> 6.0)

  segment score = sqrt(mean of the squares of the parts it has, weighted by PART_WEIGHTS)
  score         = sqrt(weighted mean over segments of segment score squared)

Segment weights default to 1 and can be set per segment. The score is 0 when
the renders are identical and grows smoothly as they drift apart; it reads
roughly as "the renders differ by this many dB on average across everything
that was measured".
"""
from __future__ import annotations

import math
import re

import numpy as np

from . import dsp
from .io import Manifest

PART_WEIGHTS = {"traces": 1.0, "scalars": 1.0, "null": 1.0}
ERR_LIMIT = 12.0          # one scalar never counts for more than this
MISSING_ERR = 6.0         # error when only one of the two has a reading
FLOOR_DB = -80.0          # below this, distortion-like levels are treated as equal
LONG_LIST = 12            # numeric lists longer than this are compared as curves

# Numbers that describe the test signal or the analysis, not the limiter.
_SKIP = {
    "in_db", "in_peak_db", "in_true_peak_db", "loudness_in_lufs", "crest_in_db", "freq_hz", "hz",
    "carrier_hz", "loud_freq_hz", "burst_freq_hz", "start_ms", "length_ms", "window_ms", "step_up_ms", "step_down_ms",
    "time_resolution_ms", "blind_ms", "settle_tol_up_db", "settle_tol_down_db", "scatter_shift_samples",
    "peak", "polarity", "split_between_hz", "freqs_hz", "kind", "source", "traces", "problems", "upper_bounds",
    "crosstalk_db",  # a check on the export, not limiter behaviour
}
_SKIP_PATHS = ("curve.in_db", "wave_curve.in")
_FLOORS = re.compile(r"(thd_db|thdn_db|ringing_db|outside_db|scatter_db|^distortion_.*_db)$")
_SHARES = {"band_share", "link", "link_min", "link_max", "coupling", "frac_fast", "fall_shape"}


def _leaf(path: str) -> str:
    return re.sub(r"\[\d+\]", "", path.split(".")[-1])


def flatten(result: dict) -> tuple[dict, dict, dict]:
    """Walk one segment's measurements.

    Returns (scalars, curves, labels):
      scalars   path -> number or None, e.g. "bursts[2].fit1.tau_ms"
      curves    path -> list of numbers (lists longer than 12 entries)
      labels    path -> text or True/False (compared for equality only)
    Numbers that describe the test signal rather than the limiter are left out.
    """
    scalars, curves, labels = {}, {}, {}

    def walk(obj, path: str) -> None:
        if isinstance(obj, dict):
            for k, v in obj.items():
                if k in _SKIP:
                    continue
                walk(v, f"{path}.{k}" if path else str(k))
        elif isinstance(obj, (list, tuple)):
            if any(path.endswith(p) for p in _SKIP_PATHS):
                return
            if obj and all(isinstance(v, dict) for v in obj):
                for i, v in enumerate(obj):
                    walk(v, f"{path}[{i}]")
            elif len(obj) > LONG_LIST:
                curves[path] = [None if v is None else float(v) for v in obj]
            else:
                for i, v in enumerate(obj):
                    walk(v, f"{path}[{i}]")
        elif isinstance(obj, (bool, np.bool_, str)):
            labels[path] = obj if isinstance(obj, str) else bool(obj)
        elif obj is None:
            scalars[path] = None
        elif isinstance(obj, (int, float, np.integer, np.floating)):
            v = float(obj)
            scalars[path] = v if math.isfinite(v) else None

    walk(result, "")
    return scalars, curves, labels


def scalar_error(path: str, a: float | None, b: float | None) -> float | None:
    """Difference of one measurement in dB-equivalent units (see the module text). None: nothing to compare."""
    if a is None and b is None:
        return None
    if a is None or b is None:
        return MISSING_ERR if b is None else -MISSING_ERR
    key = _leaf(path)
    if _FLOORS.search(key):
        return (max(a, FLOOR_DB) - max(b, FLOOR_DB)) / 4.0
    if key.endswith("_ratio"):
        return 10.0 * math.log10(max(a, 1e-6) / max(b, 1e-6))
    if key.endswith("_ms"):
        return 10.0 * math.log10((max(a, 0.0) + 0.5) / (max(b, 0.0) + 0.5))
    if key.endswith("_hz"):
        return 20.0 * math.log10(max(a, 1e-6) / max(b, 1e-6))
    if key in _SHARES:
        return 10.0 * (a - b)
    return a - b


def _fit_filter(sa: dict, sb: dict) -> set[str]:
    """Paths of two-exponential fit values to ignore: they only mean something when both fits chose two."""
    drop = set()
    for path in sa:
        m = re.match(r"(.*)fit2\.", path)
        if m:
            best = m.group(1) + "best_fit"
            if not (sa.get(best) == 2 and sb.get(best) == 2):
                drop.add(path)
        if _leaf(path) == "best_fit":
            drop.add(path)
    return drop


def series_difference(a: list, b: list) -> dict | None:
    """RMS and largest absolute difference of two equally long lists, over the entries both have."""
    if len(a) != len(b) or not a:
        return None
    va = np.array([np.nan if v is None else v for v in a], dtype=np.float64)
    vb = np.array([np.nan if v is None else v for v in b], dtype=np.float64)
    ok = np.isfinite(va) & np.isfinite(vb)
    if not np.any(ok):
        return None
    d = va[ok] - vb[ok]
    return {"rms": float(np.sqrt(np.mean(d * d))), "max": float(np.max(np.abs(d))),
            "mean": float(np.mean(d)), "n": int(np.sum(ok))}


def null_depth(a: np.ndarray, b: np.ndarray) -> dict:
    """Level of (a - b) relative to b in dB, for all channels together and per channel, and a's level against b's."""
    d = a - b
    e_d, e_a, e_b = np.sum(d * d, axis=0), np.sum(a * a, axis=0), np.sum(b * b, axis=0)

    def ratio(p, q):
        if q <= 0.0:
            return None if p <= 0.0 else 0.0
        return float(dsp.db10(p / q))

    return {
        "null_db": ratio(float(np.sum(e_d)), float(np.sum(e_b))),
        "null_db_per_channel": [ratio(float(p), float(q)) for p, q in zip(e_d, e_b)],
        "level_diff_db": ratio(float(np.sum(e_a)), float(np.sum(e_b))),
    }


def null_error(null_db: float | None) -> float | None:
    """The gain error in dB that would leave a residual of null_db."""
    if null_db is None:
        return None
    return float(20.0 * math.log10(1.0 + 10.0 ** (min(null_db, 20.0) / 20.0)))


fractional_shift = dsp.fractional_shift


def compare_segment(res_a: dict, res_b: dict) -> dict:
    """Differences between the measurements of one segment (no audio needed).

    Returns {"traces", "curves", "scalars", "labels"} as described at the top of
    the module. Curves count toward the score when they are in dB.
    """
    sa, ca, la = flatten(res_a)
    sb, cb, lb = flatten(res_b)
    drop = _fit_filter(sa, sb)
    scalars = {}
    for path in sa:
        if path in drop or path not in sb:
            continue
        err = scalar_error(path, sa[path], sb[path])
        if err is None:
            continue
        a, b = sa[path], sb[path]
        scalars[path] = {"a": a, "b": b, "diff": (a - b) if a is not None and b is not None else None, "err": err}
    curves = {}
    for path in ca:
        if path in cb:
            d = series_difference(ca[path], cb[path])
            if d is not None:
                d["in_db"] = _leaf(path).endswith("_db")
                curves[path] = d
    traces = {}
    ta, tb = res_a.get("traces") or {}, res_b.get("traces") or {}
    for name in ta:
        if name in tb:
            d = series_difference(ta[name]["db"], tb[name]["db"])
            if d is not None:
                traces[name] = {"rms_db": d["rms"], "max_db": d["max"], "mean_db": d["mean"], "n": d["n"]}
    labels = {p: {"a": la[p], "b": lb[p], "same": la[p] == lb[p]} for p in la if p in lb}
    return {"traces": traces, "curves": curves, "scalars": scalars, "labels": labels}


def segment_score(cmp: dict, null_db: float | None = None) -> tuple[float, dict]:
    """Score of one segment from `compare_segment` and its null depth. Returns (score, parts)."""
    parts = {}
    sq, n = 0.0, 0
    for t in cmp["traces"].values():
        sq += t["rms_db"] ** 2 * t["n"]
        n += t["n"]
    for c in cmp["curves"].values():
        if c["in_db"]:
            sq += c["rms"] ** 2 * c["n"]
            n += c["n"]
    if n:
        parts["traces"] = math.sqrt(sq / n)
    errs = [min(abs(s["err"]), ERR_LIMIT) for s in cmp["scalars"].values()]
    if errs:
        parts["scalars"] = math.sqrt(sum(e * e for e in errs) / len(errs))
    ne = null_error(null_db)
    if ne is not None:
        parts["null"] = min(ne, ERR_LIMIT)
    if not parts:
        return 0.0, parts
    wsum = sum(PART_WEIGHTS[k] for k in parts)
    return math.sqrt(sum(PART_WEIGHTS[k] * v * v for k, v in parts.items()) / wsum), parts


def compare(res_a: dict, res_b: dict, manifest: Manifest | None = None, aligned_a: np.ndarray | None = None,
            aligned_b: np.ndarray | None = None, weights: dict | None = None, only: list[str] | None = None) -> dict:
    """Compare two results of `analysis.analyze`.

    With the aligned renders (and the manifest) the null depth of every segment
    is measured too; without them the comparison uses the measurements alone,
    which is all a fitter needs when it only keeps the JSON of the target.

    Alignment normally removes each render's fraction of a sample already
    (`align.align_render`). When what is left still differs by more than 0.02
    samples between the two (an analysis made with an older version), A is
    shifted by that fraction before the null is taken, and
    "fractional_shift_samples" says by how much.

    weights: {segment name: weight} for the overall score, default 1 each.
    only: compare just these segments.

    Returns {"score", "segments": {name: {"kind", "score", "score_parts", "weight", "null_db",
    "null_db_per_channel", "level_diff_db", "traces", "curves", "scalars", "labels"}},
    "worst": the 15 scalars with the largest |err|, "fractional_shift_samples"}.
    """
    weights = weights or {}
    names = [n for n in res_a["segments"] if n in res_b["segments"] and (only is None or n in only)]
    xa = xb = None
    shift = 0.0
    if manifest is not None and aligned_a is not None and aligned_b is not None:
        xa = aligned_a * dsp.lin(-res_a["ceiling_db"])
        xb = aligned_b * dsp.lin(-res_b["ceiling_db"])
        # what is left of each render's fraction of a sample after alignment removed it
        left_a = res_a["alignment"]["subsample"] - res_a["alignment"].get("subsample_removed", 0.0)
        left_b = res_b["alignment"]["subsample"] - res_b["alignment"].get("subsample_removed", 0.0)
        shift = float(left_a - left_b)
        if abs(shift) > 0.02:
            xa = fractional_shift(xa, -shift)
        else:
            shift = 0.0
    segs, worst = {}, []
    tot, wtot = 0.0, 0.0
    for name in names:
        ra, rb = res_a["segments"][name], res_b["segments"][name]
        cmp = compare_segment(ra, rb)
        null = {"null_db": None, "null_db_per_channel": None, "level_diff_db": None}
        if xa is not None:
            seg = manifest.segment(name)
            lo = max(seg["start"] - 1024, 0)
            hi = min(seg["start"] + seg["length"] + 1024, len(xa), len(xb))
            null = null_depth(xa[lo:hi], xb[lo:hi])
        score, parts = segment_score(cmp, null["null_db"])
        w = float(weights.get(name, 1.0))
        tot += w * score * score
        wtot += w
        entry = {"kind": ra.get("kind"), "score": score, "score_parts": parts, "weight": w}
        entry.update(null)
        entry.update(cmp)
        segs[name] = entry
        for path, s in cmp["scalars"].items():
            worst.append({"segment": name, "path": path, "a": s["a"], "b": s["b"], "err": s["err"]})
    worst.sort(key=lambda r: -abs(r["err"]))
    return {
        "score": math.sqrt(tot / wtot) if wtot > 0.0 else 0.0,
        "fractional_shift_samples": shift,
        "segments": segs,
        "worst": worst[:15],
    }
