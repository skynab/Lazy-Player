<script lang="ts">
  import guide from '../../../docs/GUIDE.md';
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
