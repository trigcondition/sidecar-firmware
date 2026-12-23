#!/usr/bin/env python3
"""plugins/ufx_pingpong/check_manifest.py - the manifest as the packer and the Rytm's SEND FX pages take it: it validates with
tools/rmp_pack.py, P5..P13 are named with short names of at most 4 characters and long names of at most 12 (the packer's limit; the
0x51 SENDFX FULL NAMES message takes 16), every one defaults to 0 (a host without RMP3_CAP_FX_P16 hands 0 there, and 0 is today's
sound), and the last name is above P12, so the Rytm shows page 3 as well as page 2 (it takes its page count from the highest P named)."""
import json, os, sys
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, "..", "..", "tools"))
import rmp_pack  # noqa: E402

m = json.load(open(os.path.join(here, "manifest.json")))
rmp_pack._manifest(m)   # raises PackError on anything the packer refuses
knobs = {k["p"]: k for k in m["knobs"]}
assert sorted(knobs) == list(range(1, 14)), "P1..P13 named, no gap"
for p in range(5, 14):
    k = knobs[p]
    assert len(k["short"]) <= 4 and len(k["long"]) <= 12, (p, k)
    assert k.get("default", 64) == 0, f"P{p} must default to 0 (today's sound)"
assert max(knobs) > 12, "page 3 needs a name above P12"
assert [knobs[p]["default"] for p in range(1, 5)] == [36, 64, 96, 127], "P1..P4 as they were"
src = open(os.path.join(here, "pingpong.c")).read()
assert "RMP3_CAP_FX_P16" in src.split("static const rmp3_plugin g3")[1], "the plugin wants RMP3_CAP_FX_P16"
# the pages' extent: the host's nx (highest P named - 4) and the 0x51 chunks (P5..P8, P9..P12, P13..P16) the manifest produces
nx = max(knobs) - 4
assert nx == 9, nx
assert [min(4, nx - 4 * c) for c in range(3) if nx - 4 * c > 0] == [4, 4, 1], "chunks 1..3 carry 4, 4 and 1 names"
print("check_manifest: nine extra controls (nx 9: chunks of 4 / 4 / 1)")
print("check_manifest: P5..P13 named (<= 4 / 12 characters), default 0, page 3 reached, FX_P16 wanted PASS")
