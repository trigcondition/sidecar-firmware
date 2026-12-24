<!-- Library > Offload (core/mod/scmode.h): the project's two switches. SAMPLE OFFLOAD: the Sidecar plays the project's stock
     samples. FX OFFLOAD, in the user's words "FX engine: Sidecar" (lib/fxwords.ts): the Sidecar plays the Rytm's delay and
     reverb (it frees the Rytm's FX time). Both are saved with the project, off
     until switched on, and have no effect on the sound until a newer Rytm build can take them over. The state comes from
     /status "scmode"; a build without it says so. -->
<script setup lang="ts">
import { computed } from "vue";
import Card from "../../ui/Card.vue";
import { notify } from "../../lib/notify";
import { lfo2ActiveText, type Lfo2 } from "../../lib/lfo2";
import { useSidecar } from "../../lib/useSidecar";
import { fxEngineLine } from "../../lib/fxwords";
import { builtinText, defaultLine, engineText, fxReason, noticeText, keptTracks, modeLine, modeView, needsText, offloadHint, sampleCan, rytmText, samplesLine, samplesNote, toggleKept, tracksLine } from "../../lib/scmode";

const { status, cmd, paired } = useSidecar();
const v = computed(() => modeView(status.value as Record<string, unknown> | null));
const kept = computed(() => (v.value ? keptTracks(v.value.tracks) : []));
// 0.6.1: the loaded kit's LFO 2 rows on (they run only with FX OFFLOAD on): named here, as on the Rytm's notice
const lf2Text = computed(() => (v.value ? lfo2ActiveText((status.value as Record<string, unknown> | null)?.lf2 as Lfo2 | undefined, v.value.fx) : ""));
// A box always shows what the Pi has: after the command the box is set back to the state's value (a switch the Pi refused
// leaves the state as it was, which Vue would not repaint by itself); a new state then repaints it as usual.
async function send(line: string, ev?: Event, now?: () => boolean) {
  try {
    await cmd(line);
  } catch (e) {
    notify.error(e);
  }
  const el = ev?.target as HTMLInputElement | undefined;
  if (el && now) el.checked = now();
}
</script>

<template>
  <Card label="Offload">
    <p v-if="!v" class="hint">This Sidecar build has no offload switches.</p>
    <template v-else>
      <p class="hint">{{ offloadHint(v) }}</p>
      <p class="state" role="status">{{ engineText(v) }}</p>
      <label class="check"><input type="checkbox" name="sample-offload" :checked="v.samples" :disabled="!paired || v.locked || !sampleCan(v)" @change="send(modeLine(($event.target as HTMLInputElement).checked, v.fx), $event, () => v!.samples)" /> Sample offload</label>
      <p v-if="needsText(v, 'samples')" class="note">{{ needsText(v, "samples") }}</p>
      <label class="check"><input type="checkbox" name="fx-offload" :checked="v.fx" :disabled="!paired || v.locked || !v.fxOk" @change="send(modeLine(v.samples, ($event.target as HTMLInputElement).checked), $event, () => v!.fx)" /> {{ fxEngineLine(true) }}</label>
      <p v-if="needsText(v, 'fx')" class="note" role="status">{{ needsText(v, "fx") }}</p>
      <p v-if="lf2Text" class="note" role="status">{{ lf2Text }}</p>
      <p v-if="noticeText(v)" class="note" role="status">{{ noticeText(v) }}</p>
      <p class="hint">The FX engine changes only while the Rytm is stopped, or when the project loads.</p>
      <p v-if="fxReason(v)" class="note" role="status">{{ fxReason(v) }}</p>
      <p class="state" role="status">{{ rytmText(v) }}</p>
      <div v-if="v.rs" class="rsamples">
        <p class="state" role="status">{{ samplesLine(v) }}</p>
        <progress v-if="v.rs.pulling" :value="v.rs.pct" max="100" aria-label="Importing the Rytm's samples"></progress>
        <p v-if="samplesNote(v)" class="note" role="status">{{ samplesNote(v) }}</p>
      </div>
      <fieldset class="tracks">
        <legend>Keep on the Rytm</legend>
        <label v-for="(k, i) in kept" :key="i" class="track"><input type="checkbox" :name="`keep-${i + 1}`" :checked="k" :disabled="!paired || v.locked" @change="send(tracksLine(toggleKept(v.tracks, i)), $event, () => kept[i])" /> {{ i + 1 }}</label>
      </fieldset>
      <p class="hint">Ticked tracks stay on the Rytm even with the switches on.</p>
      <p v-if="v.extras" class="state">Extra features are available in this project.</p>
      <p v-if="v.locked" class="hint">This project's offload file was saved by a newer Sidecar: it is shown, and changes are not saved.</p>
      <h3 class="sub">Default for new projects</h3>
      <p class="hint">Used by a project that has no offload file yet. A project you have switched keeps its own.</p>
      <label class="check"><input type="checkbox" name="default-samples" :checked="v.defSamples" :disabled="!paired || !sampleCan(v)" @change="send(defaultLine(($event.target as HTMLInputElement).checked, v.defFx), $event, () => v!.defSamples)" /> Sample offload</label>
      <label class="check"><input type="checkbox" name="default-fx" :checked="v.defFx" :disabled="!paired || !v.fxOk" @change="send(defaultLine(v.defSamples, ($event.target as HTMLInputElement).checked), $event, () => v!.defFx)" /> {{ fxEngineLine(true) }}</label>
      <p v-if="builtinText(v)" class="hint">{{ builtinText(v) }}</p>
    </template>
  </Card>
</template>

<style scoped>
.check { display: flex; align-items: center; gap: 0.375rem; min-height: var(--target); }
.check input { min-width: 1.25rem; min-height: 1.25rem; }
.state { margin: 0.75rem 0 0; font-weight: 600; }
.note { margin: 0 0 0.25rem 1.75rem; color: var(--label); }
.tracks { border: 0; padding: 0; margin: 0.75rem 0 0; display: flex; flex-wrap: wrap; gap: 0.25rem 0.75rem; }
.tracks legend { padding: 0; color: var(--label); }
.track { display: inline-flex; align-items: center; gap: 0.25rem; min-height: var(--target); }
.rsamples progress { width: 100%; max-width: 20rem; display: block; }
.sub { margin: 1rem 0 0.25rem; font-size: 1rem; }
.hint { color: var(--label); margin: 0 0 0.5rem; }
</style>
