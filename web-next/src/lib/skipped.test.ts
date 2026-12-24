// web-next/src/lib/skipped.test.ts
import { describe, expect, it } from "vitest";
import { CLIPPED_NOTE, listClipped, skippedPackages, skippedText } from "./skipped";

describe("skippedPackages", () => {
  it("reads the plugins row's over and skipped", () => {
    const rows = [{ t: "plugin", id: "a" }, { t: "plugins", n: 32, over: 3, skipped: ["z1.rmp: over the limit of 32 packages", "dup.rmp: duplicate id of a.rmp"] }];
    expect(skippedPackages(rows)).toEqual({ total: 3, names: ["z1.rmp: over the limit of 32 packages", "dup.rmp: duplicate id of a.rmp"], more: 1 });
  });
  it("is empty without the fields (an older build, or nothing skipped)", () => {
    expect(skippedPackages([{ t: "plugins", n: 2 }])).toEqual({ total: 0, names: [], more: 0 });
    expect(skippedPackages([])).toEqual({ total: 0, names: [], more: 0 });
  });

  it("words the warning with the names and the rest", () => {
    expect(skippedText({ total: 3, names: ["a.rmp: over", "b.rmp: dup"], more: 1 })).toBe("3 packages on the card not used: a.rmp: over; b.rmp: dup (and 1 more)");
    expect(skippedText({ total: 1, names: ["a.rmp: over"], more: 0 })).toBe("1 package on the card not used: a.rmp: over");
  });
  it("has no dangling colon or '(and N more)' when the names were left out (the status was made smaller)", () => {
    const s = skippedPackages([{ t: "plugins", n: 32, over: 11 }]);
    expect(s).toEqual({ total: 11, names: [], more: 11 });
    expect(skippedText(s)).toBe("11 packages on the card not used");
    expect(skippedText({ total: 1, names: [], more: 1 })).toBe("1 package on the card not used");
  });
  it("keeps names as plain text (nothing is turned into markup here)", () => {
    const t = skippedText(skippedPackages([{ t: "plugins", over: 1, skipped: ["<img src=x onerror=alert(1)>.rmp: over"] }]));
    expect(t).toBe("1 package on the card not used: <img src=x onerror=alert(1)>.rmp: over");
  });
  it("knows the short clipped row", () => {
    expect(listClipped([{ t: "plugins", n: 32, clipped: true }, { t: "mem_end" }])).toBe(true);
    expect(listClipped([{ t: "plugins", n: 32 }])).toBe(false);
    expect(listClipped([{ t: "plugins", n: 32, clipped: "yes" }])).toBe(false);
    expect(listClipped([])).toBe(false);
    expect(CLIPPED_NOTE).toMatch(/too long to show/);
  });
});
