<!-- Voices › the eight voices: each one's machine (notemach=V:NAME, the old page's Sound tab), and the drone. -->
<script setup lang="ts">
import { computed, ref } from "vue";
import Card from "../../ui/Card.vue";
import SaveState from "../../ui/SaveState.vue";
import { useSetting } from "../../lib/pending";
import { useSidecar } from "../../lib/useSidecar";
import { VOICE_NAMES, VOICE_ORDER } from "../../lib/names";

const MACHINES = ["plaits", "juno", "daisy", "dsps", "dd", "fm"];
const TRACKS = VOICE_NAMES;   // V1..V8 by their tracks (core/voice_name.h); listed in VOICE_ORDER (the Rytm's track order), every command by the voice's own number
const { status, cmd, paired } = useSidecar();
const st = computed(() => (status.value ?? {}) as Record<string, any>);
const mach = TRACKS.map((_, v) =>
  useSetting<string>(status, { read: () => (st.value.machines?.[v] as string | undefined)?.toLowerCase(), toCmd: (m) => `notemach=${v}:${m}`, send: cmd }),
);
const drone = useSetting<number>(status, { read: () => st.value.drone, toCmd: (d) => (d < 0 ? "drone=off" : d === 8 ? "drone=all" : `drone=${d}`), send: cmd });
const sel = ref(0);
</script>

<template>
  <Card label="Voices">
    <ul class="voices">
      <li v-for="v in VOICE_ORDER" :key="v" :class="{ sel: sel === v }" :title="`V${v + 1}`">
        <span class="num id">{{ TRACKS[v] }}</span>
        <label :for="`m${v}`" class="visually-hidden">{{ TRACKS[v] }} machine</label>
        <select :id="`m${v}`" :value="mach[v].value.value ?? ''" :disabled="!paired" @change="mach[v].set(($event.target as HTMLSelectElement).value)" @focus="sel = v">
          <option v-if="!MACHINES.includes(mach[v].value.value ?? '')" :value="mach[v].value.value ?? ''">{{ (mach[v].value.value ?? "–").toUpperCase() }}</option>
          <option v-for="m in MACHINES" :key="m" :value="m">{{ m.toUpperCase() }}</option>
        </select>
        <SaveState :state="mach[v].state.value" :msg="mach[v].msg.value" />
      </li>
    </ul>
    <div class="row">
      <label for="drone" class="label">Drone</label>
      <select id="drone" :value="drone.value.value ?? -1" :disabled="!paired" @change="drone.set(+($event.target as HTMLSelectElement).value)">
        <option :value="-1">Off</option>
        <option v-for="v in VOICE_ORDER" :key="v" :value="v">{{ TRACKS[v] }}</option>
        <option :value="8">All voices</option>
      </select>
      <SaveState :state="drone.state.value" :msg="drone.msg.value" />
    </div>
  </Card>
</template>

<style scoped>
/* the eight voices in one row where they fit, else 4 + 4, else 2 a row: never 7 + 1 */
.voices { list-style: none; margin: 0; padding: 0; display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 0.5rem; }
@media (min-width: 40rem) { .voices { grid-template-columns: repeat(4, minmax(0, 1fr)); } }
@media (min-width: 64rem) { .voices { grid-template-columns: repeat(8, minmax(0, 1fr)); } }
.voices select { min-width: 0; width: 100%; }
.voices li { min-width: 0; border: 1px solid var(--border); border-radius: var(--radius-control); padding: 0.5rem; display: flex; flex-direction: column; gap: 0.25rem; }
.voices li.sel { border-color: var(--accent); }
.id { font-size: 1.25rem; }
.row { display: flex; flex-wrap: wrap; align-items: center; gap: 0.5rem; }
</style>
