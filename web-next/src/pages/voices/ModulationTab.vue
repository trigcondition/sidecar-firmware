<!-- web-next/src/pages/voices/ModulationTab.vue - Voices > Modulation: the LFOs. The Pi's 26 are two a track (LFO FINAL:
     T1..T12 and FX, A and B; pt 1): one track's pair at a time, following the Rytm's selected track when it changes; the
     Mini's 4 all at once. "full": the Rytm link is full, the LFOs update slower.
     0.6.0: the track's header has "Link to all tracks" (core/lfo.h LINK): off, the track's two LFOs list its own targets
     only; the box is locked on while one of them is on another track's target, with the device's words for why. A click
     sends the command and puts the box back to the device's state (lfoLinkChange): it turns when /status says so.
     0.6.0: under the track's pair, its Rytm LFO 2 (core/mod/rytm_lfo2.h; /status "lf2"), greyed on a Rytm without it. -->
<script setup lang="ts">
import { computed, ref, watch } from "vue";
import Card from "../../ui/Card.vue";
import LfoCard from "./LfoCard.vue";
import RytmLfo2Card from "./RytmLfo2Card.vue";
import Segmented from "../../ui/Segmented.vue";
import { LFO_FULL, LFO_LINK_LABEL, LFO_TRACKS, lfoHasLink, lfoLink, lfoLinkChange, lfoLinkHolder, lfoTrack, type Lfos } from "../../lib/lfo";
import type { Lfo2 } from "../../lib/lfo2";
import { modeView } from "../../lib/scmode";
import { useSidecar } from "../../lib/useSidecar";
import { useSend } from "../../lib/useSend";

const { status, paired } = useSidecar();
const send = useSend();
const lfos = computed(() => (status.value as Record<string, any> | null)?.lfo as Lfos | undefined);
const lf2 = computed(() => (status.value as Record<string, any> | null)?.lf2 as Lfo2 | undefined);
// the project's FX OFFLOAD (scmode.fx; an older Pi without it: undefined, the card goes by the gate)
const fxOn = computed(() => modeView(status.value as Record<string, unknown> | null)?.fx);
const track = ref(0);
watch(() => lfos.value?.trk, (t) => { if (t !== undefined && t >= 0 && t < LFO_TRACKS.length) track.value = t; }, { immediate: true });
const hasLink = computed(() => lfoHasLink(lfos.value));
const link = computed(() => lfoLink(lfos.value, track.value));
const holder = computed(() => (link.value ? lfoLinkHolder(lfos.value, track.value) : ""));
const shown = computed(() => (lfos.value?.l ?? []).map((l, i) => ({ l, n: i + 1 })).filter((x) => !lfos.value?.pt || lfoTrack(x.n, 1) === track.value));
</script>

<template>
  <Card label="Modulation">
    <p v-if="!lfos">This build reports no LFOs.</p>
    <template v-else>
      <p v-if="lfos.full" class="small full" role="status">{{ LFO_FULL }}</p>
      <p class="small">{{ lfos.pt ? "Two LFOs a track" : `${lfos.n} LFOs` }}, saved with kit {{ lfos.kit }}. The shape shows the phase now.</p>
      <Segmented v-if="lfos.pt" label="Track" :options="LFO_TRACKS.map((t, i) => ({ value: i, text: t }))" :model-value="track" @update:model-value="(v: number) => (track = v)" />
      <div v-if="hasLink" class="trackhead">
        <span class="num">{{ LFO_TRACKS[track] }}</span>
        <label class="link">
          <input type="checkbox" :checked="link" :disabled="!paired || !!holder" @change="send(lfoLinkChange($event.target as HTMLInputElement, track, link))" />
          {{ LFO_LINK_LABEL }}
        </label>
        <span class="small" role="status">{{ holder || (link ? "" : "This track's LFOs take its own targets only.") }}</span>
      </div>
      <div class="lfos">
        <LfoCard v-for="x in shown" :key="x.n" :n="x.n" :pt="lfos.pt" :lfos="lfos" :lfo="x.l" :disabled="!paired" @cmd="send" />
        <RytmLfo2Card v-if="lf2 && lfos.pt" :track="track" :lf2="lf2" :disabled="!paired" :fx-on="fxOn" @cmd="send" />
      </div>
    </template>
  </Card>
</template>

<style scoped>
.lfos { display: grid; grid-template-columns: repeat(auto-fill, minmax(min(100%, 18rem), 1fr)); gap: 0.75rem; }
.trackhead { display: flex; flex-wrap: wrap; align-items: center; gap: 0.75rem; margin: 0.5rem 0; }
.link { display: inline-flex; align-items: center; gap: 0.375rem; }
.full { color: var(--bad, var(--warm)); font-weight: 600; }
</style>
