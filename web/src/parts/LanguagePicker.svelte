<script lang="ts">
  import { language, languages, setLanguage, t } from '../language.svelte';
</script>

<select aria-label={t('Language')} value={language()} onchange={(e) => setLanguage(e.currentTarget.value)}>
  {#each languages as { code, name } (code)}<option value={code} lang={code}>{name}</option>{/each}
</select>

<style>
  select {
    min-height: 40px;
    padding: 0 6px;
    border: 1px solid var(--muted);
    border-radius: 8px;
    background: var(--surface);
    color: inherit;
    font: inherit;
  }
</style>
