// web-next/src/lib/scmode.ts - the project's offload switches (core/mod/scmode.h): SAMPLE OFFLOAD (the Sidecar plays the
// project's stock samples) and FX OFFLOAD (the Sidecar plays its send FX), the tracks kept on the Rytm, and the global default
// for a project without a file. /status "scmode" in, the console's scmode= lines out. Pure (scmode.test.ts). The user's words
// for FX offload come from fxwords.ts (UX phase 1 item 1: "FX engine: Sidecar / Rytm").
import { fxEngineLine, FX_ENGINE } from "./fxwords";
/** The Rytm sample store (core/mod/rytm_store.h): the samples pulled from the Rytm and held in the Pi's RAM; null while it does not run. */
export interface RytmSamples { active: boolean; done: number; total: number; held: number; toolong: number; failed: number; pct: number; pulling: boolean; paused: boolean; why: string }
export interface ModeView {
  fxOk: boolean; samples: boolean; fx: boolean; tracks: number; defSamples: boolean; defFx: boolean;
  /** false: no offload.txt and no console default, the built-in one is in force (FX offload where the Rytm can, asked once) */
  defExplicit: boolean;
  /** the project's FX offload came from the built-in default and is not answered yet (the Rytm's PROJECT page asks) */
  notice: boolean;
  locked: boolean; extras: boolean;
  want: number; can: number; on: number; state: string; fxCan: boolean; fxState: string; rs: RytmSamples | null;
}

function samplesOf(r: Record<string, unknown>): RytmSamples {
  return { active: true, done: Number(r.done ?? 0), total: Number(r.total ?? 0), held: Number(r.held ?? 0), toolong: Number(r.toolong ?? 0), failed: Number(r.failed ?? 0), pct: Number(r.pct ?? 0), pulling: !!r.pulling, paused: !!r.paused, why: String(r.why ?? "") };
}

export function modeView(st: Record<string, unknown> | null): ModeView | null {
  const m = st?.scmode as { fxCan?: unknown; fxState?: unknown; fxOk?: unknown; samples?: unknown; fx?: unknown; tracks?: unknown; default?: { samples?: unknown; fx?: unknown; explicit?: unknown }; notice?: unknown; locked?: unknown; extras?: unknown; rytm?: { want?: unknown; can?: unknown; on?: unknown; state?: unknown }; rsamples?: Record<string, unknown> } | undefined;
  if (!m || typeof m !== "object") return null;
  return {
    fxOk: m.fxOk !== false, samples: !!m.samples, fx: !!m.fx, tracks: Number(m.tracks ?? 0), defSamples: !!m.default?.samples, defFx: !!m.default?.fx,
    // (an older Pi has no word: its default was its file's, or off)
    defExplicit: m.default?.explicit !== false, notice: !!m.notice,
    locked: !!m.locked, extras: !!m.extras,
    want: Number(m.rytm?.want ?? 0), can: Number(m.rytm?.can ?? 0), on: Number(m.rytm?.on ?? 0), state: String(m.rytm?.state ?? "off"),
    // FX OFFLOAD is the Pi's own wish (the Rytm's gate, the Pi's stock pair and usb mode): an older Pi has no word for it, op 62's bit stands
    fxCan: typeof m.fxCan === "boolean" ? m.fxCan : (Number(m.rytm?.can ?? 0) & 2) !== 0, fxState: String(m.fxState ?? ""),
    rs: m.rsamples && m.rsamples.active ? samplesOf(m.rsamples) : null,
  };
}
const word = (samples: boolean, fx: boolean) => (samples && fx ? "on" : samples ? "samples" : fx ? "fx" : "off");
export function modeLine(samples: boolean, fx: boolean): string {
  return "scmode=" + word(samples, fx);
}
export function defaultLine(samples: boolean, fx: boolean): string {
  return "scmode=default:" + word(samples, fx);
}
export function tracksLine(mask: number): string {
  return "scmode=tracks:0x" + (mask & 0xfff).toString(16).toUpperCase().padStart(3, "0");
}
/** The 12 tracks, true where the track stays on the Rytm (track 1 is bit 0). */
export function keptTracks(mask: number): boolean[] {
  return Array.from({ length: 12 }, (_, i) => (mask & (1 << i)) !== 0);
}
export function toggleKept(mask: number, track: number): number {
  return (mask ^ (1 << track)) & 0xfff;
}
/** A switch that is on and that the Rytm's hello says it cannot do yet; "" otherwise. */
export function needsText(v: ModeView, which: "samples" | "fx"): string {
  if (which === "fx") return v.fxCan ? "" : "Needs a newer Rytm build.";
  return v.can & 1 ? "" : "Not available yet.";   // the same words as the PROJECT page, on or off (no Rytm mod has it in 0.6.0)
}
/** X5: why a control of a feature that needs FX OFFLOAD is disabled ("" when it may be used): /status scmode.extras is the
 * Pi's one state (the project's FX OFFLOAD on and the Rytm's own FX stopped for it). No control is gated yet (Q10). */
