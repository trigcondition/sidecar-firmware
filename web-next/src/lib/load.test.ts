import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { LOAD_NOW, LOAD_OFF, LOAD_ON, LOAD_SUM, isSumEnd, late, loadPoller, parseNow, parseSum, readSum, reportText, type LoadNow, type LoadSum } from "./load";

const STOP = "00:12:01.20 mod: load sum stopped: n 12 blk 441.0us render 66.2% max 520us gap 671us busy 71.0% peak 72.0% ui 20.0/s uigap 50ms";
const PLAY = "load sum playing: n 3 blk 602.0us render 90.3% max 690us gap 1340us busy 96.5% peak 97.0% ui 19.3/s uigap 84ms";
const EDIT = "load sum editing: n 0";

describe("the Rytm load meter's lines", () => {
  it("reads the state line with and without a window", () => {
    expect(parseNow("load: off w 0")).toEqual({ on: false, note: "", windows: 0 });
    expect(parseNow("load: off refused w 0")?.note).toBe("refused");
    expect(parseNow("load: on nolink w 0")).toEqual({ on: true, note: "nolink", windows: 0 });
    const n = parseNow("x load: on w 34 | #33 playing blk 600.0us max 676us gap 677us busy 96.4% ui 20.0/s gap 50ms");
    expect(n?.on).toBe(true);
    expect(n?.windows).toBe(34);
    expect(n?.last).toEqual({ seq: 33, state: "playing", blk: 600, max: 676, gap: 677, busy: 96.4, ui: 20, uiGap: 50 });
    expect(parseNow("load: on for 10 minutes")).toBeNull();
    expect(parseNow("lm: on, 3 windows")).toBeNull();
  });

  it("reads a summary line, an empty state, and the end", () => {
    expect(parseSum(STOP)).toEqual({ state: "stopped", n: 12, blk: 441, render: 66.2, max: 520, gap: 671, busy: 71, peak: 72, ui: 20, uiGap: 50 });
    expect(parseSum(EDIT)).toEqual({ state: "editing", n: 0, blk: 0, render: 0, max: 0, gap: 0, busy: 0, peak: 0, ui: 0, uiGap: 0 });
    expect(parseSum("load sum end")).toBeNull();
    expect(isSumEnd("mod: load sum end")).toBe(true);
    expect(isSumEnd(STOP)).toBe(false);
  });

  it("calls a gap of a block and a half late", () => {
    expect(late(parseSum(STOP)!)).toBe(false);
    expect(late(parseSum(PLAY)!)).toBe(true);
  });

  it("writes the numbers to copy, a line a state", () => {
    const t = reportText([parseSum(STOP)!, parseSum(PLAY)!, parseSum(EDIT)!], { version: "0.6.0", note: "project 52" });
    const l = t.split("\n");
    expect(l[0]).toBe("Rytm load (Sidecar 0.6.0): project 52");
    expect(l[1]).toBe("stopped  6 s: block 441.0 us (66.2 %), longest 520 us, longest gap 671 us, busy 71.0 % (peak 72.0 %), UI 20.0/s (gap 50 ms)");
    expect(l[2]).toContain("longest gap 1340 us (LATE)");
    expect(l[3]).toBe("editing  no reading");
    expect(reportText([])).toContain("stopped  no reading");
  });

  it("collects the three lines after load=sum, up to the end", async () => {
    const sent: string[] = [];
    let feed: (l: string) => void = () => {};
    const waitFor = <T,>(match: (l: string) => T | null) =>
      new Promise<T | null>((ok) => {
        feed = (l) => {
          const a = match(l);
          if (a) ok(a);
        };
      });
    const p = readSum(async (c) => void sent.push(c), waitFor);
    for (const l of [STOP, "seq: something else", PLAY, EDIT, "load sum end"]) feed(l);
    const r = await p;
    expect(sent).toEqual([LOAD_SUM]);
    expect(r?.map((s) => s.state)).toEqual(["stopped", "playing", "editing"]);
  });

  it("gives null when the Sidecar does not answer", async () => {
    const r = await readSum(async () => {}, async () => null);
    expect(r).toBeNull();
  });
});

