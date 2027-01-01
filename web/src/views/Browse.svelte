<script lang="ts">
  import { get, type Album, type Artist, type Genre, type Track } from '../api';
  import { fold, time } from '../format';
  import { count, language, t } from '../language.svelte';
  import AlbumGrid from '../parts/AlbumGrid.svelte';
  import Cover from '../parts/Cover.svelte';
  import Icon from '../parts/Icon.svelte';
  import TrackList from '../parts/TrackList.svelte';
  import { router } from '../router.svelte';
  import { session } from '../session.svelte';

  const kPage = 200;
  let albums = $state.raw<Album[]>([]);
  let artists = $state.raw<Artist[]>([]);
  let genres = $state.raw<Genre[]>([]);
  let songs = $state.raw<Track[]>([]);
  let songTotal = $state(0);
  let loaded = $state('');
  let sort = $state<'artist' | 'title' | 'year'>('artist');

  let album = $state.raw<{ album: Album; tracks: Track[] } | null>(null);
  let artist = $state.raw<{ albums: Album[]; tracks: Track[] } | null>(null);
  let genreAlbums = $state.raw<Album[]>([]);

  let query = $state('');
  let found = $state.raw<Track[]>([]);

  const version = $derived(session.host?.library.version ?? 0);
  const view = $derived(router.view);
  const id = $derived(router.id);

  // Loads what the current view needs, again whenever the library changes. A slow answer
  // for a view that has been left is ignored.
  $effect(() => {
    void version;
    const here = `${view}/${id}`;
    let current = true;
    const use = async <T,>(path: string, apply: (result: T) => void) => {
      const result = await session.attempt(() => get<T>(path));
      if (!current) return;
      if (result !== undefined) apply(result);
      loaded = here;
    };
    if (['albums', 'search', 'years', 'year'].includes(view)) void use<Album[]>('albums', (r) => (albums = r));
    if (view === 'artists' || view === 'search' || view === 'artist') void use<Artist[]>('artists', (r) => (artists = r));
    if (view === 'genres' || view === 'genre') void use<Genre[]>('genres', (r) => (genres = r));
    if (view === 'songs')
      void use<{ total: number; tracks: Track[] }>(`tracks?limit=${kPage}`, (r) => {
        songs = r.tracks;
        songTotal = r.total;
      });
    if (view === 'album') void use<NonNullable<typeof album>>(`albums/${id}`, (r) => (album = r));
    if (view === 'artist') void use<NonNullable<typeof artist>>(`artists/${id}`, (r) => (artist = r));
    if (view === 'genre') void use<Album[]>(`genres/${id}`, (r) => (genreAlbums = r));
    return () => (current = false);
  });

  $effect(() => {
    void version;
    const text = query.trim();
    if (view !== 'search' || !text) {
      found = [];
      return;
    }
    let current = true;
    const timer = setTimeout(async () => {
      const result = await session.attempt(() => get<Track[]>(`search?q=${encodeURIComponent(text)}`));
      if (current && result) found = result;
    }, 150);
    return () => {
      current = false;
      clearTimeout(timer);
    };
  });

  async function moreSongs() {
    const page = await session.attempt(() => get<{ tracks: Track[] }>(`tracks?limit=${kPage}&offset=${songs.length}`));
    if (page) songs = [...songs, ...page.tracks];
  }

  const sorted = $derived.by(() => {
    if (sort === 'artist') return albums;  // the order the host sends
    const by = new Intl.Collator(language(), { sensitivity: 'base', numeric: true });
    return [...albums].sort((a, b) =>
      sort === 'year' ? b.year - a.year || by.compare(a.title, b.title) : by.compare(a.title, b.title),
    );
  });
  // The newest year first, and albums without a year last.
  const years = $derived.by(() => {
    const counts = new Map<number, number>();
    for (const a of albums) counts.set(a.year, (counts.get(a.year) ?? 0) + 1);
    return [...counts].sort(([a], [b]) => b - a).map(([id, n]) => ({ id, name: yearName(id), albums: n }));
  });
  const yearName = (year: number) => (year ? String(year) : t('Unknown year'));
  // Every word must start a word of the name.
  const matches = (name: string) => {
    const names = fold(name).split(/\s+/);
    return fold(query).trim().split(/\s+/).every((word) => names.some((n) => n.startsWith(word)));
  };
  const foundAlbums = $derived(query.trim() ? albums.filter((a) => matches(`${a.title} ${a.artist}`)).slice(0, 12) : []);
  const foundArtists = $derived(query.trim() ? artists.filter((a) => matches(a.name)).slice(0, 12) : []);
  const ready = $derived(loaded === `${view}/${id}`);
  const empty = $derived(!!session.host && !session.host.library.scanning);
