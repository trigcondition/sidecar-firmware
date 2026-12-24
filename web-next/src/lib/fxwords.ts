// web-next/src/lib/fxwords.ts - the words for who plays the Rytm's delay and reverb (UX phase 1 item 1, proposal 2.5): one
// table, the twin of core/ui/fx_words.h (the Rytm's screen, the touchscreen). The meet-up's wording question (Q4) flips only
// these two tables. The console word (scmode=, fx=) stays: saved projects and scripts read it. Pure (fxwords.test.ts).
export const FX_ENGINE = "FX engine";
/** The Sidecar plays them (FX offload on, the Rytm's own FX stopped for it). */
export const FX_ENGINE_SIDECAR = "Sidecar";
/** The Rytm plays them itself (stock FX). */
export const FX_ENGINE_RYTM = "Rytm";
/** "FX engine: Sidecar" / "FX engine: Rytm". */
export function fxEngineLine(sidecar: boolean): string {
  return `${FX_ENGINE}: ${sidecar ? FX_ENGINE_SIDECAR : FX_ENGINE_RYTM}`;
}
