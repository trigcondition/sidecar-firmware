<!-- Voices › Modulation › LFO 2 (core/mod/rytm_lfo2.h): the Rytm's own LFO a second time on the shown track, its eight
     settings as the Rytm's LFO page has them (destination, wave, mode, multiplier, speed, fade, start phase, depth), saved
     with the kit. The Rytm runs it while FX OFFLOAD is on; greyed on a Rytm build without LFO 2. -->
<script setup lang="ts">
import { computed } from "vue";
import Fader from "../../ui/Fader.vue";
import { LFO2_DST_OFF, LFO2_MODES, LFO2_MULS, LFO2_TITLE, LFO2_WAVES, lfo2ActiveText, lfo2Cmd, lfo2Destinations, lfo2Saved, lfo2State, lfo2Track, lfo2Values, type Lfo2, type Lfo2Key } from "../../lib/lfo2";

// fxOn: the project's FX OFFLOAD (/status scmode.fx; an older Pi: the gate), for the kit's rows on in words
const props = defineProps<{ track: number; lf2: Lfo2; disabled: boolean; fxOn?: boolean }>();
const emit = defineEmits<{ cmd: [string] }>();
const v = computed(() => lfo2Values(props.lf2, props.track));
const off = computed(() => v.value.dst === LFO2_DST_OFF);
const dests = computed(() => lfo2Destinations(props.lf2, props.track, v.value.dst));
const locked = computed(() => props.disabled || !props.lf2.cap);
const id = computed(() => `l2${props.track}`);
function set(key: Lfo2Key, x: number) {
  emit("cmd", key === "dst" && x === LFO2_DST_OFF ? lfo2Cmd.off(props.track) : lfo2Cmd.set(props.track, key, x));
}
const signed = (x: number) => (x > 0 ? `+${x}` : `${x}`);
const active = computed(() => lfo2ActiveText(props.lf2, props.fxOn ?? !!props.lf2.gate));
</script>

<template>
  <section class="lfo2" :class="{ off, nocap: !lf2.cap }" :aria-label="`${lfo2Track(track)} ${LFO2_TITLE}`">
    <div class="head">
      <span class="num id">{{ LFO2_TITLE }}</span>
      <span class="small" role="status">{{ lfo2State(lf2, track) }}</span>
    </div>
    <p v-if="active" class="small active" role="status">{{ active }}</p>
    <div class="row">
      <label :for="`${id}d`" class="label">Destination</label>
      <select :id="`${id}d`" :value="v.dst" :disabled="locked" @change="set('dst', +($event.target as HTMLSelectElement).value)">
        <option v-for="d in dests" :key="d.v" :value="d.v">{{ d.name }}</option>
      </select>
    </div>
    <template v-if="!off">
      <div class="row">
        <label :for="`${id}w`" class="label">Wave</label>
        <select :id="`${id}w`" :value="v.wav" :disabled="locked" @change="set('wav', +($event.target as HTMLSelectElement).value)">
          <option v-for="(w, i) in LFO2_WAVES" :key="w" :value="i">{{ w }}</option>
        </select>
        <label :for="`${id}m`" class="label">Mode</label>
        <select :id="`${id}m`" :value="v.mod" :disabled="locked" @change="set('mod', +($event.target as HTMLSelectElement).value)">
          <option v-for="(m, i) in LFO2_MODES" :key="m" :value="i">{{ m }}</option>
        </select>
        <label :for="`${id}x`" class="label">Multiplier</label>
        <select :id="`${id}x`" :value="v.mul" :disabled="locked" @change="set('mul', +($event.target as HTMLSelectElement).value)">
          <option v-for="(m, i) in LFO2_MULS" :key="m" :value="i">{{ m }}</option>
        </select>
      </div>
      <Fader label="Speed" :model-value="v.spd" :min="-64" :max="63" :format="signed" :disabled="locked" @commit="(x: number) => set('spd', x)" />
      <Fader label="Depth" :model-value="v.dep" :min="-64" :max="63" :format="signed" :disabled="locked" @commit="(x: number) => set('dep', x)" />
      <Fader label="Fade" :model-value="v.fad" :min="-64" :max="63" :format="signed" :disabled="locked" @commit="(x: number) => set('fad', x)" />
      <Fader label="Start phase" :model-value="v.sph" :min="0" :max="127" :disabled="locked" @commit="(x: number) => set('sph', x)" />
    </template>
    <p class="small">{{ lfo2Saved(lf2) }}</p>
  </section>
</template>

<style scoped>
.lfo2 { border: 1px solid var(--border); border-radius: var(--radius-control); padding: 0.75rem; display: flex; flex-direction: column; gap: 0.5rem; min-width: 0; }
.lfo2.off { opacity: 0.85; }
.lfo2.nocap { opacity: 0.6; }
.head { display: flex; flex-wrap: wrap; align-items: baseline; gap: 0.75rem; }
.id { font-size: 1.125rem; }
.active { margin: 0; font-weight: 600; }
.row { display: flex; flex-wrap: wrap; align-items: center; gap: 0.5rem; }
</style>
