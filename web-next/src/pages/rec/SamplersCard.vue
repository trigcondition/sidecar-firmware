<!-- Rec › the sampler (one take into /Samples/<project>/, trimmed, sliced) and the auto-sampler (a source played over
     notes and velocities into an instrument); core/samp, the old page's Record tab. -->
<script setup lang="ts">
import { computed, onUnmounted, ref, watch } from "vue";
import Card from "../../ui/Card.vue";
import { noteName } from "../../lib/notename";
import { useSidecar } from "../../lib/useSidecar";
import { VOICE_NAMES, VOICE_ORDER } from "../../lib/names";
import { ASAMP_STATES, SAMP_STATES, asampLines, namePlaceholder, nameToSend, pingWhenPaired, sampLines, type AsampSettings, type SampSettings } from "../../lib/rec";

const { status, cmd, paired } = useSidecar();
const st = computed(() => (status.value ?? {}) as Record<string, any>);
const s = computed(() => st.value.samp as Record<string, any> | undefined);
const a = computed(() => st.value.asamp as Record<string, any> | undefined);
// track:1..8 = the Rytm's eight stems in their order (core/samp/sampler.cpp); voice:1..8 = the Sidecar voices
const SOURCES: [string, string][] = [["in", "AUDIO IN L/R"], ["main", "MAIN (resample)"], ...["BD", "SD", "RS/CP", "BT", "LT", "MT/HT", "CH/OH", "CY/CB"].map((n, i) => [`track:${i + 1}`, n] as [string, string]),
  ...VOICE_ORDER.map((i) => [`voice:${i + 1}`, `Sidecar voice ${VOICE_NAMES[i]}`] as [string, string])];
const smp = ref<SampSettings>({ src: "in", start: "now", thr: -30, len: 0, slices: "trans" });
const as = ref<AsampSettings>({ src: "fm:0", notes: "c3:c7:3", vel: "100", hold: 1500, tail: 2500, name: "" });
const msg = ref("");
// the name: the engine's generated default (<BASE>-NN, status asamp.defaultName) until the user types one; the source goes to the engine as it is
// typed, so the default follows it (the engine is the one generator)
const nameEdited = ref<string | null>(null);
let srcTimer: ReturnType<typeof setTimeout> | undefined;
watch(() => as.value.src, (v) => {
  clearTimeout(srcTimer);
  if (paired.value && v.trim()) srcTimer = setTimeout(() => void cmd(`asamp=src:${v.trim()}`).catch(() => undefined), 400);
});
// the engine scans the card for the default's number when the sampler is looked at: once here when the card opens (a console "asamp"),
// when the source changes (above) and at the start; the card does not ask again while it stays open. A reload mounts it unpaired, so the
// ping goes when the pairing arrives (the watch stops with the card)
pingWhenPaired(paired, () => void cmd("asamp").catch(() => undefined));
onUnmounted(() => clearTimeout(srcTimer));
async function startAsamp() {
  const lines = asampLines({ ...as.value, name: nameToSend(nameEdited.value) });
  nameEdited.value = null;   // the next run's default is shown again
  await run(lines);
}
async function run(lines: string[]) {
  msg.value = "";
  try {
    for (const l of lines) await cmd(l);
  } catch (e) {
    msg.value = (e as Error).message;
  }
}
</script>

