import { describe, expect, it } from "vitest";
import { startLine } from "./projects";

describe("an import that a start finished", () => {
  const msg = "an import from before was finished at this start: files it replaced, or could not place, are in /Bundles/kept-1";
  it("is said while no job runs", () => {
    expect(startLine({ phase: "IDLE", msg })).toBe("An import from before was finished at this start: files it replaced, or could not place, are in /Bundles/kept-1.");
  });
  it("is not said for a job, nor for an old job's message", () => {
    expect(startLine({ phase: "COPY", msg })).toBe("");
    expect(startLine({ phase: "IDLE", msg: "imported to slot 009 (ar perc)" })).toBe("");
    expect(startLine({ phase: "IDLE" })).toBe("");
    expect(startLine(null)).toBe("");
  });
});
