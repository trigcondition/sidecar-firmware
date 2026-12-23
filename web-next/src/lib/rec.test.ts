// web-next/src/lib/rec.test.ts
import { describe, expect, it } from "vitest";
import { nextTick, ref } from "vue";
import { REC_GROUPS, asampLines, hms, namePlaceholder, nameToSend, natCmp, pingWhenPaired, recBytesPerSec, recCmd, recDestinations, recLoad, recWarn, sampLines, takeFile, takeNameOk, takeRoots } from "./rec";

describe("rec", () => {
  it("has the old page's 25 channels", () => {
    const ids = REC_GROUPS.flatMap((g) => g.ch.map((c) => c[0])).sort((a, b) => a - b);
    expect(ids).toEqual(Array.from({ length: 25 }, (_, i) => i));
  });
  it("works out what a selection needs", () => {
    expect(recBytesPerSec([0], 24)).toBe(2 * 3 * 48000); // stereo master
    expect(recBytesPerSec([1, 2, 3], 16)).toBe(3 * 2 * 48000);
    expect(recLoad(1024, 2048)).toBe(50);
    expect(recLoad(1024, 0)).toBe(0);
    expect(recWarn(1500, 2000)).toBe(75);
    expect(recWarn(1000, 2000)).toBe(0);
  });
  it("lists destinations and take roots", () => {
    const vols = [{ name: "SD", state: "ok" }, { name: "USB", state: "mounted" }, { name: "USB2", state: "gone" }];
    expect(recDestinations(vols, "SD")).toEqual([{ name: "SD", ok: true }, { name: "USB", ok: true }]);
    expect(recDestinations(vols, "USB2")).toEqual([{ name: "SD", ok: true }, { name: "USB", ok: true }, { name: "USB2", ok: false }]);
    expect(takeRoots(vols)).toEqual([["SD", "/Recordings", ""], ["USB", "/USB/Recordings", "USB:"]]);
  });
  it("names, times and files", () => {
    expect(hms(3725)).toBe("1:02:05");
    expect(takeNameOk("set_1-b") && takeNameOk("") && !takeNameOk("a b") && !takeNameOk("x".repeat(25))).toBe(true);
    expect(["take_10", "take_2", "take_1"].sort(natCmp)).toEqual(["take_1", "take_2", "take_10"]);
    expect(takeFile("03_BD.wav")).toEqual({ nn: 3, ch: "BD" });
    expect(takeFile("notes.txt")).toBeNull();
  });
  it("shows the engine's default name as the placeholder; typing one wins, an emptied field uses the default", () => {
    expect(namePlaceholder("SYRAW-03")).toBe("SYRAW-03");   // shown as the placeholder: emptying the field leaves it empty, and the default is used
    expect(namePlaceholder(undefined)).toBe("auto");   // (no status yet)
    expect(namePlaceholder("")).toBe("auto");
    expect(nameToSend(null)).toBe("auto");
    expect(nameToSend("")).toBe("auto");
    expect(nameToSend(" MY_PAD ")).toBe("MY_PAD");
    expect(asampLines({ src: "fm:0", notes: "c3:c7:3", vel: "100", hold: 1500, tail: 2500, name: nameToSend(null) })).toContain("asamp=name:auto");
  });
  it("builds the command lines", () => {
    expect(recCmd.ch([3, 0, 1])).toBe("rec=ch:0,1,3");
    expect(recCmd.ch([])).toBe("rec=ch:none");
    expect(recCmd.play("USB:take_004", 3)).toBe("play=start:USB:take_004/3");
    expect(sampLines({ src: "in", start: "thr", thr: -30, len: 0, slices: "trans" })).toEqual(["samp=src:in", "samp=start:thr:30", "samp=len:0", "samp=slices:trans", "samp=arm"]);
    expect(asampLines({ src: " fm:0", notes: "c3:c7:3", vel: "100", hold: 1500, tail: 2500, name: "" })).toEqual([
      "asamp=src:fm:0", "asamp=notes:c3:c7:3", "asamp=vel:100", "asamp=hold:1500", "asamp=tail:2500", "asamp=name:auto", "asamp=start",
    ]);
  });
});

describe("pingWhenPaired", () => {
  it("pings once when the pairing arrives after the mount (a reload: paired starts false)", async () => {
    const paired = ref(false);
    let pings = 0;
    const stop = pingWhenPaired(paired, () => void pings++);
    expect(pings).toBe(0);
    paired.value = true;
    await nextTick();
    expect(pings).toBe(1);
    await nextTick();
    expect(pings).toBe(1);   // never repeatedly while it stays paired
    stop();
  });
  it("pings at the mount when already paired, and again only after a false-to-true change", async () => {
    const paired = ref(true);
    let pings = 0;
    const stop = pingWhenPaired(paired, () => void pings++);
    expect(pings).toBe(1);
    paired.value = true;
    await nextTick();
    expect(pings).toBe(1);
    paired.value = false;
    await nextTick();
    expect(pings).toBe(1);
    paired.value = true;
    await nextTick();
    expect(pings).toBe(2);
    stop();
  });
  it("sends nothing after it is stopped (the card unmounted)", async () => {
    const paired = ref(false);
    let pings = 0;
    const stop = pingWhenPaired(paired, () => void pings++);
    stop();
    paired.value = true;
    await nextTick();
    expect(pings).toBe(0);
  });
});