<template>
  <Card label="Sample">
    <div class="grid">
      <label>Source <select v-model="smp.src"><option v-for="[v, n] in SOURCES" :key="v" :value="v">{{ n }}</option></select></label>
      <label>Start <select v-model="smp.start"><option value="now">now</option><option value="thr">at a threshold</option><option value="play">the Rytm's PLAY</option><option value="bar">its next bar</option></select></label>
      <label v-if="smp.start === 'thr'">Threshold (dB) <input v-model.number="smp.thr" type="number" min="-90" max="0" /></label>
      <label>Length in bars (0 free) <input v-model.number="smp.len" type="number" min="0" max="64" /></label>
      <label>Slices <select v-model="smp.slices"><option value="trans">at transients</option><option value="grid:16">grid of 16</option><option value="grid:8">grid of 8</option><option value="off">none</option></select></label>
    </div>
    <div class="row">
      <button type="button" :disabled="!paired" @click="run(sampLines(smp))"><span aria-hidden="true">● </span>Arm / record</button>
      <button type="button" :disabled="!paired" @click="run(['samp=stop'])"><span aria-hidden="true">■ </span>Stop</button>
      <span v-if="s" role="status">
        {{ SAMP_STATES[s.state] ?? "?" }}<template v-if="s.state === 2"> <span class="num">{{ (s.ms / 1000).toFixed(1) }}</span> s</template><template v-if="s.bpm"> · {{ s.bpm }} bpm</template>
        <template v-if="s.wav"> · last {{ s.wav }} ({{ s.nSlices }} slices)</template><template v-if="s.error"> · <span class="warm">{{ s.error }}</span></template>
      </span>
    </div>
    <p class="small">One take into /Samples/&lt;project&gt;/ (24-bit), trimmed and normalised, sliced; MULTISAMPLE lists it at once.</p>
  </Card>

  <Card label="Auto-sampler">
    <div class="grid">
      <label>Source <input v-model="as.src" autocomplete="off" spellcheck="false" aria-describedby="as-help" /></label>
      <label>Notes <input v-model="as.notes" autocomplete="off" spellcheck="false" /></label>
      <label>Velocities <input v-model="as.vel" autocomplete="off" spellcheck="false" /></label>
      <label>Hold (ms) <input v-model.number="as.hold" type="number" min="10" /></label>
      <label>Release (ms) <input v-model.number="as.tail" type="number" min="0" /></label>
      <label>Name <input :value="nameEdited ?? ''" :placeholder="namePlaceholder(a?.defaultName)" autocomplete="off" @input="nameEdited = ($event.target as HTMLInputElement).value" /></label>
    </div>
    <p id="as-help" class="small">Source: fm:PAT, juno:PAT, voice:V, track:T[:CH][:chro][:main][:hold=MS] (BD..CB as 1..12; :main records the main out L+R with the other tracks muted, :hold=MS the quiet that ends its tail), ext[:usb|dev|rytm][:CH] (an external synth: MIDI out, AUDIO IN). Notes: LO:HI[:STEP] named as on the Rytm (C0 = MIDI 0, C5 = 60: c3:c7:3 is 36 to 84 every 3 semitones) or as MIDI numbers.</p>
    <div class="row">
      <button type="button" :disabled="!paired" @click="startAsamp">Start</button>
      <button type="button" :disabled="!paired" @click="run(['asamp=cancel'])">Cancel</button>
      <template v-if="a">
        <progress :value="a.total ? a.done : 0" :max="a.total || 1" :aria-label="`Auto-sampler ${a.done} of ${a.total}`" />
        <span role="status">{{ ASAMP_STATES[a.state] ?? "?" }}<template v-if="a.state === 1 || a.state === 2"> {{ a.label }}<template v-if="a.hi !== undefined"> (notes {{ noteName(a.lo) }}..{{ noteName(a.hi) }})</template></template><template v-if="a.mutesUnknown"> · <span class="warm">MUTES NOT KNOWN: mute the other tracks yourself</span></template><template v-if="a.silent?.length"> · silent {{ a.silent.map(noteName).join(" ") }}<template v-if="a.silentMore"> +{{ a.silentMore }}</template></template><template v-if="a.sfz"> · {{ a.sfz }} ({{ a.written }} samples)</template><template v-if="a.error"> · <span class="warm">{{ a.error }}</span></template></span>
      </template>
    </div>
    <p v-if="msg" class="small warm" role="status">{{ msg }}</p>
  </Card>
</template>

<style scoped>
.grid { display: grid; grid-template-columns: repeat(auto-fill, minmax(min(100%, 13rem), 1fr)); gap: 0.5rem 1rem; }
.grid label { display: flex; flex-direction: column; gap: 0.25rem; }
.row { display: flex; flex-wrap: wrap; align-items: center; gap: 0.5rem; }
progress { width: 8rem; accent-color: var(--accent); }
</style>
