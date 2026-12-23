<!-- Settings › Rytm load (lib/load.ts; core/mod/rytm_load.h): the Rytm's own load meter. Off until switched on here;
     the Rytm measures only while it is on (10 minutes, or until switched off). Shows the last half second and a summary
     per state (stopped, playing, editing), and gives the summary as text to copy into a report. A test build's Rytm with
     the I-cache half lock (core/mod/rytm_icl.h) also gets a lock switch here and "+lock" rows; others never see it, and
     are never asked: the card asks the lock's state only after the meter's windows have shown it (icl "lockable"). -->
<script setup lang="ts">
import { onMounted, onUnmounted, ref, watch } from "vue";
import Card from "../../ui/Card.vue";
import CopyBox from "../../ui/CopyBox.vue";
import { ICL_OFF, ICL_PROBE, ICL_READ, ICL_SPA, ICL_STATE, LOAD_RESET, LOAD_STATES, iclHasTable, iclLockCmd, iclShouldAsk, late, loadPoller, parseIcl, reportText, type IclNow, type LoadNow, type LoadSum } from "../../lib/load";
import { copyText } from "../../lib/clip";
import { useLogWait } from "../../lib/logwait";
import { notify } from "../../lib/notify";
import { useSidecar } from "../../lib/useSidecar";

const { cmd, paired, client, status, hello } = useSidecar();
const waitFor = useLogWait(client);
const now = ref<LoadNow | null>(null);
const sums = ref<LoadSum[]>([]);
const note = ref("");
const busy = ref(false);
const manual = ref("");   // the numbers, when the browser would not copy them: shown to copy by hand
const icl = ref<IclNow | null>(null);   // the I-cache lock: shown only when the Rytm says it has one (caps bit 0)
const iclTable = ref<0 | 1>(0);   // the table the lock goes on with: 0 table 0 (default), 1 table 1 (a choice only with caps bit 3)
watch(() => icl.value?.tbl, (t) => { if (t !== undefined) iclTable.value = t; });
// reads the meter's real state on open and while it is on; closing the card switches off a meter it switched on. The
// first reading with windows also reads the Sidecar's icl line once (nothing reaches the Rytm): every window of a
// firmware with the lock says so
let iclChecked = false;
const poller = loadPoller({
  cmd,
  waitFor,
  onNow: (n) => {
    now.value = n;
    if (!iclChecked && n.on && n.windows > 0 && (!icl.value || icl.value.state === "unknown")) {
      iclChecked = true;
      void iclCheck();
    }
  },
  onSums: (s) => (sums.value = s),
});

async function set(on: boolean) {
  busy.value = true;
  try {
    await poller.set(on);
  } catch (e) {
    notify.error(e, "The load meter did not switch");
  } finally {
    busy.value = false;
  }
}
// asks the Rytm (icl=state / on / off) and reads its answer from the log
async function iclAsk(c: string) {
  const got = waitFor(parseIcl, 3000);
  await cmd(c).catch(() => undefined);
  const n = await got;
  if (n) icl.value = n;
}
// the Sidecar's last answer (icl: read only); asks the Rytm icl=state only when its meter has shown the lock
let checking = false;
async function iclCheck() {
  if (checking || !paired.value) return;
  checking = true;
  try {
    const got = waitFor(parseIcl, 3000);
    await cmd(ICL_READ).catch(() => undefined);
    const n = await got;
    if (n && n.state !== "unknown") icl.value = n;
    else if (iclShouldAsk(n)) await iclAsk(ICL_STATE);
  } finally {
    checking = false;
  }
}
// a table pill: with the lock off it only chooses the table the lock will use; with the lock on it switches (the Rytm
// locks again with the other table, through a clean off)
async function pickTable(t: 0 | 1) {
  iclTable.value = t;
  if (icl.value?.state === "on" && icl.value.tbl !== t) await iclSet(iclLockCmd(t, true));
}
async function iclSet(c: string) {
  busy.value = true;
  try {
    await iclAsk(c);
  } finally {
    busy.value = false;
  }
}
async function reset() {
  await cmd(LOAD_RESET).catch(() => undefined);
  sums.value = [];
}
async function copy() {
  await poller.sums().catch(() => undefined);   // the summary as it is now (the card reads it every 10 s)
  const s = (status.value ?? {}) as Record<string, any>;
  const text = reportText(sums.value, { version: String(s.version ?? hello.value?.version ?? ""), note: note.value.trim() });
  manual.value = "";
  if ((await copyText(text)) === "manual") manual.value = text;
  else notify.ok("Copied", "The load numbers are on the clipboard.", "load");
}
const row = (st: string) => sums.value.find((x) => x.state === st && !x.lock);
const lockRow = (st: string) => sums.value.find((x) => x.state === st && x.lock);
const hasIcl = () => !!icl.value && (icl.value.caps & 1) === 1 && !icl.value.refused;
onMounted(() => {
  void poller.start();
  if (paired.value) void iclCheck();
});
onUnmounted(() => poller.stop());
</script>

