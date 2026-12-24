// web-next/src/lib/mix.test.ts
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { EQ_FLAT, SC_CHAINS, SC_CHAINS_SHOWN, SC_SOURCES, eqDb, eqPath, eqText, insertText, mixCmd, mixerOrder, monLease, pumpPath, scText, sidechains, slotTypes, stripIndex, strips, typeBlocked, typeOutcome } from "./mix";

const status = {
  machines: ["plaits", "juno", "daisy", "dsps", "fm", "dd", "daisy", "plaits"],
  fx: [{ type: "RINGS", post: 1, send: [] }, { type: "CLOUD", post: 0, send: [] }],
  ins: {
    kit: 1,
    route3: 0,
    c: [
      { n: "V1", s: [{ t: "FILTER", p: [80, 20, 0, 0], l: [80, 20, 0, 0] }, { t: "OFF", p: [0, 0, 0, 0], l: [0, 0, 0, 0] }], peq: [0, 0, 80, 64], send: [10, 0, 0] },
      ...Array.from({ length: 10 }, (_, i) => ({ n: `X${i}`, s: [], peq: [0, 0, 64, 64], ...(i < 7 ? { send: [0, 0, 0] } : {}) })),
    ],
    out: Array.from({ length: 8 }, () => ({ route: "trk", lev: 100, pan: 64, wid: 64, dec: 0, open: 0 })),
    mfx: { byp: 0, src: "ret", lev: 100, trim: 0, gr: 0, s: [{ t: "COMP", p: [1, 2, 3, 4], l: ["THR", "RAT", "SPD", "GAIN"], v: ["1", "2", "3", "4"], mix: 127, pair: 0 }], peq: [0, 0, 64, 64] },
  },
};

describe("mixer order", () => {
  // each voice with its own level and out level, so a mapping slip shows
  const st = { ...status, ins: { ...status.ins, out: Array.from({ length: 8 }, (_, i) => ({ route: "trk", lev: 10 + i, pan: 64, wid: 64 })) } };
  const lv = [0.1, 0.2, 0.3, 0.4, 0.5, 0.6, 0.7, 0.8, null, null, null, 0.9];
  const all = strips(st, lv);
  const shown = mixerOrder(all);

  it("lists the voices in the Rytm's track order, then the buses and the master", () => {
    expect(shown.map((x) => x.track ?? x.id)).toEqual(["BD", "SD", "RS/CP", "BT", "LT", "MT/HT", "CH/OH", "CY/CB", "B1", "B2", "B3", "M"]);
    expect(shown.slice(0, 8).map((x) => x.id)).toEqual(["V1", "V3", "V8", "V2", "V4", "V6", "V5", "V7"]);
    expect(shown.slice(8).map((x) => x.id)).toEqual(["B1", "B2", "B3", "M"]);
  });
  it("keeps each strip's own id, machine, level, fader and command", () => {
    for (const s of shown.slice(0, 8)) {
      const v = +s.id.slice(1) - 1;
      expect(stripIndex(s)).toBe(v);
      expect(s.chain).toBe(v);
      expect(s.machine).toBe(status.machines[v].toUpperCase());
      expect(s.level).toBe(lv[v]);
      expect(all[stripIndex(s)].out?.lev).toBe(10 + v);
      expect(mixCmd.out(all[stripIndex(s)], "lev", 50)).toBe(`out=V${v + 1}:lev:50`);
    }
    expect(stripIndex(shown[11])).toBe(11);
    expect(stripIndex(shown[10])).toBe(10);
  });
  it("the third strip is RS/CP = V8: its selection, level and command are V8's", () => {
    const third = shown[2];
    expect(third.track).toBe("RS/CP");
    expect(third.machine).toBe("PLAITS");
    expect(third.id).toBe("V8");
    expect(stripIndex(third)).toBe(7);
    expect(third.level).toBe(0.8);
    expect(all[stripIndex(third)]).toBe(third);   // the selection (sel = stripIndex) opens this strip's detail
    expect(mixCmd.out(all[stripIndex(third)], "lev", 99)).toBe("out=V8:lev:99");
    expect(mixCmd.eq(third, 2, 70)).toBe("ins=V8:eq:low:70");
    expect(mixCmd.scMode(third.id, "PUMP")).toBe("ins=V8:sc:mode:pump");
  });
  it("the sidechain's chain list is in that order too, indexed as before", () => {
    expect(SC_CHAINS_SHOWN).toEqual(["V1", "V3", "V8", "V2", "V4", "V6", "V5", "V7", "B1", "B2", "B3", "M1", "M2"]);
    expect([...SC_CHAINS_SHOWN].sort()).toEqual([...SC_CHAINS].sort());
    expect(SC_CHAINS[0]).toBe("V1");
    const src = SC_SOURCES[2].items;
    expect(src.map((x) => x.text).slice(0, 3)).toEqual(["Voice BD", "Voice SD", "Voice RS/CP"]);
    expect(src[2].value).toBe("V8");
  });
});

