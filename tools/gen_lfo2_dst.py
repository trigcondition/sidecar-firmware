#!/usr/bin/env python3
"""LFO 2's destination table: core/mod/lfo2_dst.json -> core/mod/rytm_lfo2_dst.h (the C++ the core builds in).

The JSON is the one table (the console, the #LFO2 load, the check before every 0D and the web card read it); this
writes the core's copy of it. --check: exit 1 when the header is not what the JSON gives (the Pi's host tests run it).
"""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "core/mod/lfo2_dst.json"
OUT = ROOT / "core/mod/rytm_lfo2_dst.h"


def check_list(where, rows):
    seen = set()
    for w, n in rows:
        if not isinstance(w, int) or not 1 <= w <= 41 or w in seen:
            raise SystemExit(f"{SRC.name}: {where}: word {w!r} (1..41, once each)")
        if not isinstance(n, str) or not n or len(n) > 7 or not n.isascii() or '"' in n or "\\" in n:
            raise SystemExit(f"{SRC.name}: {where}: name {n!r} for word {w}")
        seen.add(w)


def render(t):
    check_list("fx", t["fx"])
    check_list("unknown", t["unknown"])
    ids = [m["id"] for m in t["machines"]]
    if len(set(ids)) != len(ids) or any(not isinstance(i, int) or not 0 <= i <= 127 for i in ids):
        raise SystemExit(f"{SRC.name}: machine ids {ids}")
    for m in t["machines"]:
        check_list(f"machine {m['id']}", m["dst"])

    def arr(name, rows):
        body = ", ".join(f'{{{w}, "{n}"}}' for w, n in rows)
        return f"constexpr Lf2DstWord {name}[] = {{{body}}};"

    o = ["// core/mod/rytm_lfo2_dst.h - GENERATED from core/mod/lfo2_dst.json by tools/gen_lfo2_dst.py: edit the JSON, then run it.",
         "// LFO 2's destination table (rytm_lfo2.h Lf2DstTable); included by core/mod/rytm_lfo2.cpp only.",
         "//"]
    o += ["// " + a for a in t.get("about", [])]
    o += ["#pragma once", '#include "mod/rytm_lfo2.h"', "", "namespace core {", "namespace mod {", "namespace lf2dst {", ""]
    o.append(arr("kFx", t["fx"]))
    o.append(arr("kUnknown", t["unknown"]))
    for m in t["machines"]:
        name = "kM%d" % m["id"]
        o.append(f"{arr(name, m['dst'])}   // {m.get('name', '')}")
    lists = [f"{{kLf2DstFx, {len(t['fx'])}, kFx}}", f"{{kLf2DstUnknown, {len(t['unknown'])}, kUnknown}}"]
    lists += [f"{{{m['id']}, {len(m['dst'])}, kM{m['id']}}}" for m in t["machines"]]
    o.append("constexpr Lf2DstList kLists[] = {" + ",\n                                   ".join(lists) + "};")
    o.append(f"constexpr Lf2DstTable kTable = {{kLists, {len(lists)}, {'true' if t.get('provisional') else 'false'}}};")
    o += ["", "}  // namespace lf2dst", "}  // namespace mod", "}  // namespace core", ""]
    return "\n".join(o)


def main():
    text = render(json.loads(SRC.read_text()))
    if "--check" in sys.argv[1:]:
        if not OUT.exists() or OUT.read_text() != text:
            print(f"gen_lfo2_dst: {OUT.relative_to(ROOT)} is not what {SRC.relative_to(ROOT)} gives: run tools/gen_lfo2_dst.py")
            return 1
        print("gen_lfo2_dst: ok")
        return 0
    OUT.write_text(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
