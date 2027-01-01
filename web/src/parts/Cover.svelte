<script lang="ts">
  import { artworkUrl } from '../api';
  let { artwork }: { artwork: string } = $props();
</script>

{#if artwork}
  <img src={artworkUrl(artwork)} alt="" loading="lazy" decoding="async" />
{:else}
  <div class="disc" aria-hidden="true"></div>
{/if}

<style>
  img,
  .disc {
    display: block;
    width: 100%;
    aspect-ratio: 1;
    border-radius: 4px;
    background: var(--line);
  }
  img {
    object-fit: cover;
  }
  .disc {
    background:
      radial-gradient(circle, var(--surface) 0 3%, var(--label) 3.5% 15%, transparent 15.5%),
      radial-gradient(circle, #16302e 0 44%, transparent 44.5%), var(--line);
  }
</style>