export function needsFxOffload(v: ModeView | null): string {
  return v?.extras ? "" : `Needs ${fxEngineLine(true)}.`;
}
/** Under the default boxes while the built-in default is in force (they show it: ticking one saves what they show). */
export function builtinText(v: ModeView): string {
  return v.defExplicit ? "" : `This is the built-in default: ${fxEngineLine(true)} where the Rytm can take it. A project that gets it asks once.`;
}
/** The project's FX offload came from the built-in default and the Rytm has not been answered yet. */
export function noticeText(v: ModeView): string {
  return v.notice ? `${fxEngineLine(true)} came from the default: the Rytm's PROJECT page asks to keep it or give the Rytm its FX back. Switching the ${FX_ENGINE} here answers it too.` : "";
}
/** Why the FX boxes are disabled: FX offload changes only while the Rytm is not playing; "" when it may change. */
export function fxReason(v: ModeView): string {
  return v.fxOk ? "" : `Stop the Rytm to change the ${FX_ENGINE}.`;
}
/** The Rytm says it can take the samples (caps3 bit 1): else SAMPLE OFFLOAD is shown disabled and never promised. */
export function sampleCan(v: ModeView): boolean {
  return (v.can & 1) !== 0;
}
/** The card's intro: the samples are mentioned only once the Rytm can hand them over. */
export function offloadHint(v: ModeView): string {
  return sampleCan(v)
    ? `For this project. The Sidecar can play the Rytm's samples, and its delay and reverb (${fxEngineLine(true)}), so the Rytm has more time for modulation. They do nothing to the sound until the Rytm can hand them over.`
    : `For this project. The Sidecar can play the Rytm's delay and reverb (${fxEngineLine(true)}), so the Rytm has more time for modulation.`;
}
/** What the Rytm is doing about it, in words. */
export function rytmText(v: ModeView): string {
  if (!v.samples && !v.fx) return "Off: the Rytm plays its own samples and send FX.";
  if (v.state === "no link") return "The Rytm is not connected: it plays its own samples and send FX until it is.";
  if (v.state === "needs build") {
    if (v.fx && !v.fxCan) return `This Rytm firmware cannot take the ${FX_ENGINE} yet: it needs a newer Rytm build. Nothing changes until then.`;
    return "Sample offload is not available yet. Nothing changes.";
  }
  if (v.state === "refused") return "This Rytm firmware refused: it needs the Rytm update.";
  if (v.state !== "on") return "Asking the Rytm...";
  const what = [v.on & 1 ? "this project's samples" : "", v.on & 2 ? "the Rytm's delay and reverb" : ""].filter(Boolean).join(" and ");
  return `On: the Sidecar plays ${what}.`;
}
/** The FX engine in force, in the table's words: the Sidecar only once the Rytm stopped its own FX for it (/status
 * scmode.extras, the Pi's one state, as the Rytm's STATUS line and pop-up); the Rytm otherwise. */
export function engineText(v: ModeView): string {
  return fxEngineLine(v.extras);
}
/** The progress line of the Rytm's samples on the Pi, as on the PROJECT page; "" while the store does not run. */
export function samplesLine(v: ModeView): string {
  return v.rs ? `RYTM SAMPLES ${v.rs.done} / ${v.rs.total}` : "";
}
/** What goes under the line: PAUSED: PLAYING, the share while pulling, or the samples that stay on the Rytm. */
export function samplesNote(v: ModeView): string {
  const r = v.rs;
  if (!r) return "";
  if (r.paused) return `PAUSED: ${r.why || "PLAYING"}`;
  if (r.pulling) return `${r.pct}%`;
  if (r.failed) return `${r.failed} sample${r.failed === 1 ? "" : "s"} could not be imported.`;
  return r.toolong ? `${r.toolong} sample${r.toolong === 1 ? "" : "s"} over 87 s stay on the Rytm.` : "";
}
