<script lang="ts">
  import { get, post, type LibraryInfo } from '../api';
  import { count, fromHost, language, later, t } from '../language.svelte';
  import AlbumCovers from '../parts/AlbumCovers.svelte';
  import { session } from '../session.svelte';

  // Provided by the desktop window on Windows.
  const pickFolder = (window as { pickFolder?: () => Promise<string> }).pickFolder;
  const reasons: Record<string, string> = {
    guessed: later('Tags were missing, so names were taken from the folder or file name'),
    garbled: later('Text is in an old encoding and may look wrong'),
    duplicate: later('The same track appears more than once'),
    protected: later('Copy-protected, so they cannot be played'),
    unreadable: later('Damaged, or not really music files'),
    'no album': later('No album name was found'),
  };

  let info = $state.raw<LibraryInfo | null>(null);
  let path = $state('');
  let removing = $state('');
  const library = $derived(session.host?.library);

  $effect(() => {
    void library?.version;
    void session.attempt(async () => (info = await get<LibraryInfo>('library')));
  });

  async function change(action: 'add' | 'remove' | 'scan', folder = '') {
    const result = await session.attempt(() => post<LibraryInfo>(`library/${action}`, { path: folder }));
    removing = '';
    if (result === undefined) return false;
    info = result;
    await session.refresh();
    return true;
  }

  async function browse() {
    const folder = await pickFolder?.();
    if (folder) await change('add', folder);
  }

  async function submit(event: SubmitEvent) {
    event.preventDefault();
    if (await change('add', path.trim())) path = '';
  }
</script>

<h1>{t('Music folders')}</h1>
<p>{t('Lazy Player looks for music in these folders and everything inside them. It changes your files only if you ask for it under File health.')}</p>

{#if info}
  <ul class="folders">
    {#each info.folders as folder (folder)}
      <li>
        <span>{folder}</span>
        {#if removing === folder}
          <button class="button danger" onclick={() => change('remove', folder)}>{t('Remove from library')}</button>
          <button class="button" onclick={() => (removing = '')}>{t('Keep')}</button>
        {:else}
          <button class="button" disabled={library?.scanning} onclick={() => (removing = folder)}>{t('Remove')}</button>
        {/if}
      </li>
    {/each}
  </ul>

  <form onsubmit={submit}>
    {#if pickFolder}
      <button type="button" class="button primary" onclick={browse}>{t('Choose a folder')}</button>
    {/if}
    <label for="path">{pickFolder ? t('Or enter its full path') : t('Full path of a music folder')}</label>
    <div>
      <input id="path" bind:value={path} placeholder={t('D:\\Music or /home/me/Music')} spellcheck="false" autocomplete="off" required />
      <button class="button" type="submit">{t('Add')}</button>
    </div>
  </form>

  <section aria-live="polite">
    {#if library?.scanning}
      <p>
        {library.total
          ? t('Scanning: {done} of {files}', { done: library.done.toLocaleString(language()), files: count(library.total, 'new file') })
          : t('Scanning for changes')}
      </p>
      <progress max={library.total || undefined} value={library.total ? library.done : undefined}></progress>
    {:else if info.folders.length}
      <p>
        {count(info.tracks, 'track')}, {count(info.albums, 'album')}, {count(info.artists, 'artist')}{info.unavailable
          ? ` (${t('{tracks} not available now', { tracks: count(info.unavailable, 'track') })})`
          : ''}
      </p>
      <button class="button" onclick={() => change('scan')}>{t('Scan again')}</button>
    {/if}
    {#if library?.problem}<p class="problem">{fromHost(library.problem)}</p>{/if}
  </section>

  <AlbumCovers />

  {#if Object.keys(info.attention).length}
    <h2>{t('May need a look')}</h2>
    <p><a href="#/health">{t('File health has tools for duplicates and missing information')}</a></p>
    {#each Object.entries(info.attention) as [reason, files] (reason)}
      <details>
        <summary>{t(reasons[reason] ?? reason)} ({files.length.toLocaleString(language())})</summary>
        <ul>
          {#each files.slice(0, 500) as file (file)}<li>{file}</li>{/each}
          {#if files.length > 500}<li>{t('and {n} more', { n: (files.length - 500).toLocaleString(language()) })}</li>{/if}
        </ul>
      </details>
    {/each}
  {/if}
{/if}

<style>
  p {
    max-width: 65ch;
  }
  .folders {
    list-style: none;
    padding: 0;
  }
  .folders li {
    display: flex;
    align-items: center;
    flex-wrap: wrap;
    gap: 8px;
    padding: 8px 0;
    border-bottom: 1px solid var(--line);
  }
  .folders span {
    flex: 1 1 200px;
    overflow-wrap: anywhere;
  }
  .danger,
  .problem {
    color: var(--error);
  }
  form {
    margin: 22px 0;
  }
  label {
    display: block;
    margin: 16px 0 6px;
  }
  form div {
    display: flex;
    gap: 8px;
    max-width: 560px;
  }
  input {
    flex: 1;
    min-width: 0;
    height: 42px;
    padding: 0 12px;
    border: 1px solid var(--muted);
    border-radius: 8px;
    background: var(--surface);
  }
  progress {
    width: 100%;
    max-width: 560px;
    accent-color: var(--accent);
  }
  summary {
    cursor: pointer;
    min-height: 40px;
    line-height: 40px;
  }
  details ul {
    margin: 0 0 12px;
    color: var(--muted);
    overflow-wrap: anywhere;
  }
</style>
