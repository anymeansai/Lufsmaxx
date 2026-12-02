#!/usr/bin/env python3
"""Read a limiter's behaviour off renders of the LufsMaxx test signal.

Usage:
  analyze.py --manifest M.json --dry dry.wav --render name=path.wav [--render ...]
             [--ceiling-db -0.1] [--gain-db 0] [--out DIR] [--only seg,seg] [--no-plots]
             [--check-dry path.wav]

For every render this writes DIR/<name>.json (every measurement, see
lmx/measure.py for what each number means) and DIR/<name>-*.png (plots), and
prints a short summary. Levels in the output are in the limiter's own domain:
the ceiling is 0 dB.

--check-dry takes the test signal as it comes out of the DAW with no limiter
on the track and says whether it is still the test signal (level, timing,
stereo). Do this once per session before trusting the other renders.

Exit status: 0 fine, 2 when a file has a problem (see the WARNING lines), 1 on errors.
"""
from __future__ import annotations

import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

from lmx import align, analysis, io, report  # noqa: E402

KIT = os.path.join(HERE, "..", "measurement-kit")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--manifest", default=os.path.join(KIT, "LufsMaxx-test-48k.json"),
                    help="manifest written by make_test_signal.py")
    ap.add_argument("--dry", default=os.path.join(KIT, "LufsMaxx-test-48k.wav"), help="the test signal itself")
    ap.add_argument("--render", action="append", default=[], metavar="NAME=PATH",
                    help="a render of the test signal through the limiter (repeat for more)")
    ap.add_argument("--ceiling-db", type=float, default=-0.1, help="output ceiling of the limiter in dBFS (default -0.1)")
    ap.add_argument("--gain-db", type=float, default=0.0, help="input gain of the limiter in dB (default 0)")
    ap.add_argument("--out", default="analysis", help="directory for the JSON and PNG files (default ./analysis)")
    ap.add_argument("--only", default=None, help="comma-separated segment names to measure (default: all)")
    ap.add_argument("--no-plots", action="store_true", help="write the JSON only")
    ap.add_argument("--check-dry", action="append", default=[], metavar="PATH",
                    help="a render made WITHOUT the limiter: check that it is the test signal, unchanged")
    args = ap.parse_args(argv)
    if not args.render and not args.check_dry:
        ap.error("give at least one --render name=path.wav (or --check-dry path.wav)")

    manifest = io.load_manifest(args.manifest)
    dry, _fs = io.load_wav(args.dry, manifest.fs)
    if len(dry) != manifest.frames:
        print(f"WARNING: {args.dry} has {len(dry)} frames, the manifest says {manifest.frames}: "
              "this is not the file the manifest was written for", file=sys.stderr)
    only = [s.strip() for s in args.only.split(",")] if args.only else None
    if only:
        for name in only:
            manifest.segment(name)  # raises with the list of valid names
    os.makedirs(args.out, exist_ok=True)
    status = 0

    for arg in args.check_dry:
        name, path = io.split_named(arg)
        y, _ = io.load_wav(path, manifest.fs)
        check = align.check_dry(dry, y, manifest)
        io.save_json(os.path.join(args.out, f"{io.safe_name(name)}-drycheck.json"), check)
        print(report.dry_check(name, check))
        print()
        if not check["ok"]:
            status = 2

    for arg in args.render:
        name, path = io.split_named(arg)
        y, _ = io.load_wav(path, manifest.fs)
        result, _aligned = analysis.analyze(dry, y, manifest, args.ceiling_db, args.gain_db, only)
        result["name"], result["file"] = name, os.path.abspath(path)
        json_path = os.path.join(args.out, f"{io.safe_name(name)}.json")
        io.save_json(json_path, result)
        print(report.summary(name, result))
        written = [json_path]
        if not args.no_plots:
            from lmx import plots
            written += plots.plot_all([(name, io.to_jsonable(result))], args.out, io.safe_name(name))
        print(f"  wrote {len(written)} files: {json_path} and {len(written) - 1} plots in {args.out}")
        print()
        if result["problems"]:
            status = 2
    return status


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, RuntimeError) as e:
        print(f"analyze.py: {e}", file=sys.stderr)
        sys.exit(1)
