// the eight Sidecar voices' names, indexed by voice (V1..V8 = 0..7): the tracks that play each one (core/voice_name.h)
export const VOICE_NAMES = ["BD", "BT", "SD", "LT", "CH/OH", "MT/HT", "CY/CB", "RS/CP"];
// the Rytm's twelve tracks' names, indexed by track (T1..T12 = 0..11), in the Rytm's order (core/keys.cpp kTrackNames)
export const RYTM_TRACKS = ["BD", "SD", "RS", "CP", "BT", "LT", "MT", "HT", "CH", "OH", "CY", "CB"];
// the order the web lists the eight voices in: the Rytm's track order BD SD RS/CP BT LT MT/HT CH/OH CY/CB, as indexes into
// VOICE_NAMES (V1 V3 V8 V2 V4 V6 V5 V7). Display only: every command, level and id keeps the voice's own number.
export const VOICE_ORDER = [0, 2, 7, 1, 3, 5, 4, 6];
