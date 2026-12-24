// web-next/src/lib/box-host.test.ts - two boxes on USB: the box in use is the row with role "host" (pi/engine/box_list.h: the
// box the Sidecar serves). The rows come sorted by type id, and "on" only says plugged in, so the first "on" may be another box.
import { describe, expect, it } from "vitest";
import { boxInUse, has } from "./box";
import { boxName } from "./tiles";

const rytm = { key: "1-2", id: 1, n: 1, name: "Elektron Analog Rytm MKII", role: "host", on: 1, tracks: 12, voices: 8, params: 16, feat: 1023, state: "/.rytm" };
const a4 = { key: "3-2", id: 3, n: 1, name: "Elektron Analog Four MKII", role: "host", on: 1, tracks: 6, voices: 4, params: 16, feat: 33, state: "/.a4" };
const stock = { key: "0-1", id: 0, n: 1, name: "Elektron Digitone II", role: "other", on: 1 };   // no profile: no feat

describe("the box in use with two boxes on USB", () => {
  it("is the Rytm, also when a stock box is listed before it", () => {
    const st = { boxes: [stock, rytm] };
    expect(boxInUse(st)?.id).toBe(1);
    for (const f of ["userslots", "sendfx", "pools", "project", "patterns", "remoteui", "fxin"] as const) expect(has(st, f)).toBe(true);
    expect(boxName(st)).toBe("Rytm");
  });
  it("is the A4 when a Rytm beside it is the spare", () => {
    const st = { boxes: [{ ...rytm, role: "spare" }, a4] };
    expect(boxInUse(st)?.id).toBe(3);
    expect(has(st, "patterns")).toBe(false);
    expect(boxName(st)).toBe("Analog Four");
  });
  it("stays the served box while it is unplugged and another one is plugged in", () => {
    const st = { boxes: [stock, { ...rytm, key: "1-0", on: 0 }] };
    expect(boxInUse(st)?.id).toBe(1);
    expect(boxName(st)).toBe("Rytm");
  });
  it("is the first one plugged in when no row says host, and none when no box is reported", () => {
    expect(boxInUse({ boxes: [{ ...stock, on: 0 }, { ...rytm, role: "" }] })?.id).toBe(1);
    expect(boxInUse({ boxes: [] })).toBeNull();
    expect(boxInUse(null)).toBeNull();
    expect(has({}, "patterns")).toBe(true);
    expect(boxName({})).toBe("Rytm");
  });
});
