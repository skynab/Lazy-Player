<script lang="ts">
  import { onDestroy } from 'svelte';
  import { get, type Album } from '../api';
  import { Busy, findCover } from '../covers';
  import { count, fromHost, t } from '../language.svelte';
  import { session } from '../session.svelte';
  import Cover from './Cover.svelte';

  let lists = $state.raw<{ missing: Album[]; found: Album[] }>({ missing: [], found: [] });
  let search = $state.raw<AbortController | null>(null);
  let current = $state('');
  let busy = $state(false);
  let message = $state('');
  let notFound = $state.raw(new Set<number>());

  const refresh = () => session.attempt(async () => (lists = await get('covers')));
  $effect(() => {
    void session.host?.library.version;
    void refresh();
  });
  onDestroy(() => search?.abort());

  // Returns the reason if the picture could not be used.
  async function save(album: number, picture?: Blob) {
    const response = await fetch(`/api/covers/${album}${picture ? '' : '/remove'}`, { method: 'POST', body: picture });
    if (response.ok) return '';
    const why = (await response.json().catch(() => null))?.error;
    return why ? fromHost(why) : t('The picture could not be saved.');
  }

  async function look() {
    const control = (search = new AbortController());
    const albums = lists.missing;
    let found = 0;
    message = '';
    notFound = new Set();
    try {
      for (const [i, album] of albums.entries()) {
        current = t('Looking for {i} of {total}: {title}', { i: i + 1, total: albums.length, title: album.title });
        const picture = await findCover(album, control.signal, (b) => (busy = b));
        if (picture && !(await save(album.id, picture))) found++;
        else notFound = new Set([...notFound, album.id]);
      }
      message =
        found === albums.length
          ? t('Found {covers}.', { covers: count(found, 'cover') })
          : t('Found {found} of {covers}.', { found, covers: count(albums.length, 'cover') });
    } catch (e) {
      if (control.signal.aborted) message = t('Stopped. Found {covers}.', { covers: count(found, 'cover') });
      else {
        const why = e instanceof Busy ? t('MusicBrainz is too busy right now.') : t('The cover sites could not be reached.');
        message = `${why} ${t('Found {covers} so far. Try again later.', { covers: count(found, 'cover') })}`;
      }
    }
    search = null;
    busy = false;
  }

  async function choose(event: Event, album: number) {
    const input = event.currentTarget as HTMLInputElement;
    const file = input.files?.[0];
    input.value = '';
    if (file) message = await save(album, file);
  }
  const remove = async (album: number) => (message = await save(album));
</script>

{#if lists.missing.length || lists.found.length || message}
  <section>
    <h2>{t('Album covers')}</h2>
    {#if lists.missing.length}
      <p>
        {t('{albums} without a cover.', { albums: count(lists.missing.length, 'album') })}
        {t('Lazy Player can look for covers at MusicBrainz and the Cover Art Archive, two free public collections. This sends them the names of these albums and artists, and nothing else.')}
      </p>
      {#if search}
        <button class="button" onclick={() => search?.abort()}>{t('Stop')}</button>
      {:else}
        <button class="button primary" onclick={look}>{t('Look for covers online')}</button>
      {/if}
    {/if}
    <p aria-live="polite">{search ? `${current}${busy ? ` (${t('MusicBrainz is busy, so this is waiting to try again')})` : ''}` : message}</p>

    {#if lists.missing.length}
      <details open={notFound.size > 0}>
        <summary>{t('Albums without a cover')} ({lists.missing.length})</summary>
        <ul>
          {#each lists.missing as album (album.id)}
            <li>
              <span>{album.title}<small class="muted">{album.artist}{notFound.has(album.id) ? `, ${t('not found online')}` : ''}</small></span>
              <label class="button">
                {t('Choose a picture')}
                <input type="file" accept="image/jpeg,image/png,image/gif,image/bmp" onchange={(e) => choose(e, album.id)} />
              </label>
            </li>
          {/each}
        </ul>
      </details>
    {/if}
    {#if lists.found.length}
      <details open>
        <summary>{t('Covers that were added')} ({lists.found.length})</summary>
        <p class="muted">{t("These are kept in Lazy Player's library. Your music folder is not changed.")}</p>
        <ul>
          {#each lists.found as album (album.id)}
            <li>
              <div class="cover"><Cover artwork={album.artwork} /></div>
              <span>{album.title}<small class="muted">{album.artist}</small></span>
              <button class="button" aria-label={t('Remove the cover of {title}', { title: album.title })} onclick={() => remove(album.id)}>{t('Wrong cover')}</button>
            </li>
          {/each}
        </ul>
      </details>
    {/if}
  </section>
{/if}

<style>
  p {
    max-width: 65ch;
  }
  ul {
    list-style: none;
    margin: 0;
    padding: 0;
  }
  li {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 12px;
    padding: 8px 0;
    border-bottom: 1px solid var(--line);
  }
  li span {
    flex: 1 1 160px;
    overflow-wrap: anywhere;
  }
  small {
    display: block;
  }
  .cover {
    width: 72px;
    flex: none;
  }
  summary {
    cursor: pointer;
    min-height: 40px;
    line-height: 40px;
  }
  label {
    position: relative;
  }
  /* Hidden but still reachable with the keyboard. */
  input {
    position: absolute;
    inset: 0;
    opacity: 0;
    cursor: pointer;
  }
  label:focus-within {
    outline: 3px solid var(--accent);
    outline-offset: 3px;
  }
</style>
