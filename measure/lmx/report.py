"""Plain-text summaries of an analysis and of a comparison.

Short on purpose: one line per segment with the numbers that describe the
limiter. Everything else is in the JSON.
"""
from __future__ import annotations


def _n(v, fmt: str = "+.2f", unit: str = "") -> str:
    """A number, or "-" when there is no reading."""
    if v is None:
        return "-"
    text = format(v, fmt)
    if float(text) == 0.0:
        text = format(0.0, fmt)  # no "-0.00"
    return text + unit


def _ms(v) -> str:
    if v is None:
        return "-"
    return f"{v:.1f} ms" if v < 100.0 else f"{v:.0f} ms"


def _hz(v) -> str:
    if v is None:
        return "-"
    return f"{v / 1000.0:g} kHz" if v >= 1000.0 else f"{v:g} Hz"


def _impulse(r: dict) -> str:
    return (f"at {r['offset_samples']:+d} samples, peak {_n(r['peak_db'])} dB (gain {_n(r['gain_db'])}), "
            f"energy {_n(r['energy_db'])} dB, ringing before {_n(r['pre_ringing_db'], '.0f')} / after "
            f"{_n(r['post_ringing_db'], '.0f')} dB")


def _sweep(r: dict) -> str:
    s = f"gain {_n(r['gain_db'])} dB, "
    if r["flat"]:
        return s + f"flat within {r['max_dev_db']:.2f} dB"
    worst = max(r["not_flat"], key=lambda p: abs(p["dev_db"]))
    return s + f"NOT flat: up to {worst['dev_db']:+.2f} dB at {_hz(worst['hz'])} ({len(r['not_flat'])} points off)"


def _steps(r: dict) -> str:
    top = max(r["steps"], key=lambda s: s["in_db"])
    low = min(r["steps"], key=lambda s: s["in_db"])
    thr = "no threshold reached" if r["threshold_in_db"] is None else f"threshold {r['threshold_in_db']:+.2f} dB"
    return (f"gain {_n(low['gain_db'])} dB at {low['in_db']:+.0f} in; {thr}; "
            f"{top['in_db']:+.1f} in -> {_n(top['out_db'])} out (sample peak {_n(top['out_peak_db'])}), "
            f"THD {_n(top['thd_db'], '.0f')} dB")


def _ramp(r: dict) -> str:
    thr = "no threshold reached" if r["threshold_in_db"] is None else f"threshold {r['threshold_in_db']:+.2f} dB"
    return (f"{r['shape']} (scatter {_n(r['scatter_db'], '.1f')} dB); {thr}; "
            f"top gain {_n(r['gain_top_db'])} dB; highest output peak {_n(r['max_out_peak_db'])} dB")


def _hold(f: dict) -> str:
    return ("<= " if f.get("hold_upper_bound") else "") + _ms(f["hold_ms"])


def _fit(b: dict) -> str:
    if b.get("best_fit") == 2 and b.get("fit2"):
        f = b["fit2"]
        return (f"release {_ms(f['tau_fast_ms'])} ({100 * f['frac_fast']:.0f} %) + {_ms(f['tau_slow_ms'])} "
                f"after {_hold(f)} hold (fit error {f['rms_err_db']:.2f} dB)")
    if b.get("fit1"):
        f = b["fit1"]
        return f"release {_ms(f['tau_ms'])} after {_hold(f)} hold (fit error {f['rms_err_db']:.2f} dB)"
    return "no release to fit"


def _rec(b: dict, key: str) -> str:
    return ("<= " if key in (b.get("upper_bounds") or []) else "") + _ms(b[key])


