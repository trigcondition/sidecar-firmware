#!/usr/bin/env python3
"""tools/stockfx/fit_tables.py - core/fx/stockfx_tables.h: the stock-following delay and reverb's fitted tables, from our
black-box captures of the stock effects (kept out of the repo) and the reverb comparison's fitted constants.

    python3 tools/stockfx/fit_tables.py CAPTURES_DIR REVERB_FIT_JSON LOOP_FIT_JSON TAP_FIT_JSON > core/fx/stockfx_tables.h

What is fitted (each table 128 entries, one a knob value):
- the delay filters' one coefficient table a(v) (the low-pass y += a (x - y); the high-pass pole c = 1 - a, in the form
  y = c y1 + (1 + c) / 2 (x - x1)): per capture, the first echo of an impulse against the gain and filter model,
  least squares; the table from the high-pass captures, the low-pass captures fitted alongside as a check; between the
  captured values (every 8th) interpolated in log(-log(1 - a));
- the overdrive, one law for every DOV: y = sign(u) (G / a) (1 - exp(-(a |u|)^p))^(1/p), a = a0 + a1 DOV; p, a0 and
  a1 fitted jointly on the static sine-ramp captures and the loop's noise bursts (the stage before the high-pass);
  G(DOV) from the measured small-signal table;
- T60(RDEC): the mid-band (500 Hz, 1 kHz, 2 kHz octaves) T60 with the shelf out (GAI 127) at every measured RDEC,
  interpolated in log; RDEC 127 a hold (1000 s);
- R(GAI): the shelf's extra high-frequency decay (dB a second) from the 16 kHz T60 of the FRQ 0 column against GAI 127's;
- the network's shelf corner by FRQ: the low-pass (a one-pole with its zero at Nyquist) of its input mix, from the
  stock's first 30 ms at GAI 0 against GAI 127 (rtone.json's early third octaves), fitted on the 10, 12.5 and 16 kHz
  thirds per captured FRQ;
- the network's early gain by RDEC: the stock's first 10 ms (left, from the onset) against RDEC 64's, at RDEC 0, 4, 8,
  16 .. 64 (rdec-V: GAI 64); from RDEC 64 up the first 50 ms are the same, so 0 dB.
The network's loop shelf (its corner a factor times the input's, times the line's own shelf gain to a power) is
fitted on the reverb itself against the captures' T60 grid and GAI 64 decays: LOOP_FIT_JSON, written by
`STOCKFX_FIT=loop:<file> core/build/test_stockfx_golden` (the golden test's own measures; see its loop_fit()). Its
early part (one mono tap on a line: its offset and gain, and the levels of the diffusor's direct output and the
tank's taps, as factors on REVERB_FIT_JSON's) likewise: TAP_FIT_JSON, from `STOCKFX_FIT=tap:<file>` (tap_fit()),
the offset held at one where the steady 1 kHz sine's level moves at the LFO's rate (STOCKFX_TAP_OFF).
Both cores take the same input mix (dry x GAI / 127, the low-pass the rest, at the network's corners). The reverb cores'
other fitted constants (pre-delay latency, the plate's loop shelf corners, gains, allpass coefficients, output tap
signs, the plate's calibration table) are copied from REVERB_FIT_JSON. Needs numpy
and scipy."""
import json, os, sys
import numpy as np
from scipy.signal import lfilter
from scipy.optimize import minimize_scalar, least_squares

FS = 48000.0
EARLY_V = [0, 4, 8, 16, 24, 32, 40, 48, 56, 64]
# DOV 1 .. 7: the knee of the low-level ramp captures (dovlow: gains at 0.007 FS, scaled so DOV 0 is 1.95588)
G_DOV_V = [0, 1, 2, 3, 4, 5, 6, 7, 8, 16, 24, 32, 48, 64, 80, 96, 112, 127]
G_DOV = [1.95588, 1.90702, 1.90128, 1.90844, 1.92118, 1.93683, 1.95418, 1.97264, 1.990, 2.157, 2.330, 2.505, 2.857,
         3.209, 3.562, 3.915, 4.269, 4.600]


def hp(x, a):
    c = 1.0 - a
    return lfilter([(1 + c) / 2, -(1 + c) / 2], [1, -c], x)


