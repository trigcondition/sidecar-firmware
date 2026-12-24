import { describe, expect, it } from "vitest";
import { offloadHint, sampleCan,builtinText, engineText, fxReason, defaultLine, noticeText, keptTracks, modeLine, modeView, needsFxOffload, needsText, rytmText, samplesLine, samplesNote, toggleKept, tracksLine } from "./scmode";

const st = (m: Record<string, unknown>) => ({ scmode: m });

describe("scmode (the project's offload switches)", () => {
  it("is absent on a build without the member", () => {
    expect(modeView(null)).toBeNull();
    expect(modeView({})).toBeNull();
  });
  it("reads the two switches, the kept tracks, the default and the Rytm's answer", () => {
    const v = modeView(st({ samples: true, fx: false, tracks: 5, default: { samples: false, fx: true }, locked: false, extras: false, rytm: { want: 1, can: 0, excl: 5, on: 0, state: "needs build" } }));
    expect(v).toEqual({ fxOk: true, samples: true, fx: false, tracks: 5, defSamples: false, defFx: true, defExplicit: true, notice: false, locked: false, extras: false, want: 1, can: 0, on: 0, state: "needs build", fxCan: false, fxState: "", rs: null });
  });
  it("reads a member without the optional parts as everything off", () => {
    expect(modeView(st({}))).toEqual({ fxOk: true, samples: false, fx: false, tracks: 0, defSamples: false, defFx: false, defExplicit: true, notice: false, locked: false, extras: false, want: 0, can: 0, on: 0, state: "off", fxCan: false, fxState: "", rs: null });
  });
  it("reads the Rytm sample store's progress (only while it runs) and words it", () => {
    const rs = { active: true, done: 37, total: 112, held: 30, toolong: 0, failed: 0, pct: 33, pulling: true, paused: false, why: "" };
    const v = modeView(st({ samples: true, rsamples: rs }))!;
    expect(v.rs).toEqual(rs);
    expect(samplesLine(v)).toBe("RYTM SAMPLES 37 / 112");
    expect(samplesNote(v)).toBe("33%");
    expect(samplesNote({ ...v, rs: { ...rs, paused: true, why: "PLAYING", pulling: false } })).toBe("PAUSED: PLAYING");
    expect(samplesNote({ ...v, rs: { ...rs, pulling: false, toolong: 2 } })).toBe("2 samples over 87 s stay on the Rytm.");
    expect(samplesNote({ ...v, rs: { ...rs, pulling: false } })).toBe("");
    expect(samplesNote({ ...v, rs: { ...rs, pulling: false, failed: 1 } })).toBe("1 sample could not be imported.");
    expect(samplesNote({ ...v, rs: { ...rs, pulling: false, failed: 2, toolong: 1 } })).toBe("2 samples could not be imported.");
    expect(modeView(st({ samples: true, rsamples: { ...rs, active: false } }))!.rs).toBeNull();   // not running: no line
    expect(samplesLine(modeView(st({ samples: true }))!)).toBe("");
  });
  it("reads the default in force (the built-in one: FX offload) and the project's unanswered notice", () => {
    const v = modeView(st({ fx: true, default: { samples: false, fx: true, explicit: false }, notice: true }))!;
    expect(v.defFx && !v.defExplicit && v.notice).toBe(true);
    expect(defaultLine(true, v.defFx)).toBe("scmode=default:on");   // ticking the sample default keeps FX offload on
    expect(builtinText(v)).toContain("built-in");
    expect(builtinText({ ...v, defExplicit: true })).toBe("");
    expect(noticeText(v)).toContain("PROJECT page");
    expect(noticeText(v)).toContain("FX engine: Sidecar");   // (the table's words, fxwords.ts)
    expect(builtinText(v)).toContain("FX engine: Sidecar");
    expect(noticeText({ ...v, notice: false })).toBe("");
  });
  it("names the console lines", () => {
    expect(modeLine(false, false)).toBe("scmode=off");
    expect(modeLine(true, false)).toBe("scmode=samples");
    expect(modeLine(false, true)).toBe("scmode=fx");
    expect(modeLine(true, true)).toBe("scmode=on");
    expect(defaultLine(true, true)).toBe("scmode=default:on");
    expect(defaultLine(false, false)).toBe("scmode=default:off");
    expect(tracksLine(0xa5)).toBe("scmode=tracks:0x0A5");
    expect(tracksLine(0)).toBe("scmode=tracks:0x000");
  });
  it("reads and flips the tracks kept on the Rytm (12 bits, track 1 is bit 0)", () => {
    expect(keptTracks(0x005)).toEqual([true, false, true, false, false, false, false, false, false, false, false, false]);
    expect(toggleKept(0, 11)).toBe(0x800);
    expect(toggleKept(0x800, 11)).toBe(0);
    expect(toggleKept(0x001, 2)).toBe(0x005);
  });
  it("says a switch needs a newer Rytm build until the Rytm's hello has the bit", () => {
    const base = modeView(st({ samples: true, fx: true, rytm: { want: 3, can: 0, on: 0, state: "needs build" } }))!;
    expect(needsText(base, "samples")).toBe("Not available yet.");   // (no Rytm mod has the sample bit in 0.6.0)
    expect(needsText(base, "fx")).toBe("Needs a newer Rytm build.");
    expect(needsText({ ...base, can: 1 }, "samples")).toBe("");
    expect(needsText({ ...base, can: 1 }, "fx")).toBe("Needs a newer Rytm build.");
    expect(needsText({ ...base, can: 1, fxCan: true }, "fx")).toBe("");   // the Pi's own word: the gate, the stock pair, usb
    expect(modeView(st({ fxCan: true, rytm: { can: 0 } }))!.fxCan).toBe(true);
    expect(needsText({ ...base, samples: false, fx: false }, "fx")).toBe("Needs a newer Rytm build.");   // the same words with a switch off, as the page
    expect(needsText({ ...base, can: 3, fxCan: true }, "fx")).toBe("");
  });
  it("reads fxOk (true when the member says nothing) and gives the reason while the Rytm plays", () => {
    expect(modeView(st({ fxOk: false }))!.fxOk).toBe(false);
    expect(modeView(st({}))!.fxOk).toBe(true);
    expect(fxReason({ ...modeView(st({ fxOk: false }))! })).toBe("Stop the Rytm to change the FX engine.");
    expect(fxReason(modeView(st({}))!)).toBe("");
  });
  it("says what the Rytm does, in words", () => {
    const base = { fxCan: true, fxState: "", fxOk: true, samples: true, fx: true, tracks: 0, defSamples: false, defFx: false, defExplicit: true, notice: false, locked: false, extras: false, want: 3, can: 3, on: 0, rs: null };
    expect(rytmText({ ...base, samples: false, fx: false, want: 0, state: "off" })).toBe("Off: the Rytm plays its own samples and send FX.");
    expect(rytmText({ ...base, state: "no link" })).toMatch(/not connected/);
    expect(rytmText({ ...base, fxCan: false, state: "needs build" })).toMatch(/newer Rytm build/);   // (the FX engine: a real build to get)
    expect(rytmText({ ...base, state: "needs build" })).toBe("Sample offload is not available yet. Nothing changes.");   // (samples: never "a newer build")
    expect(rytmText({ ...base, fx: false, fxCan: false, state: "needs build" })).not.toMatch(/newer/);
    expect(offloadHint({ ...base, state: "off", can: 0 })).not.toMatch(/samples/);
    expect(offloadHint({ ...base, state: "off", can: 1 })).toMatch(/samples/);
    expect(sampleCan({ ...base, state: "off", can: 2 })).toBe(false);
    expect(rytmText({ ...base, state: "asking" })).toMatch(/Asking/);
    expect(rytmText({ ...base, state: "refused" })).toMatch(/Rytm update/);
    expect(rytmText({ ...base, fx: false, want: 1, on: 1, state: "on" })).toBe("On: the Sidecar plays this project's samples.");
    expect(rytmText({ ...base, samples: false, want: 2, on: 2, state: "on" })).toBe("On: the Sidecar plays the Rytm's delay and reverb.");
    expect(rytmText({ ...base, on: 3, state: "on" })).toBe("On: the Sidecar plays this project's samples and the Rytm's delay and reverb.");
  });
  it("says the FX engine in force: the Sidecar only once the Rytm stopped its own FX for it (scmode.extras)", () => {
    expect(engineText(modeView(st({ fx: true, extras: true }))!)).toBe("FX engine: Sidecar");
    expect(engineText(modeView(st({ fx: true, extras: false }))!)).toBe("FX engine: Rytm");
    expect(engineText(modeView(st({ fx: false, extras: false }))!)).toBe("FX engine: Rytm");
  });
  it("gates a control that needs FX OFFLOAD on /status scmode.extras (X5: FX OFFLOAD on and the Rytm confirmed)", () => {
    expect(needsFxOffload(null)).toBe("Needs FX engine: Sidecar.");
    expect(needsFxOffload(modeView(st({ fx: true, extras: false })))).toBe("Needs FX engine: Sidecar.");
    expect(needsFxOffload(modeView(st({ fx: false, samples: true, extras: false })))).toBe("Needs FX engine: Sidecar.");
    expect(needsFxOffload(modeView(st({ fx: true, extras: true })))).toBe("");
  });
});
