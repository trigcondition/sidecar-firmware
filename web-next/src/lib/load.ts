// web-next/src/lib/load.ts - the Rytm's load meter (core/mod/rytm_load.h): the Rytm measures its own audio interrupt
// (the mean block, the longest block, the longest gap between two blocks), how busy it is and how the UI ticks, only
// while the Sidecar asks. The page switches it on with the fixed commands below and reads the answers from the log:
//   load         -> "load: on w 34 | #33 playing blk 600.0us max 676us gap 677us busy 96.4% ui 20.0/s gap 50ms"
//   load=sum     -> "load sum stopped: n 12 blk 441.0us render 66.2% max 520us gap 671us busy 71.0% peak 72.0% ui 20.0/s uigap 50ms"
//                   (one line a state: stopped, playing, editing; "n 0" when it has no window), then "load sum end"
// A test build's Rytm with the I-cache half lock (core/mod/rytm_icl.h) also answers these, for an A/B with the meter:
//   icl=state / icl=on / icl=off -> "icl: on applies 2 offs 1 table 74/256 apply 70.0us caps 1" (the Rytm's answer); a Rytm
//   with the run-time table choice (caps bit 3) takes icl=on:0 / icl=on:1 and says the table while the lock is on:
//   "... caps 9 tbl 1" (0 table 0, the default; 1 table 1)
//   (a firmware without it: "icl: the Rytm refused icl 4 (1): ..."); load=sum then also prints "load sum playing+lock:
//   ..." for the windows with the lock on. Off after every Rytm boot.
//   icl (read only, the Sidecar's last answer) -> "icl: unknown lockable" before any answer once the meter's windows say
//   the firmware has the lock: only then does the page ask icl=state (a release Rytm is never asked).
// Nothing the user types reaches the Sidecar.
export const LOAD_ON = "load=on";
export const LOAD_OFF = "load=off";
export const LOAD_NOW = "load";
export const LOAD_SUM = "load=sum";
export const LOAD_RESET = "load=reset";
export const LOAD_STATES = ["stopped", "playing", "editing"] as const;
export type LoadState = (typeof LOAD_STATES)[number];
/** A block of the Rytm's audio: 2000/3 us. A gap or a block longer than this is a late block. */
export const BLOCK_US = 2000 / 3;