// review MEDIUM-2 / LOW-6: the card's polling (loadPoller): the meter's real state read when the card opens, polls that
// never overlap, the summary read every few polls, and the meter the card switched on switched off when it closes
describe("the card's poller", () => {
  // a Sidecar that answers `load` with its state and `load=sum` with the three lines; `delay` ms before each answer
  function fakePi(on0: boolean, delay = 0) {
    let on = on0;
    const sent: string[] = [];
    let waiting: { match: (l: string) => unknown; ok: (v: unknown) => void }[] = [];
    let inFlight = 0;
    let maxInFlight = 0;
    const feed = (l: string) => {
      waiting = waiting.filter((w) => {
        const a = w.match(l);
        if (a === null || a === undefined) return true;
        w.ok(a);
        return false;
      });
    };
    const waitFor = <T,>(match: (l: string) => T | null, ms = 3000) =>
      new Promise<T | null>((ok) => {
        const w = { match, ok: ok as (v: unknown) => void };
        waiting.push(w);
        setTimeout(() => {
          if (waiting.includes(w)) (waiting = waiting.filter((x) => x !== w)), ok(null);
        }, ms);
      });
    const cmd = async (c: string) => {
      sent.push(c);
      if (c === LOAD_ON) on = true;
      if (c === LOAD_OFF) on = false;
      const lines = c === LOAD_NOW ? [`load: ${on ? "on" : "off"} w 5`] : c === LOAD_SUM ? [STOP, PLAY, EDIT, "load sum end"] : [];
      if (c === LOAD_NOW) (inFlight += 1), (maxInFlight = Math.max(maxInFlight, inFlight));
      const answer = () => {
        if (c === LOAD_NOW) inFlight -= 1;
        lines.forEach(feed);
      };
      if (delay) setTimeout(answer, delay);
      else answer();
    };
    return { cmd, waitFor, sent, max: () => maxInFlight, setOn: (v: boolean) => (on = v) };
  }
  const count = (s: string[], c: string) => s.filter((x) => x === c).length;
  const flush = async (ms: number) => {
    for (let t = 0; t < ms; t += 100) await vi.advanceTimersByTimeAsync(100);
  };
  beforeEach(() => vi.useFakeTimers());
  afterEach(() => vi.useRealTimers());

  it("reads the meter's state when the card opens: on (switched on elsewhere) shows on with the table", async () => {
    const pi = fakePi(true);
    const now: LoadNow[] = [];
    let sums: LoadSum[] = [];
    const p = loadPoller({ cmd: pi.cmd, waitFor: pi.waitFor, onNow: (n) => now.push(n), onSums: (s) => (sums = s) });
    await p.start();
    expect(now[0]?.on).toBe(true);
    expect(sums.map((s) => s.state)).toEqual(["stopped", "playing", "editing"]);
    await flush(6100);
    expect(count(pi.sent, LOAD_NOW)).toBe(4);   // the first, then every 2 s
    // closing the card leaves a meter it did not switch on as it is
    p.stop();
    expect(count(pi.sent, LOAD_OFF)).toBe(0);
    await flush(6000);
    expect(count(pi.sent, LOAD_NOW)).toBe(4);
  });

  it("off when the card opens: one read, no polling", async () => {
    const pi = fakePi(false);
    const now: LoadNow[] = [];
    const p = loadPoller({ cmd: pi.cmd, waitFor: pi.waitFor, onNow: (n) => now.push(n), onSums: () => {} });
    await p.start();
    await flush(6000);
    expect(now.map((n) => n.on)).toEqual([false]);
    expect(pi.sent).toEqual([LOAD_NOW]);
    p.stop();
  });

  it("switched on from the card: switched off when the card closes", async () => {
    const pi = fakePi(false);
    const p = loadPoller({ cmd: pi.cmd, waitFor: pi.waitFor, onNow: () => {}, onSums: () => {} });
    await p.start();
    await p.set(true);
    await flush(4100);
    expect(count(pi.sent, LOAD_NOW)).toBeGreaterThanOrEqual(3);
    p.stop();
    expect(pi.sent[pi.sent.length - 1]).toBe(LOAD_OFF);
    const n = pi.sent.length;
    await flush(6000);
    expect(pi.sent.length).toBe(n);   // nothing after the close
  });

  it("never overlaps two polls when the Sidecar is slow, and reads the summary every fifth poll", async () => {
    const pi = fakePi(true, 2500);   // each answer 2.5 s late: longer than the 2 s between polls
    const p = loadPoller({ cmd: pi.cmd, waitFor: pi.waitFor, onNow: () => {}, onSums: () => {} });
    const started = p.start();
    await flush(40000);
    await started;
    p.stop();
    expect(pi.max()).toBe(1);
    const polls = count(pi.sent, LOAD_NOW);
    expect(polls).toBeGreaterThan(4);
    expect(count(pi.sent, LOAD_SUM)).toBeLessThanOrEqual(Math.ceil(polls / 5) + 1);
  });

  it("stops polling when the meter goes off by itself (its 10 minutes)", async () => {
    const pi = fakePi(true);
    const now: LoadNow[] = [];
    const p = loadPoller({ cmd: pi.cmd, waitFor: pi.waitFor, onNow: (n) => now.push(n), onSums: () => {} });
    await p.start();
    pi.setOn(false);
    await flush(6000);
    expect(now[now.length - 1]?.on).toBe(false);
    const n = count(pi.sent, LOAD_NOW);
    await flush(6000);
    expect(count(pi.sent, LOAD_NOW)).toBe(n);
    p.stop();
  });
});

