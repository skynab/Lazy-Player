<script lang="ts">
  import type { Album } from '../api';
  import Cover from './Cover.svelte';
  let { albums }: { albums: Album[] } = $props();
</script>

<ul>
  {#each albums as album (album.id)}
    <li>
      <a href={`#/album/${album.id}`}>
        <Cover artwork={album.artwork} />
        <strong>{album.title}</strong>
        <span>{album.artist}{album.year ? `, ${album.year}` : ''}</span>
      </a>
    </li>
  {/each}
</ul>

<style>
  ul {
    list-style: none;
    margin: 0;
    padding: 0;
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(150px, 1fr));
    gap: 24px 20px;
  }
  /* The browser skips drawing albums that are off screen, so large libraries scroll well. */
  li {
    content-visibility: auto;
    contain-intrinsic-size: auto 220px;
  }
  a {
    display: block;
    color: inherit;
    text-decoration: none;
  }
  a:hover strong {
    text-decoration: underline;
  }
  strong,
  span {
    display: block;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  strong {
    margin-top: 10px;
    font-weight: 600;
  }
  span {
    color: var(--muted);
    font-size: 0.9rem;
    margin-top: 2px;
  }
  @media (max-width: 720px) {
    ul {
      grid-template-columns: repeat(auto-fill, minmax(130px, 1fr));
      gap: 20px 14px;
    }
  }
</style>
