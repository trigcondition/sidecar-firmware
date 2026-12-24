// The LFO 2 card: the kit's rows on in words (0.6.1), rendered with the real component (server renderer, no DOM).
import { createSSRApp, h } from "vue";
import { renderToString } from "vue/server-renderer";
import { describe, expect, it } from "vitest";
import RytmLfo2Card from "./RytmLfo2Card.vue";
import { LFO2_DST_OFF, type Lfo2 } from "../../lib/lfo2";

function lf2(act: [number, string][], gate = 1): Lfo2 {
  const t = Array.from({ length: 13 }, () => [4, 0, 0, LFO2_DST_OFF, 48, 0, 0, 0]);
  t[0] = [4, 4, 1, 37, 48, 0, 0, -64];
  return { cap: 1, kit: 7, lk: 0, gate, st: { known: 0, fl: 0, run: 0, why: 0 }, refused: 0, t, act };
}
const html = (l: Lfo2, fxOn?: boolean) => renderToString(createSSRApp({ render: () => h(RytmLfo2Card, { track: 0, lf2: l, disabled: false, fxOn }) }));

describe("RytmLfo2Card", () => {
  it("names the rows on with FX OFFLOAD on", async () => {
    expect(await html(lf2([[0, "VOL"], [12, "MIX"]]), true)).toContain("LFO 2 active on T1 (VOL), FX (MIX)");
  });
  it("says they are saved and wait while FX OFFLOAD is off", async () => {
    const s = await html(lf2([[0, "VOL"]], 0), false);
    expect(s).toContain("LFO 2 rows saved, they run only with FX engine: Sidecar");
    expect(s).not.toContain("LFO 2 active");
  });
  it("goes by the gate when the Pi has no FX OFFLOAD word, and says nothing without rows", async () => {
    expect(await html(lf2([[0, "VOL"]], 1))).toContain("LFO 2 active on T1 (VOL)");
    expect(await html(lf2([], 1), true)).not.toContain("LFO 2 active");
  });
});
