"""Shared fixtures: the dry test signal and synthetic renders, built once per test run."""
from __future__ import annotations

import os
import sys

import numpy as np
import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
MEASURE = os.path.dirname(HERE)
for p in (MEASURE, HERE):
    if p not in sys.path:
        sys.path.insert(0, p)

import make_test_signal  # noqa: E402
import synth  # noqa: E402
from lmx import align, measure  # noqa: E402
from lmx.io import Manifest  # noqa: E402

FS = 48000
LATENCY = 4800  # the synthetic plug-ins are 100 ms late, like the real engine will be


@pytest.fixture(scope="session")
def kit():
    """(dry, manifest): the test signal exactly as the WAV holds it (32-bit float)."""
    x, man = make_test_signal.build(FS)
    return x.astype(np.float32).astype(np.float64), Manifest(man)


class Render:
    """A synthetic render plus everything derived from it, computed on first use."""

    def __init__(self, dry, manifest, raw):
        self.dry, self.manifest, self.raw = dry, manifest, raw
        self._aligned = None
        self._segs = {}

    @property
    def aligned(self):
        if self._aligned is None:
            self._aligned, self.info = align.align_render(self.dry, self.raw, self.manifest)
        return self._aligned

    def seg(self, name: str) -> dict:
        if name not in self._segs:
            res = measure.measure_all(self.dry, self.aligned, self.manifest, ceiling_db=synth.CEILING_DB, only=[name])
            self._segs[name] = res["segments"][name]
        return self._segs[name]


LIMITER = dict(lookahead_s=0.005, hold_s=0.020, release_s=0.100)


@pytest.fixture(scope="session")
def clip_render(kit):
    dry, man = kit
    return Render(dry, man, synth.clipper(dry, LATENCY))


@pytest.fixture(scope="session")
def limiter_render(kit):
    dry, man = kit
    return Render(dry, man, synth.lookahead_limiter(dry, FS, linked=True, latency=LATENCY, **LIMITER))


@pytest.fixture(scope="session")
def unlinked_render(kit):
    dry, man = kit
    return Render(dry, man, synth.lookahead_limiter(dry, FS, linked=False, latency=LATENCY, **LIMITER))


@pytest.fixture(scope="session")
def slow_render(kit):
    """Same limiter with a longer hold and release: the measurements must see the difference."""
    dry, man = kit
    return Render(dry, man, synth.lookahead_limiter(dry, FS, lookahead_s=0.010, hold_s=0.040, release_s=0.250,
                                                    latency=LATENCY))
