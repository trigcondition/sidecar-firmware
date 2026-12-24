#!/usr/bin/env python3
"""tools/stock/prep_golden.py FIRST SECOND OUTDIR : prepares the stock-layer voice's golden A/B for
core/tests/test_stock_golden.cpp and test_stock_laws.cpp (STOCK_GOLDEN=OUTDIR make -C core test).

FIRST and SECOND are the two measurement rounds of the stock sample player (not in this repo: captures made from the
stock code are kept private). FIRST: vectors/ (NAME.s32le, NAME.ctl.u32le with 8 columns, manifest.json), samples/*.wav,
raw/*.json. SECOND: vectors/ (10 columns: the record's fraction added), samples/, m0_f0.json (the searched start
fraction of FIRST's pitched vectors), br_steps.json. OUTDIR gets:

  samples/STEM.s16   each test sample as raw int16 little-endian, mono
  cases.txt          one vector a line: name group s32 ctl ncols sample.s16 frames rate note f0
                     (f0: the start fraction in 2^-28 frame for a vector without a fraction column, else -1)
  laws.txt           rate TUNw FINw note step rate | gain LEVw gain | brstep BR step (step in 1/32768 of full scale)

Plain Python 3, no numpy. The C++ tests parse no JSON."""
import json
import os
import sys
import wave

STEP48, STEP441 = 0x40000000, 0x3ACCCCCD


def wav_to_s16(src, dst):
    w = wave.open(src, "rb")
    if w.getsampwidth() != 2 or w.getnchannels() != 1:
        sys.exit("prep_golden: %s is not 16-bit mono" % src)
    n, rate, data = w.getnframes(), w.getframerate(), w.readframes(w.getnframes())
    w.close()
    with open(dst, "wb") as f:
        f.write(data)
    return n, rate


def trig_note(trig):
    """the trig's note for the rate law: 36 (unpitched) for a pad or a note 0..11, else the MIDI note"""
    if isinstance(trig, dict):
        nt = int(trig.get("note", 36))
        return 36 if nt < 12 else nt
    return 36


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    first, second, out = (os.path.abspath(a) for a in sys.argv[1:4])
    os.makedirs(os.path.join(out, "samples"), exist_ok=True)
    f0s = json.load(open(os.path.join(second, "m0_f0.json")))
    smp = {}
    for d in (os.path.join(first, "samples"), os.path.join(second, "samples")):
        for f in sorted(os.listdir(d)):
            if f.endswith(".wav"):
                stem = f[:-4]
                smp[f] = (os.path.join("samples", stem + ".s16"),) + wav_to_s16(os.path.join(d, f), os.path.join(out, "samples", stem + ".s16"))
    rows = []
    for d, ncols, grp0 in ((os.path.join(first, "vectors"), 8, "first"), (os.path.join(second, "vectors"), 10, None)):
        for v in json.load(open(os.path.join(d, "manifest.json")))["vectors"]:
            name = v["name"]
            rel, frames, rate = smp[v["sample"]]
            if ncols == 8:   # no fraction column: the searched start fraction (pitched), 0 at unity
                f0 = int(f0s.get(name, 0))
            else:
                f0 = -1
            rows.append("%s %s %s %s %d %s %d %d %d %d" % (name, grp0 or v.get("group", "-"), os.path.join(d, name + ".s32le"),
                                                          os.path.join(d, name + ".ctl.u32le"), ncols, rel, frames, rate, trig_note(v["trig"]), f0))
    with open(os.path.join(out, "cases.txt"), "w") as f:
        f.write("\n".join(rows) + "\n")
    laws = []
    raw = os.path.join(first, "raw")
    for fn in ("tun.json", "fin.json", "tunfin.json", "note.json", "note2.json"):
        for key, rec in json.load(open(os.path.join(raw, fn))):
            if not rec or "eff" not in rec or "rate" not in rec:
                continue
            e = rec["eff"]
            note = 36
            if fn == "note.json":
                note = key[0]
            elif fn == "note2.json":
                note = key[2]
            note = 36 if note < 12 else note
            step = STEP441 if e[2] >> 8 == 7 else STEP48
            laws.append("rate %d %d %d %d %d" % (e[0], e[1], note, step, rec["rate"]))
    for key, rec in json.load(open(os.path.join(raw, "lev.json"))):
        if rec and "gain" in rec:
            laws.append("gain %d %d" % (rec["eff"][7], rec["gain"]))
    for br, step in sorted(json.load(open(os.path.join(second, "br_steps.json"))).items(), key=lambda kv: int(kv[0])):
        laws.append("brstep %d %.9f" % (int(br), step))
    with open(os.path.join(out, "laws.txt"), "w") as f:
        f.write("\n".join(laws) + "\n")
    print("prep_golden: %d vectors, %d samples, %d law lines in %s" % (len(rows), len(smp), len(laws), out))


if __name__ == "__main__":
    main()
