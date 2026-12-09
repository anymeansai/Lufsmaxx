"""The whole analysis of one render: align it, check it, measure every segment.

This is what analyze.py, compare.py and a fitter call. Everything it returns
is plain data (`io.to_jsonable` makes it JSON).
"""
from __future__ import annotations

import numpy as np

from . import align, dsp, measure
from .io import Manifest


def overall_checks(render: np.ndarray, info: dict, manifest: Manifest, ceiling_db: float) -> dict:
    """Checks on the file as a whole, before any segment is looked at.

      frames, channels
      peak_dbfs          largest sample of the render as it is in the file
      true_peak_dbfs     4x true peak of the file
      over_ceiling_db    peak_dbfs minus the stated ceiling (0 for a limiter that is driven
                         into its ceiling; far from 0 means --ceiling-db is wrong)
      missing_frames     how many frames of the last segment the render does not cover
      problems           plain-language list, empty when fine
    """
    r = render if render.ndim == 2 else render[:, None]
    pk = dsp.peak(r)
    problems = []
    last = max((s["start"] + s["length"] for s in manifest.segments), default=0)
    missing = max(0, last + info["delay_samples"] - len(r))
    if missing:
        problems.append(f"the render ends {missing} frames ({missing / manifest.fs:.2f} s) before the test signal does: "
                        "export the full length")
    over = float(dsp.db(pk) - ceiling_db)
    if pk <= 0.0:
        problems.append("the render is silent")
    elif over > 0.05:
        problems.append(f"the largest sample is {over:+.2f} dB above the stated ceiling ({ceiling_db:+.2f} dBFS): "
                        "check --ceiling-db")
    elif over < -0.05:
        problems.append(f"the largest sample is {-over:.2f} dB under the stated ceiling ({ceiling_db:+.2f} dBFS): "
                        "check --ceiling-db, or the limiter never reached its ceiling")
    return {
        "frames": int(len(r)),
        "channels": int(r.shape[1]),
        "peak_dbfs": float(dsp.db(pk)),
        "true_peak_dbfs": float(dsp.db(dsp.true_peak(r, 4))),
        "over_ceiling_db": over,
        "missing_frames": int(missing),
        "problems": problems,
    }


def analyze(dry: np.ndarray, render: np.ndarray, manifest: Manifest, ceiling_db: float = -0.1,
            gain_db: float = 0.0, only: list[str] | None = None) -> tuple[dict, np.ndarray]:
    """Align one render against the dry file and measure it.

    `dry` and `render` are float64, frames x channels, at the manifest's sample
    rate. `ceiling_db` is the limiter's output ceiling in dBFS, `gain_db` its
    input gain (0 for the standard renders). `only` limits the work to the
    named segments.

    Returns (result, aligned):
      result    {"alignment": ..., "overall": ..., "problems": [...], "sample_rate", "ceiling_db",
                 "gain_db", "makeup_db", "segments": {name: measurements}}
                "alignment" is `align.align_render`'s info, "overall" is `overall_checks`, each
                segment is what the function for its kind in `measure` returns. "problems"
                collects every warning in plain language (a segment's own "problems" come in
                as "<segment>: ..."); measurements are still made when it is not empty, but
                should not be trusted.
      aligned   the render moved to the dry file's time (whole samples, and the fraction of a
                sample when there is one), with the dry file's shape, polarity undone, still
                in dBFS (the ceiling is NOT removed)

    Raises ValueError when the render's channel count differs from the dry
    file's: a mono export of the stereo test signal cannot be measured (which
    channel, or what sum, it holds is unknown). Export it in stereo.
    """
    if dry.ndim != 2 or render.ndim != 2:
        raise ValueError("audio must have shape (frames, channels)")
    if render.shape[1] != dry.shape[1]:
        raise ValueError(f"the render has {render.shape[1]} channel(s), the test signal {dry.shape[1]}: "
                         "export the render with the same channels (stereo)")
    aligned, info = align.align_render(dry, render, manifest)
    overall = overall_checks(render, info, manifest, ceiling_db)
    res = measure.measure_all(dry, aligned, manifest, ceiling_db, gain_db, only)
    problems = list(info["problems"]) + list(overall["problems"])
    for name, seg in res["segments"].items():
        problems += [f"{name}: {p}" for p in seg.get("problems", [])]
    out = {"alignment": info, "overall": overall, "problems": problems}
    out.update(res)
    return out, aligned