export interface LoadNow {
  on: boolean;
  /** "refused": the Rytm's firmware has no meter; "nolink": no Rytm (or no Sidecar mod on it) yet */
  note: "" | "refused" | "nolink";
  windows: number;
  last?: { seq: number; state: string; blk: number; max: number; gap: number; busy: number; ui: number; uiGap: number };
}
export const ICL_ON = "icl=on";
export const ICL_ON_T0 = "icl=on:0";
export const ICL_ON_T1 = "icl=on:1";
export const ICL_OFF = "icl=off";
export const ICL_STATE = "icl=state";
export const ICL_PROBE = "icl=probe";
export const ICL_SPA = "icl=spa";
export const ICL_READ = "icl";
export interface IclNow {
  state: "on" | "off" | "unknown";
  /** the Rytm refused the last command: its firmware has no lock */
  refused: boolean;
  /** (state unknown) the load meter's windows say the firmware has the lock: it may be asked */
  lockable?: true;
  /** what the firmware can do (bit 0: the lock, 1 the SRAM probe, 2 the push check, 3 the table choice) */
  caps: number;
  applies: number;
  offs: number;
  /** the table's lines */
  table: number;
  /** the table the lock is on with (0 table 0, the default; 1 table 1): only from a Rytm with the table choice (caps bit 3), lock on */
  tbl?: 0 | 1;
  /** the last apply's time with interrupts masked, us */
  applyUs: number;
  /** the last SRAM fetch probe: "yes" (both ran, its two times in us), "no" (the SRAM run faulted), "failed" */
  probe?: { result: "yes" | "no" | "failed"; sramUs?: number; ddrUs?: number; vector?: number };
  /** the last cache-push check: which way of naming a line CPUSHL pushed ("not run": the lock was on; "unexpected": an
   * answer the check cannot give) */
  push?: "by set and way" | "by address" | "neither" | "unexpected" | "not run";
}
/** The Rytm's I-cache lock, from a log line; null when the line is not one. */
export function parseIcl(line: string): IclNow | null {
  const z: IclNow = { state: "unknown", refused: false, caps: 0, applies: 0, offs: 0, table: 0, applyUs: 0 };
  if (/\bicl: the Rytm refused icl\b/.test(line)) return { ...z, refused: true };
  const u = /\bicl: unknown( lockable)?( refused)?/.exec(line);
  if (u) return u[1] ? { ...z, refused: !!u[2], lockable: true } : { ...z, refused: !!u[2] };
  const m = /\bicl: (on|off) applies (\d+) offs (\d+) table \d+\/(\d+) apply ([\d.]+)us caps (\d+)(?: tbl ([01]))?( refused)?/.exec(line);
  if (!m) return null;
  const r: IclNow = { state: m[1] as "on" | "off", refused: !!m[8], caps: Number(m[6]), applies: Number(m[2]), offs: Number(m[3]), table: Number(m[4]), applyUs: Number(m[5]) };
  if (m[7] !== undefined) r.tbl = Number(m[7]) as 0 | 1;
  const y = / probe sram ([\d.]+)us ddr ([\d.]+)us/.exec(line);
  const n = / probe no \(vector (\d+)\) ddr ([\d.]+)us/.exec(line);
  const f = / probe failed \d+ \(vector (\d+)\)/.exec(line);
  if (y) r.probe = { result: "yes", sramUs: Number(y[1]), ddrUs: Number(y[2]) };
  else if (n) r.probe = { result: "no", vector: Number(n[1]), ddrUs: Number(n[2]) };
  else if (f) r.probe = { result: "failed", vector: Number(f[1]) };
  const p = / push (by set and way|by address|neither|unexpected|not run)\b/.exec(line);
  if (p) r.push = p[1] as IclNow["push"];
  return r;
}
/** Has the Rytm the lock's table choice (caps bit 3)? */
export function iclHasTable(n: { caps: number } | null): boolean {
  return !!n && (n.caps & 8) === 8;
}
/** The command that locks with table t: the table byte only for a firmware that has the choice (an older one refuses it). */
export function iclLockCmd(t: 0 | 1, hasTable: boolean): string {
  return hasTable ? (t === 1 ? ICL_ON_T1 : ICL_ON_T0) : ICL_ON;
}
/** Ask the Rytm icl=state? Only when no answer is known yet and its meter has shown the lock (not refused). */
export function iclShouldAsk(n: IclNow | null): boolean {
  return !!n && n.state === "unknown" && !!n.lockable && !n.refused;
}
export interface LoadSum {
  state: LoadState;
  /** the windows with the I-cache lock on (a test build's "+lock" line) */
  lock?: true;
  n: number;
  blk: number; // the mean block, us
  render: number; // the audio interrupt's share, %
  max: number; // the longest block, us
  gap: number; // the longest gap between two blocks, us
  busy: number; // the mean busy share, %
  peak: number; // the busiest half second, %
  ui: number; // UI ticks a second
  uiGap: number; // the longest gap between two, ms
}

