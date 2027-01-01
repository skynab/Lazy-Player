<script lang="ts">
  import { get, type Folder, type Track } from '../api';
  import { count, t } from '../language.svelte';
  import Icon from '../parts/Icon.svelte';
  import TrackList from '../parts/TrackList.svelte';
  import { router } from '../router.svelte';
  import { session } from '../session.svelte';

  // The address is "#/folders/<music folder>/<path inside it>".
  const root = $derived(router.id);
  const path = $derived(router.parts.slice(2).join('/'));
  const parts = $derived(router.parts.slice(2).filter(Boolean));
  let roots = $state.raw<Folder[]>([]);
  let folders = $state.raw<Folder[]>([]);
  let tracks = $state.raw<Track[]>([]);
  let loaded = $state('');

  const here = $derived(`${root}/${path}`);
  const rootName = $derived(roots.find((r) => r.root === root)?.name ?? '');
  const link = (at: number, inside: string) =>
    `#/folders/${at}${inside ? `/${inside.split('/').map(encodeURIComponent).join('/')}` : ''}`;
  const url = (at: number, inside: string) => `folders/${at}?path=${encodeURIComponent(inside)}`;

  $effect(() => {
    void session.host?.library.version;
    const [at, inside, wanted] = [root, path, here];
    let current = true;
    void session.attempt(async () => {
      const all = await get<Folder[]>('folders');
      // With one music folder there is nothing to choose, so show what is in it.
      const start = at || (all.length === 1 ? all[0].root : 0);
      const found = start ? await get<{ folders: Folder[]; tracks: Track[] }>(url(start, inside)) : { folders: all, tracks: [] };
      if (!current) return;
      roots = all;
      ({ folders, tracks } = found);
      loaded = wanted;
    });
    return () => (current = false);
  });

  async function everything() {
    const at = root || roots[0].root;
    return (await session.attempt(() => get<{ tracks: Track[] }>(`${url(at, path)}&inside`)))?.tracks ?? [];
  }
  async function play(shuffle: boolean) {
    const all = await everything();
    if (all.length) await session.play(all, 0, shuffle);
  }
</script>

{#if loaded === here}
  {#if parts.length || (root && roots.length > 1)}
    <nav aria-label={t('Folder path')}>
      <a href="#/folders">{t('Folders')}</a>
      {#if roots.length > 1 && parts.length}<span>/</span><a href={link(root, '')}>{rootName}</a>{/if}
      {#each parts.slice(0, -1) as part, i (i)}
        <span>/</span><a href={link(root, parts.slice(0, i + 1).join('/'))}>{part}</a>
      {/each}
    </nav>
  {/if}
  <h1>{parts.at(-1) ?? (roots.length > 1 && rootName ? rootName : t('Folders'))}</h1>
  {#if (root || roots.length === 1) && (folders.length || tracks.length)}
    <div class="actions">
      <button class="button primary" onclick={() => play(false)}>{t('Play all')}</button>
      <button class="button round" aria-label={t('Shuffle')} title={t('Shuffle')} onclick={() => play(true)}><Icon name="shuffle" /></button>
      <button class="button" onclick={async () => (session.menu = await everything())}>{t('Add to playlist')}</button>
    </div>
  {/if}
  {#if folders.length}
    <ul>
      {#each folders as folder (`${folder.root}/${folder.path}`)}
        <li>
          <a href={link(folder.root, folder.path)}>
            <span>{folder.name}</span>
            <span class="muted">{count(folder.tracks, 'song')}</span>
          </a>
        </li>
      {/each}
    </ul>
  {/if}
  {#if tracks.length}<TrackList {tracks} kind="mixed" />{/if}
  {#if !folders.length && !tracks.length}<p class="muted">{t('There is no music here.')}</p>{/if}
{/if}

<style>
  nav {
    display: flex;
    flex-wrap: wrap;
    gap: 4px 8px;
    margin-bottom: 8px;
    color: var(--muted);
  }
  nav a {
    color: var(--accent);
    overflow-wrap: anywhere;
  }
  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: 10px;
    margin-bottom: 20px;
  }
  ul {
    list-style: none;
    margin: 0 0 24px;
    padding: 0;
  }
  li {
    border-bottom: 1px solid var(--line);
    content-visibility: auto;
    contain-intrinsic-size: auto 49px;
  }
  li a {
    display: flex;
    justify-content: space-between;
    align-items: center;
    gap: 16px;
    min-height: 48px;
    padding: 0 8px;
    color: inherit;
    text-decoration: none;
    overflow-wrap: anywhere;
  }
  li a:hover {
    background: var(--hover);
  }
  li a .muted {
    flex: none;
  }
</style>