def _bursts(r: dict) -> list[str]:
    rows = r["bursts"]
    with_rec = [b for b in rows if b["deficit_end_db"] is not None]
    longest = max(with_rec or rows, key=lambda b: b["length_ms"])
    looks = [b["lookahead_ms"] for b in rows if b["lookahead_ms"] is not None]
    gr = longest["gr_db"] if longest["gr_db"] is not None else longest["gr_peak_db"]
    look = f"{min(looks):.1f} to {max(looks):.1f} ms" if looks and max(looks) - min(looks) > 0.3 else (
        _ms(looks[0]) if looks else "-")
    out = [f"bed gain {_n(r['rest_gain_db'])} dB; reduction {_n(gr, '.2f')} dB; look-ahead {look} "
           f"(sees {r['blind_ms']:.1f} ms or more); {_fit(longest)}; back within 1 dB after "
           f"{_rec(longest, 'recover_1db_ms')}, 0.1 dB after {_rec(longest, 'recover_01db_ms')}"]
    d = r.get("dense")
    if d:
        at, ai = d["after_train"], d["after_isolated"]
        out.append(f"after the dense train: tau {_ms(at['tau_ms'])}, 1 dB after {_rec(at, 'recover_1db_ms')}; "
                   f"after the isolated burst: tau {_ms(ai['tau_ms'])}, 1 dB after {_rec(ai, 'recover_1db_ms')}; "
                   f"tau ratio {_n(d['tau_ratio'], '.2f')}; bed in the train gaps {_n(d['train_bed_gain_min_db'])} dB")
    return out


def _probe(r: dict) -> str:
    shares = ", ".join(f"{_hz(p['freq_hz'])} {_n(p['band_share'], '.2f')}" for p in r["probes"])
    s = f"loud {_hz(r['loud_freq_hz'])} gain {_n(r['loud_gain_db'])} dB; "
    if r["split_hz"] is not None:
        s += f"split at {r['split_hz']:.0f} Hz (between {_hz(r['split_between_hz'][0])} and {_hz(r['split_between_hz'][1])}); "
    else:
        s += "no split above the loud tone; "
    if r["split_below_hz"] is not None:
        s += f"split below at {r['split_below_hz']:.0f} Hz; "
    return s + "share: " + shares


def _level_step(r: dict) -> str:
    return (f"gain {_n(r['gain_before_db'])} / {_n(r['gain_during_db'])} / {_n(r['gain_after_db'])} dB; settles "
            f"{_ms(r['settle_up_ms'])} after the step up, {_ms(r['settle_down_ms'])} after the step down; release tau "
            f"{_ms(r['release_tau_ms'])}; distortion {_n(r['distortion_before_db'], '.1f')} / "
            f"{_n(r['distortion_during_db'], '.1f')} / {_n(r['distortion_after_db'], '.1f')} dB")


def _cross_band(r: dict) -> str:
    parts = []
    for ch, c in r["channels"].items():
        for t in c["tones"]:
            parts.append(f"{ch}: burst gain {_n(c['burst_gain_db'])} dB, {_hz(t['freq_hz'])} tone dips "
                         f"{_n(t['dip_mean_db'], '.2f')} dB (coupling {_n(t['coupling'], '.2f')})")
    return "; ".join(parts)


def _stereo(r: dict) -> str:
    tones = ", ".join(f"{_hz(t['freq_hz'])} dips {_n(t['dip_mean_db'], '.2f')} dB (link {_n(t['link'], '.2f')})"
                      for t in r["right"]["tones"])
    return f"left burst gain {_n(r['left']['burst_gain_db'])} dB; right: {tones}; crosstalk {_n(r.get('crosstalk_db'), '.0f')} dB"


def _tone(r: dict) -> str:
    return (f"in peak {_n(r['in_peak_db'])} (true {_n(r['in_true_peak_db'])}) -> out peak {_n(r['out_peak_db'])}, "
            f"true peak {_n(r['out_true_peak_4x_db'])} (4x) {_n(r['out_true_peak_16x_db'])} (16x) dB; "
            f"gain {_n(r['gain_db'])} dB; THD {_n(r['thd_db'], '.0f')} dB")


def _mix(r: dict, makeup: float) -> str:
    return (f"loudness {r['loudness_in_lufs']:.2f} -> {r['loudness_out_lufs']:.2f} LUFS "
            f"({r['loudness_out_lufs'] + makeup:.2f} in the file); peak {_n(r['out_peak_db'])}, true peak "
            f"{_n(r['out_true_peak_db'])} dB; crest {r['crest_in_db']:.1f} -> {r['crest_out_db']:.1f} dB; "
            f"lowest 10 ms gain {_n(r['gain_min_db'], '.1f')} dB; tilt {_n(r['spectrum_tilt_db'])} dB")


