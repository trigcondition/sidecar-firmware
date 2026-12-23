<!-- web-next/src/pages/mix/MixerTab.vue - Mix > Mixer, as the approved sketch: 12 strips (the voices in the Rytm's track order, V1..V8 inside, B1..B3 buses,
     M master) with their POST EQ curves, inserts, meters (the "levels" topic) and levels; the selected strip's detail
     below. -->
<script setup lang="ts">
import { computed, ref } from "vue";
import Card from "../../ui/Card.vue";
import StripView from "./StripView.vue";
import StripDetail from "./StripDetail.vue";
import { mixCmd, mixerOrder, stripIndex, strips } from "../../lib/mix";
import { useSidecar } from "../../lib/useSidecar";
import { useSend } from "../../lib/useSend";
import { dbText } from "../../lib/status";

const { status, levels, paired } = useSidecar();
const send = useSend();
const st = computed(() => (status.value ?? null) as Record<string, any> | null);
const all = computed(() => strips(st.value, levels.value?.strips));
// shown in the Rytm's track order; sel, the fader and the command stay on the strip's own place (the voice's own number)
const shown = computed(() => mixerOrder(all.value));
const sel = ref(0);
// the detail from the status only: the meters (20 a second) would redraw its dropdowns while one is open (Firefox
// drops the pick)
const selected = computed(() => strips(st.value)[sel.value]);
const mfx = computed(() => st.value?.ins?.mfx as Record<string, any> | undefined);
const hasIns = computed(() => !!st.value?.ins);
const master = computed(() => (levels.value ? Math.max(...levels.value.master) : null));
// a strip's fader: a voice's OUT level, the master's MFX level, none for a bus
const faderOf = (i: number) => (i < 8 ? all.value[i].out?.lev ?? null : i === 11 ? mfx.value?.lev ?? null : null);
function setLevel(i: number, v: number) {
  send(i < 8 ? mixCmd.out(all.value[i], "lev", v) : mixCmd.mfxLevel(v));
}
</script>

<template>
  <p v-if="st && !hasIns" class="card">This Sidecar's build reports no mixer (no "ins" in its status).</p>
  <Card label="Mixer">
    <p class="small">Master <span class="num accent">{{ master === null ? "–" : dbText(master) }}</span> · a strip opens its EQ, inserts and sends below.</p>
    <div class="scroller">
      <div class="strips" role="group" aria-label="Strips">
        <StripView
          v-for="s in shown"
          :key="s.id"
          :strip="s"
          :selected="sel === stripIndex(s)"
          :level="faderOf(stripIndex(s))"
          :disabled="!paired"
          @select="sel = stripIndex(s)"
          @level="(v: number) => setLevel(stripIndex(s), v)"
        />
      </div>
    </div>
  </Card>
  <StripDetail v-if="selected" :strip="selected" :disabled="!paired" @cmd="send" />
</template>

<style scoped>
.scroller { overflow-x: auto; padding-bottom: 0.25rem; }
.strips { display: grid; grid-template-columns: repeat(12, minmax(4.5rem, 1fr)); gap: 0.5rem; min-width: 56rem; }
</style>
