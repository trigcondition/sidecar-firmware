<!-- web-next/src/ui/CopyBox.vue - the text of a copy the browser would not do (lib/clip.ts "manual"), in a box that is
     selected when it appears, to copy by hand (Ctrl/Cmd+C). -->
<script setup lang="ts">
import { nextTick, onMounted, ref, watch } from "vue";

const props = defineProps<{ text: string; label: string }>();
const box = ref<HTMLTextAreaElement | null>(null);
const pick = () => void nextTick(() => box.value?.select());
onMounted(pick);
watch(() => props.text, pick);
</script>

<template>
  <label class="copybox">
    <span class="label">{{ label }}</span>
    <textarea ref="box" readonly :value="text" :rows="Math.min(12, text.split('\n').length + 1)" @focus="pick"></textarea>
  </label>
</template>

<style scoped>
.copybox { display: flex; flex-direction: column; gap: 0.25rem; width: 100%; margin-top: 0.75rem; }
.copybox textarea { width: 100%; font-family: var(--mono, monospace); font-size: var(--text-min); resize: vertical; }
</style>