def segment_lines(name: str, r: dict, makeup_db: float = 0.0) -> list[str]:
    """The summary line(s) of one segment."""
    kind = r.get("kind")
    if kind == "impulse":
        return [_impulse(r)]
    if kind == "sweep":
        return [_sweep(r)]
    if kind == "steps":
        return [_steps(r)]
    if kind == "ramp":
        return [_ramp(r)]
    if kind == "bursts":
        return _bursts(r)
    if kind == "probe":
        return [_probe(r)]
    if kind == "level_step":
        return [_level_step(r)]
    if kind == "cross_band":
        return [_cross_band(r)]
    if kind == "stereo":
        return [_stereo(r)]
    if kind in ("isp", "tone"):
        return [_tone(r)]
    if kind == "mix":
        return [_mix(r, makeup_db)]
    return []


def alignment_line(info: dict) -> str:
    return (f"delay {info['delay_samples']} samples ({info['delay_ms']:.2f} ms), sub-sample {info['subsample']:+.3f}, "
            f"polarity {'+' if info['polarity'] > 0 else 'inverted'}, drift {info['drift_samples']:+.2f} samples, "
            f"match {info['corr']:.3f}")


def summary(name: str, result: dict) -> str:
    """Summary of one result of `analysis.analyze`. Levels are in the limiter's domain (ceiling = 0 dB)."""
    o = result["overall"]
    lines = [f"== {name} ==",
             f"  {'alignment':<17}{alignment_line(result['alignment'])}",
             f"  {'file':<17}sample peak {o['peak_dbfs']:+.2f} dBFS, true peak {o['true_peak_dbfs']:+.2f} dBFS "
             f"(ceiling {result['ceiling_db']:+.2f} dBFS, removed below)"]
    for p in result["problems"]:
        lines.append(f"  {'WARNING':<17}{p}")
    for seg, r in result["segments"].items():
        for i, text in enumerate(segment_lines(seg, r, result["makeup_db"])):
            lines.append(f"  {seg if i == 0 else '':<17}{text}")
    return "\n".join(lines)


def dry_check(name: str, check: dict) -> str:
    """Summary of `align.check_dry`."""
    lines = [f"== dry check: {name} ==",
             f"  {'alignment':<17}{alignment_line(check)}",
             f"  {'level':<17}gain error {check['gain_error_db']:+.4f} dB, residual {check['residual_db']:.1f} dB, "
             f"stereo match {check['side_match']:+.2f}"]
    if check["ok"]:
        lines.append(f"  {'result':<17}OK: this is the test signal, unchanged")
    for p in check["problems"]:
        lines.append(f"  {'PROBLEM':<17}{p}")
    return "\n".join(lines)


def comparison(name_a: str, name_b: str, cmp: dict) -> str:
    """Summary of `compare.compare`: one line per segment and the largest single differences."""
    lines = [f"== {name_a} against {name_b} ==",
             f"  score {cmp['score']:.3f}   (0 = identical; about the mean difference in dB over everything measured)"]
    if cmp["fractional_shift_samples"]:
        lines.append(f"  {name_a} was shifted by {-cmp['fractional_shift_samples']:+.3f} samples before the null "
                     "(the renders sit a fraction of a sample apart)")
    lines.append(f"  {'segment':<18}{'null dB':>8}  {'trace rms':>9}  {'trace max':>9}  {'scalars':>7}  {'score':>6}")
    for seg, s in cmp["segments"].items():
        tr = list(s["traces"].values())
        rms = max((t["rms_db"] for t in tr), default=None)
        mx = max((t["max_db"] for t in tr), default=None)
        lines.append(f"  {seg:<18}{_n(s['null_db'], '.1f'):>8}  {_n(rms, '.3f'):>9}  {_n(mx, '.2f'):>9}  "
                     f"{_n(s['score_parts'].get('scalars'), '.2f'):>7}  {s['score']:>6.3f}")
    worst = [w for w in cmp["worst"] if abs(w["err"]) >= 0.05][:10]
    if worst:
        lines.append("  largest single differences (A, B, error in dB-equivalent units):")
        for w in worst:
            lines.append(f"    {w['segment'] + '.' + w['path']:<52}{_n(w['a'], '.3f'):>10} {_n(w['b'], '.3f'):>10} "
                         f"{w['err']:>+7.2f}")
    return "\n".join(lines)
