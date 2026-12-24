// web-next/src/lib/clip.test.ts
import { afterEach, describe, expect, it, vi } from "vitest";
import { copyText } from "./clip";

// a document that has a body to hold the hidden textarea, and an execCommand that says whether it copied
function fakeDoc(copied: boolean) {
  const ta = { value: "", style: {} as Record<string, string>, setAttribute: vi.fn(), focus: vi.fn(), select: vi.fn(), setSelectionRange: vi.fn() };
  const doc = {
    createElement: vi.fn(() => ta),
    body: { appendChild: vi.fn(), removeChild: vi.fn() },
    execCommand: vi.fn(() => copied),
  };
  vi.stubGlobal("document", doc);
  return { ta, doc };
}

describe("copyText", () => {
  afterEach(() => vi.unstubAllGlobals());

  it("uses the Clipboard API when the page has it", async () => {
    const writeText = vi.fn(async () => undefined);
    vi.stubGlobal("navigator", { clipboard: { writeText } });
    const { doc } = fakeDoc(true);
    expect(await copyText("12 us")).toBe("clipboard");
    expect(writeText).toHaveBeenCalledWith("12 us");
    expect(doc.execCommand).not.toHaveBeenCalled();
  });

  it("copies through a hidden textarea over plain http, where navigator.clipboard is undefined", async () => {
    vi.stubGlobal("navigator", {});
    const { ta, doc } = fakeDoc(true);
    expect(await copyText("12 us")).toBe("command");
    expect(ta.value).toBe("12 us");
    expect(doc.execCommand).toHaveBeenCalledWith("copy");
    expect(doc.body.appendChild).toHaveBeenCalledWith(ta);
    expect(doc.body.removeChild).toHaveBeenCalledWith(ta);
  });

  it("falls back to the textarea when the Clipboard API rejects", async () => {
    vi.stubGlobal("navigator", { clipboard: { writeText: vi.fn(async () => { throw new DOMException("denied", "NotAllowedError"); }) } });
    const { doc } = fakeDoc(true);
    expect(await copyText("x")).toBe("command");
    expect(doc.execCommand).toHaveBeenCalledWith("copy");
  });

  it("says manual when the copy command fails too, and leaves nothing in the page", async () => {
    vi.stubGlobal("navigator", {});
    const { doc, ta } = fakeDoc(false);
    expect(await copyText("x")).toBe("manual");
    expect(doc.body.removeChild).toHaveBeenCalledWith(ta);
  });
});
