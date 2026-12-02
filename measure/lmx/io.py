"""Loading audio and the test-signal manifest.

Audio is always float64 with shape (frames, channels).
"""
from __future__ import annotations

import json
import math
import os
import re
from dataclasses import dataclass

import numpy as np
import soundfile as sf


@dataclass
class Manifest:
    """The JSON written next to the test signal: where each segment is and what it holds."""

    data: dict

    @property
    def fs(self) -> int:
        return int(self.data["sample_rate"])

    @property
    def frames(self) -> int:
        return int(self.data["frames"])

    @property
    def threshold_db(self) -> float:
        return float(self.data.get("threshold_dbfs", 0.0))

    @property
    def segments(self) -> list[dict]:
        return self.data["segments"]

    def names(self) -> list[str]:
        return [s["name"] for s in self.segments]

    def segment(self, name: str) -> dict:
        """The segment called `name`. Raises KeyError listing the names that exist."""
        for s in self.segments:
            if s["name"] == name:
                return s
        raise KeyError(f"no segment '{name}' in the manifest; it has: {', '.join(self.names())}")

    def has(self, name: str) -> bool:
        return any(s["name"] == name for s in self.segments)

    def by_kind(self, kind: str) -> list[dict]:
        return [s for s in self.segments if s["kind"] == kind]


def load_manifest(path: str) -> Manifest:
    with open(path) as f:
        return Manifest(json.load(f))


def load_wav(path: str, expect_fs: int | None = None) -> tuple[np.ndarray, int]:
    """Read a WAV file as float64, shape (frames, channels).

    With `expect_fs`, a file at any other sample rate is refused: the analysis
    never resamples.
    """
    x, fs = sf.read(path, dtype="float64", always_2d=True)
    if expect_fs is not None and fs != expect_fs:
        raise ValueError(f"{path}: sample rate is {fs} Hz, expected {expect_fs} Hz. Render again at {expect_fs} Hz.")
    return x, int(fs)


def write_wav(path: str, x: np.ndarray, fs: int) -> None:
    """Write 32-bit float WAV (levels above 0 dBFS survive)."""
    sf.write(path, np.asarray(x, dtype=np.float32), fs, subtype="FLOAT")


def segment_audio(x: np.ndarray, seg: dict, before: int = 0, after: int = 0) -> np.ndarray:
    """Samples of one segment, optionally with extra samples either side (zero-padded at the file ends)."""
    a = seg["start"] - before
    b = seg["start"] + seg["length"] + after
    out = np.zeros((b - a, x.shape[1]))
    lo, hi = max(a, 0), min(b, len(x))
    if hi > lo:
        out[lo - a:hi - a] = x[lo:hi]
    return out


def to_jsonable(obj, digits: int | None = None):
    """Turn numpy values into plain Python, and NaN or infinity into None, so json.dump accepts the result."""
    if isinstance(obj, dict):
        return {str(k): to_jsonable(v, digits) for k, v in obj.items()}
    if isinstance(obj, (list, tuple)):
        return [to_jsonable(v, digits) for v in obj]
    if isinstance(obj, np.ndarray):
        return [to_jsonable(v, digits) for v in obj.tolist()]
    if isinstance(obj, (bool, np.bool_)):
        return bool(obj)
    if isinstance(obj, (int, np.integer)):
        return int(obj)
    if isinstance(obj, (float, np.floating)):
        v = float(obj)
        if not math.isfinite(v):
            return None
        return round(v, digits) if digits is not None else v
    return obj


def save_json(path: str, obj) -> None:
    with open(path, "w") as f:
        json.dump(to_jsonable(obj), f, indent=1)
        f.write("\n")


def safe_name(name: str) -> str:
    """A render name as part of a file name: anything but letters, digits, dot, dash and underscore becomes "_"."""
    return re.sub(r"[^A-Za-z0-9._-]+", "_", name).strip("_") or "render"


def split_named(arg: str) -> tuple[str, str]:
    """A command-line "name=path" as (name, path). A bare path is named after its file."""
    if "=" in arg and not os.path.exists(arg):
        name, path = arg.split("=", 1)
        return name.strip() or os.path.splitext(os.path.basename(path))[0], path
    return os.path.splitext(os.path.basename(arg))[0], arg