describe("mix", () => {
  it("builds the 12 strips", () => {
    const s = strips(status, [0.5, ...Array(7).fill(0), null, null, null, 0.8]);
    expect(s.map((x) => x.id)).toEqual(["V1", "V2", "V3", "V4", "V5", "V6", "V7", "V8", "B1", "B2", "B3", "M"]);
    expect(s[0].name).toBe("BD PLAITS");
    // every voice strip: the voice's tracks (core/voice_name.h, kTrackVoice) beside that voice's own machine
    expect(s.slice(0, 8).map((x) => x.name)).toEqual(["BD PLAITS", "BT JUNO", "SD DAISY", "LT DSPS", "CH/OH FM", "MT/HT DD", "CY/CB DAISY", "RS/CP PLAITS"]);
    expect(s[8].name).toBe("Send 1 · RINGS");
    expect(s[10].name).toBe("FX bus");
    expect(s[0].sends).toEqual([10, 0, 0]);
    expect(s[0].out?.lev).toBe(100);
    expect(s[0].level).toBe(0.5);
    expect(s[8].level).toBeNull();
    expect(s[11].slots[0].t).toBe("COMP");
    expect(insertText(s[0])).toBe("FILTER");
    expect(insertText(s[1])).toBe("—");
    expect(s[8].bw).toBeUndefined(); // an engine without BASE / WIDTH: no knobs for it
  });

  it("reads a send FX return's BASE / WIDTH (B1 / B2 only)", () => {
    const st = JSON.parse(JSON.stringify(status));
    st.ins.c[8].bw = [40, 30];
    st.ins.c[9].bw = [0, 127];
    st.ins.c[0].bw = [1, 2]; // (never on a voice)
    const s = strips(st, null);
    expect(s[8].bw).toEqual([40, 30]);
    expect(s[9].bw).toEqual([0, 127]);
    expect(s[0].bw).toBeUndefined();
    expect(s[10].bw).toBeUndefined();
  });

  it("survives a status without ins (an older build)", () => {
    const s = strips({ machines: [] }, null);
    expect(s).toHaveLength(12);
    expect(s[0].peq).toEqual(EQ_FLAT);
  });

  it("draws the post EQ", () => {
    expect(eqDb(1000, EQ_FLAT)).toBeCloseTo(0, 5);
    expect(eqDb(40, [0, 0, 128, 64])).toBeGreaterThan(14); // a full low shelf
    expect(eqDb(20000, [0, 0, 64, 0])).toBeLessThan(-14); // a cut high shelf
    expect(eqDb(25, [64, 0, 64, 64])).toBeLessThan(-20); // the HPF at ~640 Hz takes 25 Hz off
    expect(eqDb(20000, [0, 64, 64, 64])).toBeLessThan(-20);
    const p = eqPath(EQ_FLAT, 60, 24);
    expect(p.startsWith("M0.0 12.0")).toBe(true);
    expect(eqText(EQ_FLAT)).toBe("flat");
    expect(eqText([64, 0, 96, 64])).toMatch(/^high-pass \d+ Hz, low shelf \+7.5 dB$/);
  });

  it("builds the command lines", () => {
    const [v1, , , , , , , , b1, , , m] = strips(status, null);
    expect(mixCmd.type(v1, 1, "COMP")).toBe("ins=V1:B:type:COMP");
    expect(mixCmd.param(v1, 0, 2, 200)).toBe("ins=V1:A:p3:127");
    expect(mixCmd.eq(v1, 0, 40)).toBe("ins=V1:eq:hpf:40");
    expect(mixCmd.eq(b1, 1, 90)).toBe("ins=B1:eq:lpf:90");
    expect(mixCmd.eq(m, 2, 70)).toBe("mfx=eq:low:70");
    expect(mixCmd.eqOff(v1)).toBe("ins=V1:eq:off");
    expect(mixCmd.bw(b1, 0, 40)).toBe("ins=B1:eq:base:40");
    expect(mixCmd.bw(b1, 1, 200)).toBe("ins=B1:eq:width:127");
    expect(mixCmd.send(v1, 2, 64)).toBe("ins=V1:send:3:64");
    expect(mixCmd.out(v1, "lev", 90)).toBe("out=V1:lev:90");
    expect(mixCmd.route(v1, "post")).toBe("out=V1:post");
    expect(mixCmd.type(m, 0, "RINGS")).toBe("mfx=1:type:RINGS");
    expect(mixCmd.param(m, 3, 0, 5)).toBe("mfx=4:p1:5");
    expect(mixCmd.mfxTrim(-30)).toBe("mfx=trim:-24");
  });

  it("offers the send TYPEs on a bus and the master, never a voice; blocks them while the room is full", () => {
    const st = JSON.parse(JSON.stringify(status));
    st.ins.c[10] = { n: "B3", s: [{ t: "RINGS", p: [50, 0, 80, 60], l: [50, 0, 80, 60], mix: 77, n4: ["NOTE", "STRC", "BRIT", "DAMP"] }, { t: "OFF", p: [0, 0, 0, 0], l: [0, 0, 0, 0] }], peq: [0, 0, 64, 64] };
    st.ins.mfx.fxcap = 4;
    st.ins.mfx.fxused = 4;
    const s = strips(st, null);
    const [v1, b3, m] = [s[0], s[10], s[11]];
    expect(slotTypes(v1)).not.toContain("RINGS");
    expect(slotTypes(b3)).toContain("RINGS");
    expect(slotTypes(b3)).not.toContain("AMP");
    expect(slotTypes(m)).toContain("AMP");
    expect(b3.room).toEqual({ used: 4, cap: 4 });
    expect(typeBlocked(b3, 1, "CLOUD")).toBe(true); // full, B holds none
    expect(typeBlocked(b3, 0, "CLOUD")).toBe(false); // A holds one: a change keeps its room
    expect(typeBlocked(b3, 1, "COMP")).toBe(false);
    expect(mixCmd.mix(b3, 0, 90)).toBe("ins=B3:A:mix:90");
    expect(mixCmd.mix(m, 2, 300)).toBe("mfx=3:mix:127");
    st.ins.mfx.fxused = 3;
    expect(typeBlocked(strips(st, null)[10], 1, "CLOUD")).toBe(false);
    expect(typeBlocked(strips(status, null)[10], 1, "CLOUD")).toBe(false); // an older build: no room reported
    // a TYPE sent while the room had space, then another page took the last one: the refusal, as the console words it
    const full = strips({ ...st, ins: { ...st.ins, mfx: { ...st.ins.mfx, fxused: 4 } } }, null)[10];
    expect(typeOutcome(full, 1, "CLOUD")).toEqual({ refused: "CLOUD: 4 send FX inserts at most, the master and the buses together (4 in use)" });
    expect(typeOutcome(full, 0, "RINGS")).toBe("taken");
    expect(typeOutcome(strips(st, null)[10], 1, "CLOUD")).toBe("wait"); // room left: not applied yet
    expect(typeOutcome(full, 1, "COMP")).toBe("wait"); // not a send TYPE: no room to refuse it for
  });
});

