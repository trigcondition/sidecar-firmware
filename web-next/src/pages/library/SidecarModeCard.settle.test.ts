// The offload card's re-read: after a switch's command the box shows the Pi's value again, so a switch the Pi refused never
// stays ticked (SidecarModeCard.vue send()). Vitest renders components for the server (no events), so the test takes the
// real component's own send() out of its setup state and calls it with a box ticked by the user and the Pi's state unchanged.
import { createSSRApp, ref } from "vue";
import { renderToString } from "vue/server-renderer";
import { describe, expect, it, vi } from "vitest";

const status = ref<Record<string, unknown> | null>(null);
const cmd = vi.fn(async (_line: string) => undefined);
vi.mock("../../lib/useSidecar", () => ({ useSidecar: () => ({ status, cmd, paired: ref(true) }) }));
import SidecarModeCard from "./SidecarModeCard.vue";

type Send = (line: string, ev?: unknown, now?: () => boolean) => Promise<void>;
async function cardSend(): Promise<Send> {
  let send: Send | undefined;
  const app = createSSRApp(SidecarModeCard);
  app.mixin({ created(this: { $: { setupState?: { send?: Send } } }) { send = send ?? this.$.setupState?.send; } });
  await renderToString(app);
  expect(send).toBeTypeOf("function");
  return send!;
}
const state = { fxOk: true, samples: false, fx: false, tracks: 0, default: { samples: false, fx: false }, locked: false, extras: false, rytm: { want: 0, can: 0, excl: 0, on: 0, state: "off" } };

describe("SidecarModeCard re-read", () => {
  it("sets the box back to the Pi's value after its command (a refused switch does not stay ticked)", async () => {
    status.value = { scmode: { ...state } };
    const send = await cardSend();
    const box = { checked: true };   // the user ticked it; the command succeeds, the Pi's state stays off
    await send("scmode=samples", { target: box }, () => false);
    expect(box.checked).toBe(false);
    const on = { checked: false };   // and the other way round: a box the user cleared stays on when the Pi kept it on
    await send("scmode=off", { target: on }, () => true);
    expect(on.checked).toBe(true);
    expect(cmd).toHaveBeenCalledTimes(2);
  });
  it("sets it back also when the command failed", async () => {
    status.value = { scmode: { ...state } };
    const send = await cardSend();
    cmd.mockRejectedValueOnce(new Error("refused"));
    const box = { checked: true };
    await send("scmode=fx", { target: box }, () => false);
    expect(box.checked).toBe(false);
  });
});
