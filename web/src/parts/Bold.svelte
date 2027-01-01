<script lang="ts">
  // Shows **text like this** in bold, so a translation can put it where it belongs.
  let { text, code = '' }: { text: string; code?: string } = $props();
</script>

{#each text.split('**') as piece, i (i)}{#if i % 2}<strong class={{ code: piece === code }}>{piece}</strong>{:else}{piece}{/if}{/each}

<style>
  strong {
    overflow-wrap: anywhere;
  }
  .code {
    letter-spacing: 0.12em;
    font-family: ui-monospace, monospace;
  }
</style>