/** The answer to `load`, from a log line; null when the line is not one. */
export function parseNow(line: string): LoadNow | null {
  const m = /\bload: (on|off)( refused| nolink)? w (\d+)(?: \| #(\d+) (\S+) blk ([\d.]+)us max (\d+)us gap (\d+)us busy ([\d.]+)% ui ([\d.]+)\/s gap (\d+)ms)?/.exec(line);
  if (!m) return null;
  const r: LoadNow = { on: m[1] === "on", note: (m[2]?.trim() ?? "") as LoadNow["note"], windows: Number(m[3]) };
  if (m[4] !== undefined)
    r.last = { seq: Number(m[4]), state: m[5], blk: Number(m[6]), max: Number(m[7]), gap: Number(m[8]), busy: Number(m[9]), ui: Number(m[10]), uiGap: Number(m[11]) };
  return r;
}

/** One state's line of `load=sum`; null when the line is not one. A state with no window has n 0 and zeros. */
export function parseSum(line: string): LoadSum | null {
  const m = /\bload sum (stopped|playing|editing)(\+lock)?: n (\d+)(?: blk ([\d.]+)us render ([\d.]+)% max (\d+)us gap (\d+)us busy ([\d.]+)% peak ([\d.]+)% ui ([\d.]+)\/s uigap (\d+)ms)?/.exec(line);
  if (!m) return null;
  const v = (i: number) => (m[i] === undefined ? 0 : Number(m[i]));
  const r: LoadSum = { state: m[1] as LoadState, n: Number(m[3]), blk: v(4), render: v(5), max: v(6), gap: v(7), busy: v(8), peak: v(9), ui: v(10), uiGap: v(11) };
  if (m[2]) r.lock = true;
  return r;
}
export const isSumEnd = (line: string) => /\bload sum end\b/.test(line);

/** A late block: the longest gap between two blocks reached a block and a half. */
export const late = (s: Pick<LoadSum, "gap">) => s.gap >= BLOCK_US * 1.5;

/** "Copy my numbers": the summary as plain text for a report. `note` is the user's own label (a project, a build). */
export function reportText(sums: LoadSum[], meta: { version?: string; note?: string } = {}): string {
  const head = `Rytm load (Sidecar ${meta.version || "?"})${meta.note ? `: ${meta.note}` : ""}`;
  const row = (st: LoadState, lock: boolean) => {
    const s = sums.find((x) => x.state === st && !!x.lock === lock);
    const name = lock ? `${st}+lock` : st;
    if (!s || !s.n) return `${name.padEnd(8)} no reading`;
    return (
      `${name.padEnd(8)} ${(s.n / 2).toFixed(0)} s: block ${s.blk.toFixed(1)} us (${s.render.toFixed(1)} %), longest ${s.max} us, ` +
      `longest gap ${s.gap} us${late(s) ? " (LATE)" : ""}, busy ${s.busy.toFixed(1)} % (peak ${s.peak.toFixed(1)} %), ` +
      `UI ${s.ui.toFixed(1)}/s (gap ${s.uiGap} ms)`
    );
  };
  const rows = LOAD_STATES.map((st) => row(st, false));
  if (sums.some((x) => x.lock)) rows.push(...LOAD_STATES.map((st) => row(st, true)));
  return [head, ...rows, "a block is 667 us; busy = all but the idle time; editing = keys or knobs in use"].join("\n");
}

/** Reads the summary: sends `load=sum` and collects the three lines up to "load sum end" (null: no answer in time). */
export async function readSum(
  cmd: (c: string) => Promise<void>,
  waitFor: <T>(match: (line: string) => T | null, ms?: number) => Promise<T | null>,
): Promise<LoadSum[] | null> {
  const got: LoadSum[] = [];
  const done = waitFor((l) => {
    const s = parseSum(l);
    if (s) got.push(s);
    return isSumEnd(l) ? true : null;
  }, 4000);
  await cmd(LOAD_SUM);
  return (await done) ? got : null;
}

export interface LoadPollerIo {
  cmd: (c: string) => Promise<void>;
  waitFor: <T>(match: (line: string) => T | null, ms?: number) => Promise<T | null>;
  onNow: (n: LoadNow) => void;
  onSums: (s: LoadSum[]) => void;
  /** ms from one poll's end to the next (default 2000) */
  every?: number;
  /** the summary every this many polls (default 5; each read writes four lines into the Sidecar's log) */
  sumEvery?: number;
}
/**
 * The Settings card's reading of the meter. start(): reads the meter's real state when the card opens (it may be on
 * from the console or an earlier visit) and keeps reading while it is on. Polls are chained (the next starts `every`
 * ms after the last one's answer), so a slow Sidecar never gets two at once. set(on): the switch. stop(): when the
 * card closes; a meter this card switched on is switched off (the Rytm's wrappers cost about 3 us a block while on),
 * one switched on elsewhere is left as it is.
 */
export function loadPoller(io: LoadPollerIo) {
  const every = io.every ?? 2000;
  const sumEvery = io.sumEvery ?? 5;
  let timer: ReturnType<typeof setTimeout> | null = null;
  let alive = true;
  let owned = false;
  let on = false;
  let polls = 0;
  let inflight: Promise<LoadNow | null> | null = null;

  const clear = () => {
    if (timer) clearTimeout(timer);
    timer = null;
  };
  async function once(sum: boolean): Promise<LoadNow | null> {
    const got = io.waitFor(parseNow, 3000);
    await io.cmd(LOAD_NOW).catch(() => undefined);
    const n = await got;
    if (!alive || !n) return n;
    on = n.on;
    io.onNow(n);
    if (n.on && (sum || polls % sumEvery === 0)) {
      const s = await readSum(io.cmd, io.waitFor);
      if (s && alive) io.onSums(s);
    }
    polls += 1;
    return n;
  }
  function poll(sum = false): Promise<LoadNow | null> {
    if (!inflight) inflight = once(sum).finally(() => (inflight = null));
    return inflight;
  }
  function next() {
    clear();
    if (!alive || !on) return;
    timer = setTimeout(async () => {
      timer = null;
      await poll();
      next();
    }, every);
  }
  return {
    async start() {
      await poll(true);
      next();
    },
    async set(v: boolean) {
      clear();
      await inflight;
      await io.cmd(v ? LOAD_ON : LOAD_OFF);
      owned = v;
      on = v;
      await poll(true);
      next();
    },
    /** the summary now (Copy my numbers) */
    async sums() {
      const s = await readSum(io.cmd, io.waitFor);
      if (s && alive) io.onSums(s);
      return s;
    },
    stop() {
      alive = false;
      clear();
      if (owned && on) void io.cmd(LOAD_OFF).catch(() => undefined);
      owned = false;
    },
  };
}
