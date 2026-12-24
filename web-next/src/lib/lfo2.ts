// web-next/src/lib/lfo2.ts - LFO 2, the Rytm's own LFO a second time on each track (core/mod/rytm_lfo2.h): the Rytm runs
// it while its send FX are stopped (FX OFFLOAD on); the Sidecar keeps the settings per kit and sends them. /status "lf2"
// in, the console's lf2= lines out. The destinations: core/mod/lfo2_dst.json, the table the device checks against too.
// Pure (lfo2.test.ts).
import dstTable from "../../../core/mod/lfo2_dst.json";
import { fxEngineLine } from "./fxwords";

/** /status "lf2": cap 1 when the Rytm's hello says it has LFO 2 (caps3 bit 5); kit 1..128 (0 unknown); lk 1 while the
 *  kit's LFO file is kept as it is (lines this build cannot read: nothing saved); gate 1 while the Rytm's FX are stopped;
 *  st the Rytm's own word (op 07: flags bit 0 in place, 1 refused at boot, 2 on, 3 gate closed, 4 ran, 5 fading; run the
 *  tracks running); t per track [MUL, WAV, MOD, DST, SPD, FAD, SPH, DEP]; mach per sound track its Rytm machine (-1
 *  unknown). */
export interface Lfo2 {
  cap: number;
  kit: number;
  lk?: number;
  gate: number;
  st: { known: number; fl: number; run: number; why: number };
  refused: number;
  t: number[][];
  mach?: number[];
  /** the active kit's tracks on, each [track 0..12, its DST's name] (0.6.1; an older Pi has none: lfo2Active works it out) */
  act?: [number, string][];
}

/** LFO 2's destination table (core/mod/lfo2_dst.json): per Rytm machine, the FX track's, and a sound track's whose machine
 *  is unknown, each a list of [word, the stock display name]. provisional: not yet from the stock picker. */
export interface Lfo2DstTable {
  provisional: boolean;
  fx: [number, string][];
  unknown: [number, string][];
  machines: { id: number; name: string; dst: [number, string][] }[];
}
export const LFO2_DST: Lfo2DstTable = dstTable as unknown as Lfo2DstTable;

export const LFO2_TITLE = "Rytm LFO 2";
export const LFO2_KEYS = ["mul", "wav", "mod", "dst", "spd", "fad", "sph", "dep"] as const;
export type Lfo2Key = (typeof LFO2_KEYS)[number];
export const LFO2_DST_OFF = 127;
export const LFO2_WAVES = ["TRI", "SIN", "SQR", "SAW", "EXP", "RMP", "RND"];
export const LFO2_MODES = ["FREE", "TRIG", "HOLD", "ONE", "HALF"];
export const LFO2_MULS = ["x1", "x2", "x4", "x8", "x16", "x32", "x64", "x128", "x256", "x512", "x1k", "x2k",
  ".1", ".2", ".4", ".8", ".16", ".32", ".64", ".128", ".256", ".512", ".1k", ".2k"];

/** Track t's (0..12, 12 FX) console name. */
export function lfo2Track(t: number): string {
  return t === 12 ? "FX" : `T${t + 1}`;
}

/** Track t's list in the table: the FX track's, a sound track's machine's (/status mach), else the unknown one. */
export function lfo2DstList(l: Lfo2 | null | undefined, t: number, table: Lfo2DstTable = LFO2_DST): [number, string][] {
  if (t === 12) return table.fx;
  const m = l?.mach?.[t] ?? -1;
  return (m >= 0 ? table.machines.find((x) => x.id === m)?.dst : undefined) ?? table.unknown;
}

/** The destination list of track t: OFF, then the table's words of the track (as the stock LFO's DST picker names them).
 *  A stored DST not in the list (the machine changed since: the device sends that track as off) is kept as "W<n>". */
export function lfo2Destinations(l: Lfo2 | null | undefined, t: number, cur?: number, table: Lfo2DstTable = LFO2_DST): { v: number; name: string }[] {
  const out = [{ v: LFO2_DST_OFF, name: "OFF" }, ...lfo2DstList(l, t, table).map(([v, name]) => ({ v, name }))];
  if (cur !== undefined && !out.some((d) => d.v === cur)) out.push({ v: cur, name: `W${cur}` });
  return out;
}

