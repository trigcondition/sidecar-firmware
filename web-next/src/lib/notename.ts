/** Note names as the Rytm shows them: MIDI 0 = C0, 60 = C5, 127 = G10 (the octave is note / 12); sharps only.
 *  core/notename.h is the engine's twin. The SFZ files keep the SFZ standard (C4 = 60); what a page types or shows
 *  follows this. */
const PC = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];

export function noteName(p: number): string {
  const n = Math.min(127, Math.max(0, Math.round(p)));
  return `${PC[n % 12]}${Math.floor(n / 12)}`;
}
