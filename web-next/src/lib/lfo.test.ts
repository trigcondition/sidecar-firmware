// web-next/src/lib/lfo.test.ts - 0.6.0, own track and LINK: the lists filter by the device's masks, the box's state and
// command (the pure parts are web/lfo.js's: node web/lfo.test.mjs has the tables; core/tests/test_lfo26.cpp the rule)
import { describe, expect, it } from "vitest";
import { LFO_LINK_LABEL, LFO_TARGETS, LFO_TRACKS, lfoCmd, lfoHasLink, lfoLink, lfoLinkChange, lfoLinkHolder, lfoTargets, lfoTitle, type Lfos, type LfoState } from "./lfo";

const one = (tgt = "OFF"): LfoState => ({ tgt, par: 0, pn: "", np: 0, wav: 0, rate: 64, rn: "", sync: 0, trig: 0, dep: 32, base: 64, des: "", ph: 0 });
const mask = (...names: string[]) => names.reduce((m, n) => m | (1n << BigInt(LFO_TARGETS.indexOf(n))), 1n).toString(16);
const all = ((1n << BigInt(LFO_TARGETS.indexOf("RT1"))) - 1n).toString(16);
function state(): Lfos {
  const tm = LFO_TRACKS.map((_, t) => (t === 12 ? mask("FX1", "FX2", "B1", "B2", "B3", "M1", "M2", "MFX") : mask("V8", "I8", "O8", `S${t + 1}`, "X8")));
  tm[2] = all;
  const l = Array.from({ length: 26 }, () => one());
  l[4] = one("FX1");
  return { n: 26, pt: 1, kit: 1, lnk: "0010000000000", tm, lh: LFO_TRACKS.map((_, t) => (t === 2 ? "LFO 1 ON FX1: LINK STAYS ON" : "")), l };
}

describe("lfo: own track and LINK", () => {
  it("lists a track's own targets while its LINK is off", () => {
    const s = state();
    expect(lfoTargets(7, 1, s)).toEqual(["OFF", "V8", "I8", "O8", "S4", "X8"]);
    expect(lfoTargets(8, 1, s)).toEqual(lfoTargets(7, 1, s));
    expect(lfoTargets(26, 1, s)).toEqual(["OFF", "FX1", "FX2", "B1", "B2", "B3", "M1", "M2", "MFX"]);
  });
  it("lists every Sidecar target once the track's LINK is on", () => {
    const s = state();
    expect(lfoTargets(5, 1, s)).toEqual(lfoTargets(5, 1));
    expect(lfoTargets(6, 1, s)).toContain("FX2");
    expect(lfoTargets(6, 1, s).some((t) => /^RT|^RFX/.test(t))).toBe(false);
  });
  it("falls back to the whole list for a device without the masks, and for the Mini", () => {
    const s = state();
    expect(lfoTargets(1, 1, { n: 26, pt: 1, kit: 1, l: s.l })).toEqual(lfoTargets(1, 1));
    expect(lfoTargets(1, 0, { n: 4, kit: 1, l: s.l.slice(0, 4) })).toEqual(lfoTargets(1, 0));
    expect(lfoHasLink({ n: 26, pt: 1, kit: 1, l: s.l })).toBe(false);
  });
  it("knows the box's state, why it is locked, and its command", () => {
    const s = state();
    expect(lfoHasLink(s)).toBe(true);
    expect([lfoLink(s, 2), lfoLink(s, 3), lfoLink(undefined, 2)]).toEqual([true, false, false]);
    expect([lfoLinkHolder(s, 2), lfoLinkHolder(s, 3)]).toEqual(["LFO 1 ON FX1: LINK STAYS ON", ""]);
    expect([lfoCmd.link(2, true), lfoCmd.link(12, false)]).toEqual(["lfo=T3:link:1", "lfo=FX:link:0"]);
    expect(LFO_LINK_LABEL).toBe("Link to all tracks");
  });
  it("sets FADE with its own key (0.6.0: < 0 in, > 0 out, 0 off)", () => {
    expect([lfoCmd.set(3, "fade", -12), lfoCmd.set(26, "fade", 63), lfoCmd.set(1, "fade", 0)]).toEqual(["lfo=3:fade:-12", "lfo=26:fade:63", "lfo=1:fade:0"]);
  });
  it("names the two LFOs of a track 1 and 2", () => {
    expect([lfoTitle(5, 1), lfoTitle(6, 1), lfoTitle(26, 1)]).toEqual(["T3 LFO 1", "T3 LFO 2", "FX LFO 2"]);
  });
  it("puts the link box back to the device's state after a click: a refused or raced toggle never shows what the device does not have", () => {
    const on = { checked: true };   // clicked on while the device's LINK is off: the command, then the box shows off until /status says on
    expect(lfoLinkChange(on, 3, false)).toBe("lfo=T4:link:1");
    expect(on.checked).toBe(false);
    const off = { checked: false }; // clicked off while it is on (refused while an LFO holds it): back to on
    expect(lfoLinkChange(off, 2, true)).toBe("lfo=T3:link:0");
    expect(off.checked).toBe(true);
  });
});