describe("sidechain (0.5.0)", () => {
  const sc = [
    { m: "PUMP", s: "BD", p: [90, 0, 20, 60, 40, 50], l: [90, 0, 20, 60, 40, 50], n: ["DPTH", "ATT", "HOLD", "REL", "SHAP", "THR"], st: "NO STEMS" },
    ...Array.from({ length: 10 }, () => ({ m: "OFF" })),
    { m: "DUCK", s: "AINLR", p: [50, 70, 10, 50, 99, 0], l: [50, 70, 10, 50, 99, 0], n: ["THR", "RAT", "ATT", "REL", "KBAS", "KWID"], st: "OK", mon: 1 },
    { m: "OFF" },
  ];
  it("reads the 13 stages, and an older build as unsupported", () => {
    const r = sidechains({ ins: { sc } });
    expect(r.supported).toBe(true);
    expect(r.list.map((x) => x.id)).toEqual(SC_CHAINS);
    expect(r.list).toHaveLength(13);
    expect(r.list[0]).toMatchObject({ mode: "PUMP", src: "BD", status: "NO STEMS" });
    expect(r.list[1].mode).toBe("OFF");
    expect(r.list[11]).toMatchObject({ id: "M1", mode: "DUCK", src: "AINLR" });
    expect(r.list[11].p).toEqual([50, 70, 10, 50, 99, 0]);
    expect(r.list[11].mon).toBe(true);
    expect(r.list[0].mon).toBe(false);
    const old = sidechains({ ins: {} });
    expect(old.supported).toBe(false);
    expect(old.list.every((x) => x.mode === "OFF")).toBe(true);
    expect(sidechains(null).supported).toBe(false);
  });
  it("words the knobs as the Rytm's page does", () => {
    expect(scText("PUMP", 0, 127)).toBe("100%");
    expect(scText("PUMP", 1, 0)).toBe("instant");
    expect(scText("PUMP", 3, 127)).toBe("1.50 s");
    expect(scText("PUMP", 4, 64)).toBe("linear");
    expect(scText("PUMP", 4, 20)).toBe("-44");
    expect(scText("PUMP", 5, 127)).toBe("0 dB");
    expect(scText("DUCK", 0, 127)).toBe("-40 dB");
    expect(scText("DUCK", 1, 0)).toBe("1.0:1");
    expect(scText("DUCK", 4, 0)).toBe("off");
    expect(scText("DUCK", 4, 1)).toBe("20 Hz");
    expect(scText("DUCK", 4, 127)).toBe("19.6 kHz");
    expect(scText("DUCK", 4, 73)).toBe("1.0 kHz");
    expect(scText("DUCK", 5, 0)).toBe("off");
    expect(scText("DUCK", 5, 1)).toBe("0.5 oct");
    expect(scText("DUCK", 5, 127)).toBe("9.9 oct");
  });
  it("sends the console lines", () => {
    expect(mixCmd.scMode("V3", "PUMP")).toBe("ins=V3:sc:mode:pump");
    expect(mixCmd.scMode("M2", "OFF")).toBe("ins=M2:sc:mode:off");
    expect(mixCmd.scSrc("B1", "AINLR")).toBe("ins=B1:sc:src:ainlr");
    expect(mixCmd.scParam("V1", 5, 300)).toBe("ins=V1:sc:p6:127");
    expect(mixCmd.scParam("V1", 0, -4)).toBe("ins=V1:sc:p1:0");
    expect(mixCmd.scMon("V2", true)).toBe("ins=V2:sc:mon:on");
    expect(mixCmd.scMon("M1", false)).toBe("ins=M1:sc:mon:off");
  });
  it("draws the pump envelope: full gain, down by the depth, back", () => {
    const d = pumpPath([127, 0, 20, 60, 64, 50], 360, 90);
    const ys = [...d.matchAll(/[ML]([\d.]+) ([\d.]+)/g)].map((m) => Number(m[2]));
    expect(ys[0]).toBe(1); // unity at the top
    expect(Math.max(...ys)).toBeCloseTo(89, 0); // depth 100%: the bottom
    expect(ys[ys.length - 1]).toBe(1);
    const shallow = [...pumpPath([32, 0, 20, 60, 64, 50], 360, 90).matchAll(/[ML]([\d.]+) ([\d.]+)/g)].map((m) => Number(m[2]));
    expect(Math.max(...shallow)).toBeLessThan(40);
  });
});

