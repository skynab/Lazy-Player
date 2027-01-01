<script lang="ts">
  import { get, type Playlist, type Track } from '../api';
  import { time } from '../format';
  import { count, fromHost, t } from '../language.svelte';
  import Icon from '../parts/Icon.svelte';
  import TrackList from '../parts/TrackList.svelte';
  import { router } from '../router.svelte';
  import { session } from '../session.svelte';

  interface Detail {
    playlist: Playlist;
    items: { item: number; track: Track }[];
  }
  let detail = $state.raw<Detail | null>(null);
  let missing = $state(false);
  let name = $state('');
  let editing = $state<'' | 'name' | 'delete'>('');
  let message = $state('');

  const view = $derived(router.view);
  const id = $derived(router.id);
  const tracks = $derived(detail?.items.map((i) => i.track) ?? []);

  $effect(() => {
    void session.host?.library.lists;
    if (view !== 'playlist') return;
    const wanted = id;
    let current = true;
    void get<Detail>(`playlists/${wanted}`).then(
      (r) => {
        if (!current) return;
        detail = r;
        missing = false;
      },
      () => current && (missing = true),
    );
    return () => (current = false);
  });
  $effect(() => {
    void id;
    editing = '';
  });

  async function create(event: SubmitEvent) {
    event.preventDefault();
    const made = await session.createPlaylist(name.trim());
    name = '';
    if (made) location.hash = `#/playlist/${made}`;
  }

  async function rename(event: SubmitEvent) {
    event.preventDefault();
    if (await session.playlist('rename', { id, name: name.trim() })) editing = '';
  }

  async function remove() {
    if (await session.playlist('delete', { id })) location.hash = '#/playlists';
  }

  function move(index: number, by: 1 | -1) {
    const items = detail!.items;
    // Moving down means going before the one after next.
    const before = items[by === 1 ? index + 2 : index - 1]?.item ?? 0;
    void session.playlist('move', { id, item: items[index].item, before });
  }

  async function importFile(event: Event) {
    const input = event.currentTarget as HTMLInputElement;
    const file = input.files?.[0];
    input.value = '';
    if (!file) return;
    const result = await session.attempt(async () => {
      const title = encodeURIComponent(file.name.replace(/\.m3u8?$/i, ''));
      const response = await fetch(`/api/playlist-file?name=${title}`, { method: 'POST', body: await file.arrayBuffer() });
      const body = await response.json();
      if (!response.ok) {
        message = fromHost(body.error);
        return;
      }
      return body as { found: number; missing: number };
    });
    if (result)
      message = [
        t('Imported {songs}.', { songs: count(result.found, 'song') }),
        result.missing && t('{songs} in the file could not be found in your library.', { songs: count(result.missing, 'song') }),
      ]
        .filter(Boolean)
        .join(' ');
    await session.refresh();
  }
</script>