</script>

{#snippet nothing()}
  {#if session.host?.library.scanning}
    <p class="muted">{t('Looking for music. It will appear here as it is found.')}</p>
  {:else if empty && session.host?.isHost}
    <div class="start">
      <h2>{t('Add your music')}</h2>
      <p>{t('Choose the folder that holds your music files. Lazy Player only reads them, unless you ask it to tidy them.')}</p>
      <a class="button primary" href="#/library">{t('Choose a folder')}</a>
    </div>
  {:else if empty}
    <p class="muted">{t('There is no music yet. Add a folder on the host computer.')}</p>
  {/if}
{/snippet}

{#snippet names(list: { id: number; name: string; albums: number; tracks?: number }[], kind: string)}
  <ul class="names">
    {#each list as item (item.id)}
      <li>
        <a href={`#/${kind}/${item.id}`}>
          <span>{item.name}</span>
          <span class="muted">{item.albums || !item.tracks ? count(item.albums, 'album') : count(item.tracks, 'track')}</span>
        </a>
      </li>
    {/each}
  </ul>
{/snippet}

{#if view === 'albums'}
  <div class="heading">
    <h1>{t('Albums')}</h1>
    {#if albums.length}
      <label>{t('Sort by')} <select bind:value={sort}><option value="artist">{t('Artist')}</option><option value="title">{t('Title')}</option><option value="year">{t('Newest')}</option></select></label>
    {/if}
  </div>
  {#if albums.length}<AlbumGrid albums={sorted} />{:else if ready}{@render nothing()}{/if}
{:else if view === 'artists'}
  <h1>{t('Artists')}</h1>
  {#if artists.length}{@render names(artists, 'artist')}{:else if ready}{@render nothing()}{/if}
{:else if view === 'genres'}
  <h1>{t('Genres')}</h1>
  {#if genres.length}{@render names(genres, 'genre')}{:else if ready}<p class="muted">{t('None of your music has a genre tag.')}</p>{/if}
{:else if view === 'years'}
  <h1>{t('Years')}</h1>
  {#if years.length}{@render names(years, 'year')}{:else if ready}{@render nothing()}{/if}
{:else if view === 'year'}
  <h1>{yearName(id)}</h1>
  <AlbumGrid albums={albums.filter((a) => a.year === id)} />
{:else if view === 'songs'}
  <h1>{t('Songs')}</h1>
  {#if songs.length}
    <TrackList tracks={songs} kind="mixed" />
    {#if songs.length < songTotal}
      <button class="button more" onclick={moreSongs}>{t('Show more ({songs} left)', { songs: count(songTotal - songs.length, 'song') })}</button>
    {/if}
  {:else if ready}{@render nothing()}{/if}
{:else if view === 'album'}
  {#if ready && album}
    <div class="album">
      <div class="cover"><Cover artwork={album.album.artwork} /></div>
      <div>
        <h1>{album.album.title}</h1>
        <p class="by">{album.album.artist}</p>
        <p class="muted">{album.album.year ? `${album.album.year}, ` : ''}{count(album.album.tracks, 'track')}, {time(album.album.duration)}</p>
        <div class="actions">
          <button class="button primary" onclick={() => session.play(album!.tracks, 0, false)}>{t('Play')}</button>
          <button class="button round" aria-label={t('Shuffle')} title={t('Shuffle')} onclick={() => session.play(album!.tracks, 0, true)}><Icon name="shuffle" /></button>
          <button class="button" onclick={() => session.add(album!.tracks)}>{t('Add to queue')}</button>
          <button class="button" onclick={() => (session.menu = album!.tracks)}>{t('Add to playlist')}</button>
        </div>
      </div>
    </div>
    <TrackList tracks={album.tracks} kind="album" albumArtist={album.album.artist} />
  {/if}
{:else if view === 'artist'}
  {#if ready && artist}
    <h1>{artists.find((x) => x.id === id)?.name ?? ''}</h1>
    {#if artist.tracks.length}
      <div class="actions">
        <button class="button primary" onclick={() => session.play(artist!.tracks, 0, false)}>{t('Play all')}</button>
        <button class="button round" aria-label={t('Shuffle')} title={t('Shuffle')} onclick={() => session.play(artist!.tracks, 0, true)}><Icon name="shuffle" /></button>
      </div>
    {/if}
    <AlbumGrid albums={artist.albums} />
    {#if artist.tracks.some((t) => !t.albumId)}
      <h2>{t('Songs without an album')}</h2>
      <TrackList tracks={artist.tracks.filter((t) => !t.albumId)} kind="mixed" />
    {/if}
  {/if}
{:else if view === 'genre'}
  <h1>{genres.find((x) => x.id === id)?.name ?? ''}</h1>
  <AlbumGrid albums={genreAlbums} />
{:else if view === 'search'}
  <h1><label for="search">{t('Search')}</label></h1>
  <!-- svelte-ignore a11y_autofocus -->
  <input id="search" type="search" bind:value={query} placeholder={t('Artist, album or song')} autocomplete="off" autofocus />
  {#if foundArtists.length}<h2>{t('Artists')}</h2>{@render names(foundArtists, 'artist')}{/if}
  {#if foundAlbums.length}<h2>{t('Albums')}</h2><AlbumGrid albums={foundAlbums} />{/if}
  {#if found.length}<h2>{t('Songs')}</h2><TrackList tracks={found} kind="mixed" />{/if}
  {#if query.trim() && !found.length && !foundAlbums.length && !foundArtists.length}
    <p class="muted">{t('Nothing matches “{text}”.', { text: query.trim() })}</p>
  {/if}
{/if}

<style>
  .heading {
    display: flex;
    justify-content: space-between;
    align-items: baseline;
    gap: 16px;
  }
  select {
    min-height: 36px;
    margin-left: 6px;
    border: 1px solid var(--muted);
    border-radius: 6px;
    background: var(--surface);
  }
  .names {
    list-style: none;
    margin: 0;
    padding: 0;
  }
  .names li {
    border-bottom: 1px solid var(--line);
    content-visibility: auto;
    contain-intrinsic-size: auto 49px;
  }
  .names a {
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
  .names a:hover {
    background: var(--hover);
  }
  .names .muted {
    flex: none;
  }
  .album {
    display: flex;
    align-items: flex-end;
    gap: 28px;
    margin-bottom: 28px;
  }
  .album > div:last-child {
    min-width: 0;
  }
  .album h1 {
    margin: 0;
  }
  .album .cover {
    width: min(220px, 38vw);
    flex: none;
  }
  .by {
    font-size: 1.15rem;
    margin: 6px 0;
  }
  .album .muted {
    margin: 0;
  }
  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: 10px;
    margin: 18px 0 0;
  }
  h1 + .actions {
    margin: 0 0 26px;
  }
  .more {
    margin-top: 20px;
  }
  input[type='search'] {
    width: 100%;
    max-width: 520px;
    height: 48px;
    padding: 0 14px;
    border: 1px solid var(--muted);
    border-radius: 8px;
    background: var(--surface);
  }
  .start {
    max-width: 46ch;
    padding: 30px 0;
  }
  .start h2 {
    margin: 0;
  }
  @media (max-width: 720px) {
    .album {
      align-items: flex-start;
      gap: 16px;
      flex-wrap: wrap;
    }
    .album > div:last-child {
      flex: 1 1 180px;
    }
  }
</style>
