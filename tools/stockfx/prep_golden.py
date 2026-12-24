#!/usr/bin/env python3
"""tools/stockfx/prep_golden.py - the stock-following delay and reverb's golden A/B data (core/tests/test_stockfx_golden.cpp):
our black-box captures of the stock DELAY and REVERB (int32 bus samples at 48 kHz in .npz files, kept out of the repo)
turned into raw files the C++ test reads.

    python3 tools/stockfx/prep_golden.py CAPTURES_DIR OUT_DIR
    STOCKFX_GOLDEN=OUT_DIR make -C core build/test_stockfx_golden && STOCKFX_GOLDEN=OUT_DIR core/build/test_stockfx_golden

CAPTURES_DIR holds the .npz captures and the .json tables of the stock measurements. OUT_DIR gets, for every array of
every capture the test uses, <case>.<array>.bin (little-endian, int32 / uint16 / uint32 / float32 / float64 as the array is) and
one line in manifest.txt: "<case> <array> <dtype> <rows> <cols>"; and times.txt, one line a measured delay time:
"<bpm x 10> <TIM> <lag in frames> <1 when the time was reached from below>"; and dec2.txt, one line a measured reverb
decay at GAI 127: "<RDEC> <window s> <energy gain, one output channel over one send channel> <T60 s by octave 63 Hz ..
16 kHz, 0 where none>". Needs numpy."""
import json, os, sys
import numpy as np

KEEP = ("fdb-", "xw-", "filt-", "dov-", "dovloop-", "runaway-", "glide-sine-", "tail", "rdec-", "rtone-", "rvx-", "rpan-",
        "rmod-", "rmodsine-")


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    src, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    lines = []
    for fn in sorted(os.listdir(src)):
        if not fn.endswith(".npz") or not fn.startswith(KEEP):
            continue
        case = fn[:-4]
        z = np.load(os.path.join(src, fn))
        for k in z.files:
            a = z[k]
            dt = {np.dtype(np.int32): "i32", np.dtype(np.uint16): "u16", np.dtype(np.uint32): "u32", np.dtype(np.float32): "f32",
                  np.dtype(np.float64): "f64"}[a.dtype]
            if a.ndim == 1:
                rows, cols = a.shape[0], 1
            else:
                rows, cols = a.shape[0], int(np.prod(a.shape[1:]))
            np.ascontiguousarray(a).astype(a.dtype.newbyteorder("<")).tofile(os.path.join(out, f"{case}.{k}.bin"))
            lines.append(f"{case} {k} {dt} {rows} {cols}")
    with open(os.path.join(out, "manifest.txt"), "w") as f:
        f.write("\n".join(lines) + "\n")
    # the measured delay times: tim.json at the project's 127.0 BPM (TIM 0..22 reached from the kit's 23 downward, 23..127
    # from below), tim-bpm*.json (the kit's TIM 23 base at another tempo: a value under 23, or 23 at a faster tempo, was
    # reached from above, at a slower one from below), maxtime.json (30 BPM, from below)
    t = []
    for fn in sorted(os.listdir(src)):
        if fn == "tim.json" or (fn.startswith("tim-bpm") and fn.endswith(".json")):
            j = json.load(open(os.path.join(src, fn)))
            bpm = j["bpm"] or 127.0
            for r in j["rows"]:
                if not r.get("do_peak", 1):   # no echo inside the capture's window (TIM 127 at 30 BPM: maxtime.json has it)
                    continue
                tim = r["TIM"]
                below = tim > 23 or (tim == 23 and bpm <= 127.0)
                t.append(f"{int(round(bpm * 10))} {tim} {int(r['lag'])} {int(below)}")
    for r in json.load(open(os.path.join(src, "maxtime.json"))):
        t.append(f"300 {r['TIM']} {int(r['peak_lag'])} 1")
    with open(os.path.join(out, "times.txt"), "w") as f:
        f.write("\n".join(t) + "\n")
    d = []
    for r in json.load(open(os.path.join(src, "dec2.json"))):
        b = r["t60_bands_L"]
        bands = " ".join(f"{(b.get(k) or 0):.5f}" for k in ("63", "125", "250", "500", "1000", "2000", "4000", "8000", "16000"))
        d.append(f"{r['RDEC']} {r['window_s']} {r['energy'][0] / r['in_energy']:.6g} {bands}")
    with open(os.path.join(out, "dec2.txt"), "w") as f:
        f.write("\n".join(d) + "\n")
    print(f"{len(lines)} arrays, {len(t)} delay times, {len(d)} reverb decays -> {out}")


if __name__ == "__main__":
    main()