{#if view === 'favourites'}
  <h1>{t('Favourites')}</h1>
  {#if session.favourites.length}
    <div class="actions">
      <button class="button primary" onclick={() => session.play(session.favourites, 0, false)}>{t('Play all')}</button>
      <button class="button round" aria-label={t('Shuffle')} title={t('Shuffle')} onclick={() => session.play(session.favourites, 0, true)}><Icon name="shuffle" /></button>
    </div>
    <TrackList tracks={session.favourites} kind="mixed" />
  {:else}
    <p class="muted">{t('Nothing here yet. Use the heart beside a song, or its “…” button on a phone.')}</p>
  {/if}
{:else if view === 'playlists'}
  <h1>{t('Playlists')}</h1>
  <form onsubmit={create}>
    <input bind:value={name} aria-label={t('Name of a new playlist')} placeholder={t('New playlist')} maxlength="100" autocomplete="off" required />
    <button class="button primary" type="submit">{t('Create')}</button>
  </form>
  <ul>
    {#each session.playlists as playlist (playlist.id)}
      <li>
        <a href={`#/playlist/${playlist.id}`}>
          <span>{playlist.name}</span>
          <span class="muted">{count(playlist.tracks, 'song')}, {time(playlist.duration)}</span>
        </a>
      </li>
    {/each}
  </ul>
  {#if session.host?.isHost}
    <label class="button import">
      {t('Import a playlist file (M3U)')}
      <input type="file" accept=".m3u,.m3u8" onchange={importFile} />
    </label>
  {/if}
  <p aria-live="polite">{message}</p>
{:else if missing}
  <p class="muted">{t('That playlist no longer exists')}</p>
{:else if detail && detail.playlist.id === id}
  {#if editing === 'name'}
    <form onsubmit={rename}>
      <input bind:value={name} aria-label={t('Playlist name')} maxlength="100" autocomplete="off" required />
      <button class="button primary" type="submit">{t('Save')}</button>
      <button class="button" type="button" onclick={() => (editing = '')}>{t('Cancel')}</button>
    </form>
  {:else}
    <h1>{detail.playlist.name}</h1>
  {/if}
  <p class="muted">{count(detail.playlist.tracks, 'song')}, {time(detail.playlist.duration)}</p>
  <div class="actions">
    {#if editing === 'delete'}
      <span>{t('Delete this playlist? The music files stay.')}</span>
      <button class="button danger" onclick={remove}>{t('Delete playlist')}</button>
      <button class="button" onclick={() => (editing = '')}>{t('Keep')}</button>
    {:else}
      {#if tracks.length}
        <button class="button primary" onclick={() => session.play(tracks, 0, false)}>{t('Play')}</button>
        <button class="button round" aria-label={t('Shuffle')} title={t('Shuffle')} onclick={() => session.play(tracks, 0, true)}><Icon name="shuffle" /></button>
        <button class="button" onclick={() => session.add(tracks)}>{t('Add to queue')}</button>
        {#if session.host?.isHost}
          <a class="button" href={`/api/playlist-file/${id}`} download={`${detail.playlist.name.replace(/[\\/:*?"<>|]/g, '-')}.m3u8`}>{t('Export')}</a>
        {/if}
      {/if}
      <button
        class="button"
        onclick={() => {
          name = detail!.playlist.name;
          editing = 'name';
        }}>{t('Rename')}</button
      >
      <button class="button" onclick={() => (editing = 'delete')}>{t('Delete')}</button>
    {/if}
  </div>
  {#if tracks.length}
    <ol>
      {#each detail.items as { item, track }, i (item)}
        <li class={{ current: session.track?.id === track.id, off: !track.playable }}>
          <button class="row" disabled={!track.playable} onclick={() => session.play(tracks, i)}>
            <span>{track.title}</span>
            <span class="muted">{track.playable ? track.artist : t('Not available, damaged or protected')}</span>
          </button>
          <button class="small" aria-label={t('Move {title} up', { title: track.title })} disabled={i === 0} onclick={() => move(i, -1)}>
            <Icon name="up" size={20} />
          </button>
          <button class="small" aria-label={t('Move {title} down', { title: track.title })} disabled={i === tracks.length - 1} onclick={() => move(i, 1)}>
            <Icon name="down" size={20} />
          </button>
          <button class="small" aria-label={t('Remove {title}', { title: track.title })} onclick={() => session.playlist('remove', { id, item })}>
            <Icon name="close" size={18} />
          </button>
        </li>
      {/each}
    </ol>
  {:else}
    <p class="muted">{t('This playlist is empty. Use the “…” button beside a song, or “Add to playlist” on an album.')}</p>
  {/if}
{/if}

<style>
  .actions {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 10px;
    margin: 0 0 22px;
  }
  form {
    display: flex;
    flex-wrap: wrap;
    gap: 8px;
    max-width: 520px;
    margin-bottom: 20px;
  }
  form input {
    flex: 1 1 180px;
    min-width: 0;
    height: 42px;
    padding: 0 12px;
    border: 1px solid var(--muted);
    border-radius: 8px;
    background: var(--surface);
  }
  ul,
  ol {
    list-style: none;
    margin: 0 0 24px;
    padding: 0;
  }
  li {
    border-bottom: 1px solid var(--line);
  }
  li:hover {
    background: var(--hover);
  }
  li a {
    display: flex;
    justify-content: space-between;
    align-items: center;
    gap: 16px;
    min-height: 50px;
    padding: 0 8px;
    color: inherit;
    text-decoration: none;
    overflow-wrap: anywhere;
  }
  li a .muted {
    flex: none;
  }
  ol li {
    display: flex;
    align-items: center;
    content-visibility: auto;
    contain-intrinsic-size: auto 57px;
  }
  .row {
    flex: 1;
    min-width: 0;
    min-height: 56px;
    padding: 6px 8px;
    border: 0;
    background: none;
    text-align: left;
  }
  .row span {
    display: block;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .current .row span:first-child {
    color: var(--accent);
    font-weight: 600;
  }
  .off {
    color: var(--muted);
  }
  .danger {
    color: var(--error);
  }
  .import {
    position: relative;
    cursor: pointer;
  }
  /* Hidden but still reachable with the keyboard. */
  .import input {
    position: absolute;
    inset: 0;
    opacity: 0;
    cursor: pointer;
  }
  .import:focus-within {
    outline: 3px solid var(--accent);
    outline-offset: 3px;
  }
</style>