describe("MON lease (0.5.2)", () => {
  beforeEach(() => vi.useFakeTimers());
  afterEach(() => vi.useRealTimers());
  it("renews a MON it switched on, every second, with the renew-only line", () => {
    const sent: string[] = [];
    const lease = monLease((c) => sent.push(c), () => true);
    lease.start();
    lease.set("V2", true);
    vi.advanceTimersByTime(3000);
    expect(sent).toEqual(["ins=V2:sc:mon:on", "ins=V2:sc:mon:renew", "ins=V2:sc:mon:renew", "ins=V2:sc:mon:renew"]);
    expect(sent.filter((c) => c.endsWith(":on"))).toHaveLength(1); // never an ON again
    lease.stop();
  });
  it("sends nothing after an OFF or a chain change, whatever the status says", () => {
    const sent: string[] = [];
    const lease = monLease((c) => sent.push(c), () => true); // the status still shows it on (the push is late)
    lease.start();
    lease.set("V2", true);
    lease.off("V2"); // monOff: the chain changed
    sent.length = 0;
    vi.advanceTimersByTime(5000);
    expect(sent).toEqual([]);
    lease.stop();
  });
  it("forgets a chain whose status shows MON off (a T1 off on the Rytm)", () => {
    const sent: string[] = [];
    let on = true;
    const lease = monLease((c) => sent.push(c), () => on);
    lease.start();
    lease.set("M1", true);
    vi.advanceTimersByTime(1000);
    on = false;
    sent.length = 0;
    vi.advanceTimersByTime(3000);
    expect(sent).toEqual([]);
    lease.stop();
  });
});
