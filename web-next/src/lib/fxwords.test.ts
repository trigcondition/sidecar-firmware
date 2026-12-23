import { describe, expect, it } from "vitest";
import { FX_ENGINE, FX_ENGINE_RYTM, FX_ENGINE_SIDECAR, fxEngineLine } from "./fxwords";

// UX phase 1 item 1: one table of the words (core/ui/fx_words.h is its twin on the Rytm's screen); Q4 flips only the table
describe("fxwords (who plays the Rytm's delay and reverb)", () => {
  it("names the engine as the Rytm's screen does", () => {
    expect(FX_ENGINE).toBe("FX engine");
    expect(FX_ENGINE_SIDECAR).toBe("Sidecar");
    expect(FX_ENGINE_RYTM).toBe("Rytm");
    expect(fxEngineLine(true)).toBe("FX engine: Sidecar");
    expect(fxEngineLine(false)).toBe("FX engine: Rytm");
  });
});
