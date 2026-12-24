// The offload card: rendered from /status "scmode" with the real component (server renderer, no DOM).
import { createSSRApp, ref } from "vue";
import { renderToString } from "vue/server-renderer";
import { describe, expect, it, vi } from "vitest";

const status = ref<Record<string, unknown> | null>(null);
const cmd = vi.fn(async () => undefined);
vi.mock("../../lib/useSidecar", () => ({ useSidecar: () => ({ status, cmd, paired: ref(true) }) }));

import SidecarModeCard from "./SidecarModeCard.vue";

async function html(st: Record<string, unknown> | null): Promise<string> {
  status.value = st;
  return renderToString(createSSRApp(SidecarModeCard));
}
const mode = (m: Record<string, unknown>) => ({ scmode: { fxOk: true, samples: false, fx: false, tracks: 0, default: { samples: false, fx: false }, locked: false, extras: false, rytm: { want: 0, can: 0, excl: 0, on: 0, state: "off" }, ...m } });

describe("SidecarModeCard", () => {
  it("says the build has no offload switches", async () => {
    expect(await html({})).toContain("has no offload switches");
  });
  it("shows both switches off and the default off, nothing disabled", async () => {
    const h = await html(mode({}));
    expect(h).toContain("Sample offload");
    expect(h).toContain("FX engine: Sidecar");   // (the box: ticked, the Sidecar plays the Rytm's delay and reverb)
    expect(h).toContain("FX engine: Rytm");      // (the state line: what plays now)
    expect(h).not.toContain("FX offload");
    expect(h).toContain("Off: the Rytm plays its own samples");
    // no sample capability: both sample boxes disabled (the stored value still shown), the intro never promises samples
    expect(h.match(/<input[^>]*name="(sample-offload|default-samples)"[^>]*>/g)!.every((i) => i.includes("disabled"))).toBe(true);
    expect(h.match(/<input[^>]*name="(fx-offload|default-fx)"[^>]*>/g)!.some((i) => i.includes("disabled"))).toBe(false);
    expect(h).not.toContain("play the Rytm's samples");
    expect(h.match(/Needs a newer Rytm build\./g)?.length).toBe(1);   // the page's words, per switch, on or off: FX
    expect(h.match(/Not available yet\./g)?.length).toBe(1);          // ... and the samples (no Rytm mod has them in 0.6.0)
  });
  it("shows 'needs a newer Rytm build' on both switches that are on while the Rytm has no capability bits", async () => {
    const h = await html(mode({ samples: true, fx: true, rytm: { want: 3, can: 0, excl: 0, on: 0, state: "needs build" } }));
    expect(h.match(/Needs a newer Rytm build\./g)?.length).toBe(1);
    expect(h.match(/Not available yet\./g)?.length).toBe(1);
  });
  it("lists the 12 tracks that can be kept on the Rytm", async () => {
    const h = await html(mode({ samples: true, tracks: 5 }));
    expect(h).toContain("Keep on the Rytm");
    expect(h.match(/name="keep-/g)?.length).toBe(12);
  });
  it("shows a locked project and disables the switches", async () => {
    const h = await html(mode({ samples: true, fx: true, locked: true }));
    expect(h).toContain("saved by a newer Sidecar");
    expect(h).toContain("disabled");
  });
  it("shows the Rytm samples line, a bar while pulling and PAUSED: PLAYING, only while the store runs", async () => {
    const rs = { active: true, done: 37, total: 112, held: 30, toolong: 0, failed: 0, pct: 33, pulling: true, paused: false, why: "" };
    const h = await html(mode({ samples: true, rsamples: rs }));
    expect(h).toContain("RYTM SAMPLES 37 / 112");
    expect(h).toMatch(/<progress[^>]*value="33"[^>]*max="100"/);
    const p = await html(mode({ samples: true, rsamples: { ...rs, paused: true, why: "PLAYING", pulling: false } }));
    expect(p).toContain("PAUSED: PLAYING");
    expect(p).not.toContain("<progress");
    expect(await html(mode({ samples: true }))).not.toContain("RYTM SAMPLES");
    expect(await html(mode({ samples: true, rsamples: { ...rs, active: false } }))).not.toContain("RYTM SAMPLES");
  });
  it("shows the built-in default as it is (FX offload ticked) and the project's open question", async () => {
    const h = await html(mode({ fx: true, default: { samples: false, fx: true, explicit: false }, notice: true }));
    expect(h.match(/<input[^>]*name="default-fx"[^>]*>/)![0]).toContain("checked");
    expect(h.match(/<input[^>]*name="default-samples"[^>]*>/)![0]).not.toContain("checked");
    expect(h).toContain("built-in");
    expect(h).toContain("PROJECT page");
    const e = await html(mode({ default: { samples: false, fx: false, explicit: true } }));
    expect(e).not.toContain("built-in");
    expect(e).not.toContain("PROJECT page");
  });
  it("says FX OFFLOAD changes only while stopped", async () => {
    expect(await html(mode({}))).toContain("only while the Rytm is stopped");
  });
  it("disables both FX boxes while the Rytm plays and says why; the sample boxes follow the capability", async () => {
    const h = await html(mode({ fxOk: false }));
    expect(h).toContain("Stop the Rytm to change the FX engine.");
    const fx = h.match(/<input[^>]*name="(fx-offload|default-fx)"[^>]*>/g) ?? [];
    expect(fx.length).toBe(2);
    for (const i of fx) expect(i).toContain("disabled");
    expect(h.match(/<input[^>]*name="sample-offload"[^>]*>/)![0]).toContain("disabled");   // (no capability: disabled)
    const cap = await html(mode({ rytm: { want: 0, can: 3, excl: 0, on: 0, state: "off" } }));
    expect(cap.match(/<input[^>]*name="sample-offload"[^>]*>/)![0]).not.toContain("disabled");
    expect(cap).toMatch(/play the Rytm(&#39;|')s samples/);
    expect(await html(mode({}))).not.toContain("Stop the Rytm to change");
  });
  it("names the kit's LFO 2 rows on: active with FX offload on, saved and waiting with it off", async () => {
    const lf2 = { cap: 1, kit: 7, gate: 1, st: { known: 0, fl: 0, run: 0, why: 0 }, refused: 0, t: [], act: [[0, "VOL"], [12, "MIX"]] };
    expect(await html({ ...mode({ fx: true }), lf2 })).toContain("LFO 2 active on T1 (VOL), FX (MIX)");
    const off = await html({ ...mode({ fx: false }), lf2 });
    expect(off).toContain("LFO 2 rows saved, they run only with FX engine: Sidecar");
    expect(off).not.toContain("LFO 2 active");
    expect(await html({ ...mode({ fx: true }), lf2: { ...lf2, act: [] } })).not.toContain("LFO 2");
    expect(await html({ ...mode({ fx: true }), lf2: { ...lf2, cap: 0 } })).not.toContain("LFO 2 active");   // no LFO 2 or no link
  });
});