/** Track t's settings as named values (the defaults while /status has none). */
export function lfo2Values(l: Lfo2 | null | undefined, t: number): Record<Lfo2Key, number> {
  const v = l?.t?.[t] ?? [4, 0, 0, LFO2_DST_OFF, 48, 0, 0, 0];   // the Rytm page's fresh track: MUL x16, SPD 48, off
  return Object.fromEntries(LFO2_KEYS.map((k, i) => [k, Number(v[i] ?? 0)])) as Record<Lfo2Key, number>;
}

export function lfo2On(l: Lfo2 | null | undefined, t: number): boolean {
  return lfo2Values(l, t).dst <= 41;
}

/** The console's lines (core/mod/rytm_lfo2.h lf2_command). */
export const lfo2Cmd = {
  set: (t: number, key: Lfo2Key, v: number) => `lf2=${lfo2Track(t)}:${key}:${Math.round(v)}`,
  off: (t: number) => `lf2=${lfo2Track(t)}:off`,
};

/** Where the settings are kept, for the card's last line. */
export function lfo2Saved(l: Lfo2 | null | undefined): string {
  if (!l) return "";
  if (!l.kit) return "The Rytm has not named its kit yet: kept with the project, sent once it does.";
  if (l.lk) return `Kit ${l.kit}'s LFO file has lines this build cannot read: it is kept as it is, so changes here are not saved.`;
  return `Saved with kit ${l.kit}. The Rytm runs it with ${fxEngineLine(true)}.`;
}

/** The Rytm's state for the card: what LFO 2 does on it now, in words. */
export function lfo2State(l: Lfo2 | null | undefined, t: number): string {
  if (!l) return "";
  if (!l.cap) return "This Rytm build has no LFO 2.";
  const on = lfo2On(l, t);
  if (!l.st?.known) return on ? `Sent to the Rytm; it runs with ${fxEngineLine(true)}.` : "Off on this track.";
  const fl = l.st.fl;
  if (fl & 2) return `The Rytm refused LFO 2 at its start (reason ${l.st.why}).`;
  if ((fl & 16) && (l.st.run >> t) & 1) return "Running on the Rytm.";
  if (!on) return "Off on this track.";
  if (!(fl & 8)) return `Waiting for ${fxEngineLine(true)}: the Rytm runs LFO 2 only while its own FX are stopped.`;
  return "Sent to the Rytm.";
}

/** The active kit's rows on: /status act, or (an older Pi) from t and the DST table ("W<n>" for a word not in the list). */
export function lfo2Active(l: Lfo2 | null | undefined, table: Lfo2DstTable = LFO2_DST): { t: number; dst: string }[] {
  if (!l) return [];
  if (Array.isArray(l.act)) return l.act.map(([t, dst]) => ({ t: Number(t), dst: String(dst) }));
  const out: { t: number; dst: string }[] = [];
  for (let t = 0; t < 13; ++t) {
    if (!lfo2On(l, t)) continue;
    const d = lfo2Values(l, t).dst;
    out.push({ t, dst: lfo2DstList(l, t, table).find(([w]) => w === d)?.[1] ?? `W${d}` });
  }
  return out;
}

/** 0.6.1: FX OFFLOAD on by default starts the rows a kit has saved, so the FX OFFLOAD card and the LFO 2 card name them:
 *  "LFO 2 active on T1 (VOL), FX (MIX)" with FX OFFLOAD on; with it off, that they are saved and wait for it; never
 *  "active" without LFO 2 on the Rytm or without a link (cap 0); "" none. */
export function lfo2ActiveText(l: Lfo2 | null | undefined, fxOn: boolean): string {
  const a = lfo2Active(l);
  if (!a.length) return "";
  if (!l?.cap) return "LFO 2 rows saved, not running: this Rytm has no LFO 2 or is not linked";
  if (!fxOn) return `LFO 2 rows saved, they run only with ${fxEngineLine(true)}`;
  return `LFO 2 active on ${a.map((r) => `${lfo2Track(r.t)} (${r.dst})`).join(", ")}`;
}