def lp(x, a):
    return lfilter([a], [1, -(1 - a)], x)


def u2a(u):
    return 1.0 - np.exp(-np.exp(u))


def a2u(a):
    return float(np.log(-np.log(1.0 - a)))


def null_db(e, m):
    g = float(np.dot(e, m) / np.dot(m, m))
    return 10 * np.log10(np.sum((e - g * m) ** 2) / np.sum(e ** 2)), g


def fit_coef(e, model):
    r = minimize_scalar(lambda u: null_db(e, model(u2a(u)))[0], bounds=(-9.0, 2.6), method="bounded",
                        options=dict(xatol=1e-6))
    nd, g = null_db(e, model(u2a(r.x)))
    return float(u2a(r.x)), nd, g


def load(src, name):
    return np.load(os.path.join(src, name + ".npz"))


def filters(src, log):
    hpf, lpf = {}, {}
    # the high-pass alone (the low-pass out at DLPF 127): DHPF v
    for v in [0] + list(range(8, 128, 8)) + [127]:
        nm = f"filt-{v}-127"
        if not os.path.exists(os.path.join(src, nm + ".npz")):
            continue
        z = load(src, nm)
        x, e = z["x"].astype(float) / 2 ** 31, z["e1"].astype(float) / 2 ** 31
        a, nd, g = fit_coef(e, lambda a: hp(x, a))
        hpf[v] = a
        log.append(f"high-pass DHPF {v:3d}: a {a:.6f} null {nd:6.1f} dB gain {g:.5f}")
    a0 = hpf[0]
    # the low-pass at DHPF 0 + DLPF v (the high-pass at 0 always in)
    for v in range(0, 127, 8):
        z = load(src, f"filt-0-{v}")
        x, e = z["x"].astype(float) / 2 ** 31, z["e1"].astype(float) / 2 ** 31
        a, nd, g = fit_coef(e, lambda a: lp(hp(x, a0), a))
        lpf[v] = a
        log.append(f"low-pass  DLPF {v:3d}: a {a:.6f} null {nd:6.1f} dB gain {g:.5f}")
    # one table serves both filters: the high-pass captures (nulls of -43 .. -77 dB) define it; the low-pass captures
    # agree within 4 % from v 24 up and are only logged (below that the low-pass leaves almost nothing of an impulse
    # this small, and the float model does not follow the stock's fixed-point arithmetic there)
    vs = sorted(hpf)
    u = [a2u(hpf[v]) for v in vs]
    for v in vs:
        if v in hpf and v in lpf:
            log.append(f"v {v:3d}: high-pass a {hpf[v]:.6f}, low-pass a {lpf[v]:.6f} ({100 * (lpf[v] / hpf[v] - 1):+.1f} %)")
    table = [float(u2a(np.interp(v, vs, u))) for v in range(128)]
    return table, hpf, lpf


def od_law(u, G, a, pw):
    """the overdrive law: y = sign(u) (G / a) (1 - exp(-(a |u|)^p))^(1/p)"""
    x = np.maximum(a * np.abs(u), 1e-30)
    return np.sign(u) * G / a * (1 - np.exp(-x ** pw)) ** (1 / pw)