describe("the I-cache lock (test builds: core/mod/rytm_icl.h)", () => {
  it("reads the Rytm's answer, the unknown state and a refusal", async () => {
    const { parseIcl, ICL_ON, ICL_OFF, ICL_STATE, ICL_SPA } = await import("./load");
    expect([ICL_ON, ICL_OFF, ICL_STATE]).toEqual(["icl=on", "icl=off", "icl=state"]);
    expect(parseIcl("00:01:02.00 mod: icl: on applies 2 offs 1 table 74/256 apply 70.0us caps 1")).toEqual({
      state: "on", refused: false, caps: 1, applies: 2, offs: 1, table: 256, applyUs: 70,
    });
    expect(parseIcl("icl: off applies 1 offs 1 table 74/256 apply 0.2us caps 1 refused")?.refused).toBe(true);
    expect(parseIcl("icl: unknown")).toEqual({ state: "unknown", refused: false, caps: 0, applies: 0, offs: 0, table: 0, applyUs: 0 });
    expect(parseIcl("icl: unknown refused nolink")?.refused).toBe(true);
    expect(parseIcl("icl: the Rytm refused icl 4 (1): its firmware has no I-cache lock, or not this command")?.refused).toBe(true);
    expect(parseIcl("icl: asked (on); the Rytm's answer comes as an icl: line")).toBeNull();
    expect(parseIcl("load: on w 3")).toBeNull();
    expect(parseIcl("icl: off applies 0 offs 0 table 74/256 apply 0.0us caps 3 probe sram 9.0us ddr 10.0us")?.probe).toEqual({ result: "yes", sramUs: 9, ddrUs: 10 });
    expect(parseIcl("icl: off applies 0 offs 0 table 74/256 apply 0.0us caps 3 probe no (vector 2) ddr 10.0us")?.probe).toEqual({ result: "no", vector: 2, ddrUs: 10 });
    expect(parseIcl("icl: on applies 1 offs 0 table 74/256 apply 70.0us caps 1")?.probe).toBeUndefined();
    expect(parseIcl("icl: off applies 0 offs 0 table 74/256 apply 0.0us caps 7 probe no (vector 2) ddr 10.0us push by address (set and way 1, address 3)")?.push).toEqual("by address");
    expect(parseIcl("icl: off applies 0 offs 0 table 74/256 apply 0.0us caps 7 push by set and way (set and way 2, address 1)")?.push).toEqual("by set and way");
    expect(parseIcl("icl: off applies 0 offs 0 table 74/256 apply 0.0us caps 7 push by set and way (set and way 2, address 3)")?.push).toEqual("by set and way");
    expect(parseIcl("icl: off applies 0 offs 0 table 74/256 apply 0.0us caps 7 push neither (set and way 1, address 1)")?.push).toEqual("neither");
    expect(parseIcl("icl: off applies 0 offs 0 table 74/256 apply 0.0us caps 7 push unexpected (set and way 1, address 2)")?.push).toEqual("unexpected");
    expect(parseIcl("icl: off applies 0 offs 0 table 74/256 apply 0.0us caps 7 push both (set and way 2, address 3)")?.push).toBeUndefined();
    expect(parseIcl("icl: on applies 1 offs 0 table 74/256 apply 70.0us caps 7 push not run (the lock on)")?.push).toEqual("not run");
    expect(parseIcl("icl: on applies 1 offs 0 table 74/256 apply 70.0us caps 7")?.push).toBeUndefined();
    expect(ICL_SPA).toBe("icl=spa");
  });

  it("the lock's table choice: a command per table, the table in the line only when the Rytm has the switch (caps bit 3)", async () => {
    const { parseIcl, ICL_ON, ICL_ON_T0, ICL_ON_T1, iclHasTable, iclLockCmd } = await import("./load");
    expect([ICL_ON_T0, ICL_ON_T1]).toEqual(["icl=on:0", "icl=on:1"]);
    expect(ICL_ON).toBe("icl=on");   // (the plain one: the old frame, every firmware)
    expect(parseIcl("00:01:02.00 mod: icl: on applies 1 offs 0 table 74/256 apply 61.0us caps 9 tbl 1")).toEqual({
      state: "on", refused: false, caps: 9, applies: 1, offs: 0, table: 256, applyUs: 61, tbl: 1,
    });
    expect(parseIcl("icl: on applies 1 offs 0 table 74/256 apply 61.0us caps 9 tbl 0")?.tbl).toBe(0);
    expect(parseIcl("icl: on applies 1 offs 0 table 74/256 apply 61.0us caps 9 tbl 1 refused")).toMatchObject({ tbl: 1, refused: true, caps: 9 });
    expect(parseIcl("icl: on applies 1 offs 0 table 74/256 apply 61.0us caps 9 tbl 1 probe sram 9.0us ddr 10.0us")?.probe).toEqual({ result: "yes", sramUs: 9, ddrUs: 10 });
    expect(parseIcl("icl: off applies 2 offs 1 table 74/256 apply 0.2us caps 11")?.tbl).toBeUndefined();   // (off: no table)
    // a firmware without the switch: the line is the old one, no table
    expect(parseIcl("icl: on applies 2 offs 1 table 74/256 apply 70.0us caps 1")?.tbl).toBeUndefined();
    expect(parseIcl("icl: on applies 2 offs 1 table 74/256 apply 70.0us caps 1 refused")).toMatchObject({ refused: true, caps: 1 });
    expect(iclHasTable({ caps: 9 })).toBe(true);
    expect(iclHasTable({ caps: 7 })).toBe(false);
    expect(iclHasTable(null)).toBe(false);
    // the lock's command: the table byte only for a firmware that has the switch
    expect(iclLockCmd(1, true)).toBe("icl=on:1");
    expect(iclLockCmd(0, true)).toBe("icl=on:0");
    expect(iclLockCmd(1, false)).toBe("icl=on");
  });

  it("asks the Rytm's lock state only after the meter has shown the lock (a release Rytm is never asked)", async () => {
    const { parseIcl, iclShouldAsk, ICL_READ } = await import("./load");
    expect(ICL_READ).toBe("icl");
    expect(parseIcl("icl: unknown lockable")?.lockable).toBe(true);
    expect(parseIcl("icl: unknown")?.lockable).toBeUndefined();
    expect(iclShouldAsk(parseIcl("icl: unknown lockable"))).toBe(true);
    expect(iclShouldAsk(parseIcl("icl: unknown"))).toBe(false);              // a release Rytm: its meter never says it
    expect(iclShouldAsk(parseIcl("icl: unknown nolink"))).toBe(false);
    expect(iclShouldAsk(parseIcl("icl: unknown lockable refused"))).toBe(false);
    expect(iclShouldAsk(parseIcl("icl: off applies 0 offs 0 table 74/256 apply 0.0us caps 7"))).toBe(false);   // known
    expect(iclShouldAsk(null)).toBe(false);
  });

  it("reads the +lock summary lines apart from the others", () => {
    const s = parseSum("load sum playing+lock: n 4 blk 580.0us render 87.0% max 650us gap 670us busy 95.0% peak 96.0% ui 20.0/s uigap 50ms");
    expect(s?.state).toBe("playing");
    expect(s?.lock).toBe(true);
    expect(s?.blk).toBe(580);
    expect(parseSum(PLAY)?.lock).toBeUndefined();
    const t = reportText([parseSum(STOP)!, s!, parseSum(PLAY)!]).split("\n");
    expect(t[2]).toContain("playing  2 s: block 602.0 us");   // the unlocked row, wherever the lock's line came
    expect(t).toContain("playing+lock 2 s: block 580.0 us (87.0 %), longest 650 us, longest gap 670 us, busy 95.0 % (peak 96.0 %), UI 20.0/s (gap 50 ms)");
    expect(reportText([parseSum(STOP)!]).includes("+lock")).toBe(false);   // no lock window: as before
  });
});
