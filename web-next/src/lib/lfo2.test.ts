// web-next/src/lib/lfo2.test.ts - LFO 2's card (lib/lfo2.ts): the destination lists, the values, the console's lines and
// the state in words (the device's side: core/tests/test_rytm_lfo2.cpp)
import { describe, expect, it } from "vitest";
import { LFO2_DST, LFO2_DST_OFF, LFO2_MULS, LFO2_WAVES, lfo2Active, lfo2ActiveText, lfo2Cmd, lfo2Destinations, lfo2On, lfo2Saved, lfo2State, lfo2Track, lfo2Values, type Lfo2, type Lfo2DstTable } from "./lfo2";

function state(): Lfo2 {
  const t = Array.from({ length: 13 }, () => [4, 0, 0, LFO2_DST_OFF, 48, 0, 0, 0]);
  t[2] = [6, 1, 0, 10, 32, 0, 0, 24];
  const mach = Array.from({ length: 12 }, () => -1);
  mach[2] = 9;   // CH CLASSIC: LEV TUN DEC COL, words 13..16 empty
  return { cap: 1, kit: 3, lk: 0, gate: 1, st: { known: 1, fl: 1 | 4 | 8 | 16, run: 1 << 2, why: 0 }, refused: 0, t, mach };
}

describe("lfo2", () => {
  it("names the tracks as the console does", () => {
    expect([lfo2Track(0), lfo2Track(11), lfo2Track(12)]).toEqual(["T1", "T12", "FX"]);
  });
  it("lists a sound track's destinations from the table: OFF, its machine's words (empty slots left out), then 17..41", () => {
    const d = lfo2Destinations(state(), 2);
    expect(d[0]).toEqual({ v: 127, name: "OFF" });
    expect(d.slice(1, 5)).toEqual([{ v: 9, name: "LEV" }, { v: 10, name: "TUN" }, { v: 11, name: "DEC" }, { v: 12, name: "COL" }]);
    expect(d.find((x) => x.v === 17)?.name).toBe("TUN");
    expect(d.find((x) => x.v === 30)?.name).toBe("FRQ");
    expect(d[d.length - 1]).toEqual({ v: 41, name: "REV" });
    expect(d.some((x) => x.v >= 13 && x.v <= 16)).toBe(false);
    expect(d.every((x) => x.v === 127 || (x.v >= 9 && x.v <= 41))).toBe(true);
    // an unknown machine: the unknown list (P1..P8)
    expect(lfo2Destinations(null, 0).slice(1, 3).map((x) => x.name)).toEqual(["P1", "P2"]);
  });
  it("holds the stock LFO page's lists (measured, OS 1.74)", () => {
    expect(LFO2_DST.provisional).toBe(false);
    const all = [LFO2_DST.fx, LFO2_DST.unknown, ...LFO2_DST.machines.map((m) => m.dst)];
    for (const l of all) expect(l.some(([w]) => w <= 8)).toBe(false);   // 0, 4 (LFO 1's DST), LFO 1's settings
    expect(LFO2_DST.fx.some(([w]) => [18, 26, 29, 38, 39, 40, 41].includes(w))).toBe(false);
    expect(LFO2_DST.machines).toHaveLength(52);   // 0..52 but 34 (in no track's machine list)
    const bt = LFO2_DST.machines.find((m) => m.id === 7)?.dst.map(([w]) => w) ?? [];
    expect(bt.includes(12) || bt.includes(16) || bt.includes(32)).toBe(false);   // BT CLASSIC: no 12, 16; FTYP nowhere
    expect(LFO2_DST.machines.find((m) => m.id === 27)?.dst.some(([w]) => w <= 16)).toBe(false);   // DISABLE: no synth words
  });
  it("lists the FX track's own words, and keeps a stored one outside the list", () => {
    const d = lfo2Destinations(state(), 12);
    expect(d.slice(0, 3).map((x) => x.name)).toEqual(["OFF", "TIM", "X"]);
    expect(d.some((x) => x.name === "")).toBe(false);
    expect(lfo2Destinations(state(), 2, 14).slice(-1)[0]).toEqual({ v: 14, name: "W14" });
  });
  it("follows the table it is given", () => {
    const tab: Lfo2DstTable = { provisional: false, fx: [[9, "AAA"]], unknown: [[17, "ZZZ"]], machines: [{ id: 7, name: "T", dst: [[20, "BBB"]] }] };
    const s = { ...state(), mach: [7, 3, ...Array.from({ length: 10 }, () => -1)] };
    expect(lfo2Destinations(s, 0, undefined, tab)).toEqual([{ v: 127, name: "OFF" }, { v: 20, name: "BBB" }]);
    expect(lfo2Destinations(s, 1, undefined, tab)).toEqual([{ v: 127, name: "OFF" }, { v: 17, name: "ZZZ" }]);
    expect(lfo2Destinations(s, 12, undefined, tab)).toEqual([{ v: 127, name: "OFF" }, { v: 9, name: "AAA" }]);
  });
  it("says where the settings are kept", () => {
    expect(lfo2Saved(state())).toMatch(/^Saved with kit 3\./);
    expect(lfo2Saved({ ...state(), kit: 0 })).toMatch(/not named its kit/);
    expect(lfo2Saved({ ...state(), lk: 1 })).toMatch(/not saved/);
    expect(lfo2Saved(null)).toBe("");
  });
  it("reads a track's values, and the defaults without a state", () => {
    expect(lfo2Values(state(), 2)).toEqual({ mul: 6, wav: 1, mod: 0, dst: 10, spd: 32, fad: 0, sph: 0, dep: 24 });
    expect(lfo2Values(undefined, 0).dst).toBe(127);
    expect(lfo2Values(undefined, 0)).toEqual({ mul: 4, wav: 0, mod: 0, dst: 127, spd: 48, fad: 0, sph: 0, dep: 0 });   // the Rytm page's: x16
    expect([lfo2On(state(), 2), lfo2On(state(), 3)]).toEqual([true, false]);
    expect([LFO2_WAVES.length, LFO2_MULS.length]).toEqual([7, 24]);
  });
  it("makes the console's lines", () => {
    expect(lfo2Cmd.set(2, "dst", 10)).toBe("lf2=T3:dst:10");
    expect(lfo2Cmd.set(12, "spd", -12.4)).toBe("lf2=FX:spd:-12");
    expect(lfo2Cmd.off(0)).toBe("lf2=T1:off");
  });
  it("says what the Rytm does", () => {
    const s = state();
    expect(lfo2State(s, 2)).toBe("Running on the Rytm.");
    expect(lfo2State(s, 3)).toBe("Off on this track.");
    expect(lfo2State({ ...s, st: { ...s.st, fl: 1 | 4, run: 0 } }, 2)).toMatch(/^Waiting for FX engine: Sidecar/);
    expect(lfo2State({ ...s, st: { known: 1, fl: 2, run: 0, why: 1 } }, 2)).toMatch(/refused/);
    expect(lfo2State({ ...s, cap: 0 }, 2)).toBe("This Rytm build has no LFO 2.");
    expect(lfo2State(null, 2)).toBe("");
  });
  it("names the kit's rows on: /status act, or worked out from t on an older Pi", () => {
    const l = state();
    expect(lfo2Active(l)).toEqual([{ t: 2, dst: "TUN" }]);   // (CH CLASSIC's word 10)
    l.t[12] = [4, 0, 0, 36, 48, 0, 0, 0];
    expect(lfo2Active(l)).toEqual([{ t: 2, dst: "TUN" }, { t: 12, dst: "MIX" }]);
    l.act = [[0, "VOL"], [12, "MIX"]];   // the Pi's own list wins
    expect(lfo2Active(l)).toEqual([{ t: 0, dst: "VOL" }, { t: 12, dst: "MIX" }]);
    expect(lfo2Active(null)).toEqual([]);
  });
  it("says the rows on for the FX OFFLOAD and LFO 2 cards", () => {
    const l = { ...state(), act: [[0, "VOL"], [12, "MIX"]] as [number, string][] };
    expect(lfo2ActiveText(l, true)).toBe("LFO 2 active on T1 (VOL), FX (MIX)");
    expect(lfo2ActiveText(l, false)).toBe("LFO 2 rows saved, they run only with FX engine: Sidecar");
    expect(lfo2ActiveText({ ...l, act: [] }, true)).toBe("");
    expect(lfo2ActiveText({ ...l, act: [] }, false)).toBe("");
    expect(lfo2ActiveText(undefined, true)).toBe("");
    // no LFO 2 on the Rytm, or no link (cap 0): never "active"
    expect(lfo2ActiveText({ ...l, cap: 0 }, true)).toBe("LFO 2 rows saved, not running: this Rytm has no LFO 2 or is not linked");
    expect(lfo2ActiveText({ ...l, cap: 0 }, false)).toBe("LFO 2 rows saved, not running: this Rytm has no LFO 2 or is not linked");
    expect(lfo2ActiveText({ ...l, cap: 0, act: [] }, true)).toBe("");
  });
});