def od_fit(src, a0, log):
    """the overdrive as one law for every DOV, a = a0 + a1 DOV, p and the two a's fitted jointly on the static
    captures (dov.json: a 100 Hz sine rising to |u| 0.069, FDB 0, every captured DOV; per cycle the + and - peaks in
    and out, their means taking the bus offset out) and the loop captures (dovloop: a noise burst at FDB 16 / 64 / 127,
    DOV 64 and 127, nine echoes; the loop simulated with the stage before the high-pass, then the clip). G is the
    small-signal table (G_DOV). Weights: 1 % of a static peak counts as a loop residual of -30 dB"""
    stat = {}
    for r in json.load(open(os.path.join(src, "dov.json"))):
        t = np.array(r["rows"], float) / 2 ** 31
        stat.setdefault(r["DOV"], []).append(((t[:, 0] + t[:, 1]) / 2, (t[:, 2] + t[:, 3]) / 2))
    loops = {}
    for dv in (64, 127):
        for fb in (16, 64, 127):
            z = load(src, f"dovloop-{fb}-{dv}")
            loops[(fb, dv)] = (z["x"].astype(float) / 2 ** 31, z["e"].astype(float) / 2 ** 31)
    kf = np.concatenate([[0], np.geomspace(0.002, 2.0, 200)])   # the stage as a gain table, as the delay holds it
    c = 1.0 - a0
    hb, ha = np.array([(1 + c) / 2, -(1 + c) / 2]), np.array([1, -c])
    per = 2834   # TIM 3 at 127 BPM

    def G(dv):
        return float(np.interp(dv, G_DOV_V, G_DOV))

    def loop(x, fb, g):
        xin = np.zeros(per)
        xin[:len(x)] = x
        zi = np.zeros(1)
        prev = np.zeros(per)
        out = []
        for k in range(10):
            v = (xin if k == 0 else 0) + fb / 127 * prev
            y, zi = lfilter(hb, ha, v * np.interp(np.abs(v), kf, g), zi=zi)
            prev = np.clip(y, -1, 1)
            out.append(prev[:len(x)])
        return np.array(out[:9])

    def errs(q, peaks=False):
        pw, b0, b1 = q
        se = np.concatenate([(od_law(u, G(dv), b0 + b1 * dv, pw) - y) / y for dv in sorted(stat) for u, y in stat[dv]])
        le, pk = [], {}
        for (fb, dv), (x, e) in sorted(loops.items()):
            g = od_law(kf, G(dv), b0 + b1 * dv, pw) / np.maximum(kf, 1e-30)
            g[0] = G(dv)
            m = loop(x, fb, g)
            le.append(((m - e) / np.sqrt(np.mean(e ** 2))).ravel())
            pk[(fb, dv)] = (10 * np.log10(np.mean((m - e) ** 2) / np.mean(e ** 2)),
                            100 * max(abs(abs(m[k]).max() / abs(e[k]).max() - 1) for k in range(9) if abs(e[k]).max() > 65536 / 2 ** 31))
        return (se, pk) if peaks else np.concatenate([se * 30] + le)

    r = least_squares(errs, [1.05, 0.112, 0.0506], x_scale=[0.05, 0.02, 0.005], max_nfev=120)
    pw, b0, b1 = (float(v) for v in r.x)
    se, pk = errs(r.x, True)
    log.append(f"overdrive: p {pw:.6f}, a = {b0:.7f} + {b1:.7f} DOV; static ({len(stat)} DOV values) within "
               f"{100 * np.sqrt(np.mean(se ** 2)):.2f} % rms, worst {100 * abs(se).max():.2f} %")
    for (fb, dv), (db, e) in sorted(pk.items(), key=lambda t: (t[0][1], t[0][0])):
        log.append(f"overdrive in the loop, FDB {fb:3d} DOV {dv:3d}: residual {db:.1f} dB, echo peaks within {e:.1f} %")
    return pw, b0, b1


def t60_table(src):
    rows = json.load(open(os.path.join(src, "dec2.json")))
    pts = sorted((r["RDEC"], np.mean([r["t60_bands_L"][k] for k in ("500", "1000", "2000")])) for r in rows if r["RDEC"] < 127)
    v = np.array([p[0] for p in pts], float)
    t = np.array([p[1] for p in pts], float)
    return [float(np.exp(np.interp(k, v, np.log(t)))) for k in range(127)] + [1000.0], pts


def shelf_r(src):
    rt = json.load(open(os.path.join(src, "rtone.json")))
    rows = sorted([r for r in rt["rows"] if r["kind"] == "shelf" and r["fx"]["RFRQ"] == 0], key=lambda r: r["fx"]["GAI"])
    g = np.array([r["fx"]["GAI"] for r in rows], float)
    t = np.array([r["t60_bands_L"]["16000"] for r in rows], float)
    R = 60.0 / t - 60.0 / t[-1]
    return [float(max(0.0, np.interp(k, g, R))) for k in range(128)], list(zip(g.tolist(), R.tolist()))


