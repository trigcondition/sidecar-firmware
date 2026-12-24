// web-next/src/lib/notename.test.ts - the note names, the Rytm's way (core/notename.h is the engine's twin).
import { describe, expect, it } from "vitest";
import { noteName } from "./notename";

describe("notename", () => {
  it("names the notes as the Rytm does: MIDI 0 = C0, 60 = C5", () => {
    const want: [number, string][] = [[0, "C0"], [1, "C#0"], [12, "C1"], [36, "C3"], [59, "B4"], [60, "C5"], [61, "C#5"], [120, "C10"], [127, "G10"]];
    for (const [n, s] of want) expect(noteName(n)).toBe(s);
    expect(noteName(-5)).toBe("C0");
    expect(noteName(200)).toBe("G10");
  });
});
