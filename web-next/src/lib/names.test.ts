import { describe, expect, it } from "vitest";
import { RYTM_TRACKS, VOICE_NAMES, VOICE_ORDER } from "./names";
import { SC_TRACKS } from "./mix";
import { TRACKS } from "./voice";

describe("names", () => {
  it("pins core's orders", () => {
    expect(VOICE_NAMES).toEqual(["BD", "BT", "SD", "LT", "CH/OH", "MT/HT", "CY/CB", "RS/CP"]);   // core/voice_name.h
    expect(RYTM_TRACKS).toEqual(["BD", "SD", "RS", "CP", "BT", "LT", "MT", "HT", "CH", "OH", "CY", "CB"]);   // core/keys.cpp
    // the display order is the Rytm's: BD SD RS/CP BT LT MT/HT CH/OH CY/CB
    expect(VOICE_ORDER.map((v) => VOICE_NAMES[v])).toEqual(["BD", "SD", "RS/CP", "BT", "LT", "MT/HT", "CH/OH", "CY/CB"]);
    expect([...VOICE_ORDER].sort()).toEqual([0, 1, 2, 3, 4, 5, 6, 7]);
    expect(TRACKS).toBe(RYTM_TRACKS);
    expect(SC_TRACKS).toBe(RYTM_TRACKS);
  });
});