def shelf_corners(src, log):
    """the network's shelf corner (Hz) at FRQ 0, 32, 64, 96, 127: the stock's first 30 ms at GAI 0 against GAI 127 is
    the input's low-pass, 1 / sqrt(1 + (tan(pi f / fs) / tan(pi fc / fs))^2), fitted in dB on the 10, 12.5 and 16 kHz
    thirds (below them the response is too near 0 dB to place the corner, above them the bus rolls off)"""
    rt = json.load(open(os.path.join(src, "rtone.json")))
    th = list(rt["third"])
    rows = {(r["fx"]["RFRQ"], r["fx"]["GAI"]): r for r in rt["rows"] if r["kind"] == "shelf"}
    sel = [th.index(f) for f in (10000, 12500, 16000)]
    f = np.array([th[k] for k in sel], float)
    out = []
    for v in (0, 32, 64, 96, 127):
        d = (np.array(rows[(v, 0)]["third_early_L"]) - np.array(rows[(v, 127)]["third_early_L"]))[sel]
        r = least_squares(lambda q: -10 * np.log10(1 + (np.tan(np.pi * f / FS) / np.tan(np.pi * q[0] / FS)) ** 2) - d,
                          [3000.0], bounds=(100.0, 23000.0))
        out.append(float(r.x[0]))
        log.append(f"network shelf FRQ {v:3d}: corner {r.x[0]:.0f} Hz, the thirds within {np.abs(r.fun).max():.2f} dB")
    return out


def early_gain(src, log):
    """dB of the stock's first 10 ms (left, from the onset) against RDEC 64's, at kEarlyV"""
    def first(v):
        rb = load(src, f"rdec-{v}")["rb"].astype(float)
        a = np.abs(rb).max(1)
        on = int(np.argmax(a > 1e-3 * a.max()))
        return np.sqrt(np.mean(rb[on:on + 480, 0] ** 2))
    ref = first(64)
    out = [float(20 * np.log10(first(v) / ref)) for v in EARLY_V]
    log.append("network early gain (dB) at RDEC " + ", ".join(f"{v}: {d:.2f}" for v, d in zip(EARLY_V, out)))
    return out


def flt(t):
    """a C float literal: 13 -> 13.0f"""
    return t + ("f" if ("." in t or "e" in t) else ".0f")


def arr(name, vals, fmt="%.9g", per=8, ctype="float"):
    s = f"const {ctype} {name}[{len(vals)}] = {{\n"
    for i in range(0, len(vals), per):
        s += "    " + ", ".join(flt(fmt % x) if ctype == "float" else fmt % x for x in vals[i:i + per]) + ",\n"
    return s + "};\n"


