<script lang="ts">
  import { language } from '../language.svelte';

  const guides = import.meta.glob<string>('../../../docs/GUIDE*.md', { eager: true, import: 'default' });
  const english = '../../../docs/GUIDE.md';
  const guide = $derived(guides[`../../../docs/GUIDE.${language()}.md`] ?? guides[english]);
</script>

<!-- Made from our own guide while building, never from anything a person typed. -->
<article>{@html guide}</article>

<style>
  article {
    max-width: 65ch;
    line-height: 1.55;
  }
  article :global(h3) {
    margin: 24px 0 8px;
    font-size: 1rem;
  }
  article :global(li) {
    margin-bottom: 6px;
  }
  article :global(code) {
    overflow-wrap: anywhere;
  }
</style>