<template>
  <Card label="Rytm load" tone="plain">
    <p class="help">
      The Rytm measures its own audio work while this is on: how long a block of audio takes (a block may take 667 us),
      the longest block, the longest gap between two blocks, and how busy it is. Play your project, turn some knobs,
      stop, then copy the numbers into your report. It switches itself off after 10 minutes, or when you leave this page.
    </p>
    <p class="row">
      <button type="button" class="pill" :disabled="busy || !paired" @click="set(!now?.on)">{{ now?.on ? "Switch off" : "Switch on" }}</button>
      <span v-if="!paired" class="why">Pair this browser first (Settings > Access)</span>
      <span v-else-if="now?.note === 'refused'" class="why warn">This Rytm's firmware has no load meter.</span>
      <span v-else-if="now?.note === 'nolink'" class="why">Waiting for the Rytm.</span>
      <span v-else-if="now?.on && now.last" class="now" role="status">
        now ({{ now.last.state }}): block {{ now.last.blk.toFixed(0) }} us, longest {{ now.last.max }} us, busy {{ now.last.busy.toFixed(1) }} %
      </span>
    </p>
    <p v-if="hasIcl()" class="row">
      <button type="button" class="pill" :disabled="busy || !paired" @click="iclSet(icl?.state === 'on' ? ICL_OFF : iclLockCmd(iclTable, iclHasTable(icl)))">
        {{ icl?.state === "on" ? "Unlock the I-cache" : "Lock the I-cache" }}
      </button>
      <span v-if="iclHasTable(icl)" class="seg" role="group" aria-label="Lock table">
        <button type="button" class="pill" :aria-pressed="iclTable === 0" :disabled="busy || !paired" @click="pickTable(0)">Table 0</button>
        <button type="button" class="pill" :aria-pressed="iclTable === 1" :disabled="busy || !paired" @click="pickTable(1)">Table 1</button>
      </span>
      <button v-if="(icl?.caps ?? 0) & 2" type="button" class="pill" :disabled="busy || !paired" @click="iclSet(ICL_PROBE)">SRAM probe</button>
      <button v-if="(icl?.caps ?? 0) & 4" type="button" class="pill" :disabled="busy || !paired || icl?.state === 'on'" @click="iclSet(ICL_SPA)">Push check</button>
      <span class="why" role="status">
        Test build: I-cache lock {{ icl?.state }}<template v-if="icl?.state === 'on' && icl?.tbl !== undefined"> (table {{ icl.tbl }})</template><template v-if="icl?.applies">, last apply {{ icl?.applyUs.toFixed(1) }} us</template>.
        Off again after the Rytm restarts.
        <template v-if="icl?.probe?.result === 'yes'"> SRAM probe: ran, SRAM {{ icl.probe.sramUs }} us, DDR {{ icl.probe.ddrUs }} us.</template>
        <template v-else-if="icl?.probe?.result === 'no'"> SRAM probe: no (code cannot run from the SRAM).</template>
        <template v-else-if="icl?.probe"> SRAM probe: did not run.</template>
        <template v-if="icl?.push"> Push check: {{ icl.push }}.</template>
      </span>
    </p>
    <table v-if="sums.length" class="sum">
      <thead>
        <tr><th>State</th><th>Time</th><th>Block</th><th>Longest</th><th>Longest gap</th><th>Busy (peak)</th><th>UI</th></tr>
      </thead>
      <tbody>
        <tr v-for="st in LOAD_STATES" :key="st">
          <th scope="row">{{ st }}</th>
          <template v-if="row(st)?.n">
            <td>{{ (row(st)!.n / 2).toFixed(0) }} s</td>
            <td>{{ row(st)!.blk.toFixed(1) }} us</td>
            <td>{{ row(st)!.max }} us</td>
            <td :class="{ warn: late(row(st)!) }">{{ row(st)!.gap }} us</td>
            <td>{{ row(st)!.busy.toFixed(1) }} % ({{ row(st)!.peak.toFixed(1) }} %)</td>
            <td>{{ row(st)!.ui.toFixed(1) }}/s, gap {{ row(st)!.uiGap }} ms</td>
          </template>
          <td v-else colspan="6" class="none">no reading yet</td>
        </tr>
        <template v-if="sums.some((x) => x.lock)">
          <tr v-for="st in LOAD_STATES" :key="st + '+lock'">
            <th scope="row">{{ st }} + lock</th>
            <template v-if="lockRow(st)?.n">
              <td>{{ (lockRow(st)!.n / 2).toFixed(0) }} s</td>
              <td>{{ lockRow(st)!.blk.toFixed(1) }} us</td>
              <td>{{ lockRow(st)!.max }} us</td>
              <td :class="{ warn: late(lockRow(st)!) }">{{ lockRow(st)!.gap }} us</td>
              <td>{{ lockRow(st)!.busy.toFixed(1) }} % ({{ lockRow(st)!.peak.toFixed(1) }} %)</td>
              <td>{{ lockRow(st)!.ui.toFixed(1) }}/s, gap {{ lockRow(st)!.uiGap }} ms</td>
            </template>
            <td v-else colspan="6" class="none">no reading yet</td>
          </tr>
        </template>
      </tbody>
    </table>
    <p v-if="sums.length" class="row">
      <label>Note <input v-model="note" type="text" maxlength="60" placeholder="project, what you did" /></label>
      <button type="button" class="pill" @click="copy">Copy my numbers</button>
      <button type="button" class="pill" @click="reset">Clear</button>
    </p>
    <CopyBox v-if="manual" :text="manual" label="This browser would not copy. Select all and copy by hand:" />
  </Card>
</template>

<style scoped>
.help { margin: 0; opacity: 0.8; }
.row { display: flex; flex-wrap: wrap; align-items: center; gap: 0.5rem 1rem; margin: 0.75rem 0 0; }
.why { opacity: 0.7; }
.seg { display: inline-flex; gap: 0.25rem; }
.warn { color: var(--bad, var(--warm)); opacity: 1; }
.sum { margin: 0.75rem 0 0; border-collapse: collapse; width: 100%; }
.sum th, .sum td { text-align: left; padding: 0.2rem 0.75rem 0.2rem 0; font-variant-numeric: tabular-nums; }
.sum .none { opacity: 0.6; }
</style>