def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    src, fitp, loopp, tapp = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
    log = []
    coef, hpf, lpf = filters(src, log)
    odp, oda0, oda1 = od_fit(src, hpf[0], log)
    t60, t60pts = t60_table(src)
    R, rpts = shelf_r(src)
    fcB = shelf_corners(src, log)
    loop = json.load(open(loopp))
    log.append(f"network loop shelf: corner x {loop['loop_fc']:.4g} x h^{loop['loop_pow']:.4g} ({loop['note']})")
    egB = early_gain(src, log)
    tap = json.load(open(tapp))
    log.append(f"network early tap: line {tap['tap_line']} {tap['tap_off']} frames back, x {tap['tap_w']:.4g} kT; direct x "
               f"{tap['eb']:.4g}, tank taps x {tap['tb']:.4g} ({tap['note']})")
    fit = json.load(open(fitp))
    A, B = fit["A"], dict(fit["B"])
    B["frq_fc"] = fcB
    kT0 = B["kT"]
    B["kE"], B["kT"] = B["kE"] * tap["eb"], B["kT"] * tap["tb"]
    # the overdrive's small-signal gain per DOV (DOV 0 itself stays clean: no curve)
    G = [float(np.interp(d, G_DOV_V, G_DOV)) for d in range(128)]
    o = []
    o.append("// core/fx/stockfx_tables.h - GENERATED by tools/stockfx/fit_tables.py (do not edit): the stock-following delay and\n"
             "// reverb's fitted tables (core/fx/stockfx_laws.h uses them), from our black-box captures of the stock effects and the\n"
             "// reverb comparison's fitted constants. One entry a knob value 0..127 unless said.\n")
    o.append("#pragma once\n\nnamespace core {\nnamespace fx {\nnamespace sfx {\n\n// the fit, as the tool printed it\n")
    for line in log:
        o.append("//   " + line + "\n")
    o.append("\n// the delay filters' coefficient a(v): low-pass y += a (x - y); high-pass pole 1 - a\n")
    o.append(arr("kCoef", coef))
    o.append("// the overdrive: small-signal gain G by DOV; the law's p and a = a0 + a1 DOV (its ceiling G / a)\n")
    o.append(arr("kDovG", G))
    o.append(f"const double kOdP = {odp:.9g}, kOdA0 = {oda0:.9g}, kOdA1 = {oda1:.9g};\n")
    o.append("// T60 (s) of the reverb's mid bands with the shelf out, by RDEC (127: a hold); measured at "
             + ", ".join(str(int(v)) for v, _ in t60pts) + "\n")
    o.append(arr("kT60", t60))
    o.append("// the shelf's extra high-frequency decay R (dB a second) by GAI; measured at "
             + ", ".join("%d: %.1f" % (g, r) for g, r in rpts) + "\n")
    o.append(arr("kShelfR", R))
    for nm, c in (("B", B), ("A", A)):
        o.append(f"// reverb core {nm} ({'the 16-line network' if nm == 'B' else 'the plate'}): fitted constants\n")
        o.append(f"const int kLat{nm} = {int(c['lat'])};   // frames the first output comes after the input at PRE 0, the core's own included\n")
        o.append(f"// the shelf corner (Hz) at FRQ {c['frq_v']}, linear between"
                 + (" (the input's low-pass, its zero at Nyquist)" if nm == "B" else "") + "\n" + arr(f"kFrqFc{nm}", c["frq_fc"], per=5))
        if nm == "B":
            o.append(f"// the loop shelf's corner: the input's x kLoopFc{nm} x the line's shelf gain to the power kLoopPow{nm}\n")
            o.append(f"const float kLoopFc{nm} = {flt('%.6g' % loop['loop_fc'])}, kLoopPow{nm} = {flt('%.6g' % loop['loop_pow'])};\n")
            o.append("// the early gain (dB) on the diffusor's direct output at RDEC kEarlyVB (0 from 64 up); the mono tap: line, frames\n"
                     "// back (read before the frame's write), gain. The offset also sets the phase a steady sine's tap meets: the\n"
                     "// left's level movement at 1 kHz repeats with the offset mod 48 (one 1 kHz period), so a 1 kHz depth figure\n"
                     "// pins this offset rather than matching the stock\n")
            o.append(arr("kEarlyVB", EARLY_V, "%d", 10, "int") + arr("kEarlyDbB", egB, "%.4f", 10))
            o.append(f"const int kTapLineB = {int(tap['tap_line'])}, kTapOffB = {int(tap['tap_off'])};\n")
            o.append(f"const float kTapGB = {flt('%.9g' % (kT0 * tap['tap_w']))};\n")
        mod = f"kMod{nm} = {flt('%.9g' % c['mod'])}, " if nm == "A" else ""   # (the network's LFO: stock_reverb.cpp)
        o.append(f"const float kGain{nm} = {flt('%.9g' % c['gain'])}, kE{nm} = {flt('%.9g' % c['kE'])}, kT{nm} = {flt('%.9g' % c['kT'])}, "
                 f"{mod}kAp{nm} = {flt('%.9g' % c['kap'])};\n")
    o.append(arr("kSignL", B["sL"], "%.0f", 16) + arr("kSignR", B["sR"], "%.0f", 16))
    o.append(f"const float kLscaleA = {flt('%.9g' % A['lscale'])}, kApFloorA = {flt('%.9g' % A['kap_floor'])};\n")
    o.append(arr("kSideDelayA", A["sd"], "%d", 3, "int") + arr("kSideWeightA", A["sw"], per=3))
    o.append(arr("kCalVA", A["cal_v"], "%d", 17, "int") + arr("kCalLsA", A["cal_ls"], per=6))
    o.append("\n}  // namespace sfx\n}  // namespace fx\n}  // namespace core\n")
    sys.stdout.write("".join(o))


if __name__ == "__main__":
    main()
