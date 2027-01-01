<script lang="ts">
  import { get, post, type LibraryInfo } from '../api';
  import { count } from '../format';
  import AlbumCovers from '../parts/AlbumCovers.svelte';
  import { session } from '../session.svelte';

  // Provided by the desktop window on Windows.
  const pickFolder = (window as { pickFolder?: () => Promise<string> }).pickFolder;
  const reasons: Record<string, string> = {
    guessed: 'Tags were missing, so names were taken from the folder or file name',
    garbled: 'Text is in an old encoding and may look wrong',
    duplicate: 'The same track appears more than once',
    protected: 'Copy-protected, so they cannot be played',
    unreadable: 'Damaged, or not really music files',
    'no album': 'No album name was found',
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

<h1>Music folders</h1>
<p>Lazy Player looks for music in these folders and everything inside them. It never changes your files.</p>

{#if info}
  <ul class="folders">
    {#each info.folders as folder (folder)}
      <li>
        <span>{folder}</span>
        {#if removing === folder}
          <button class="button danger" onclick={() => change('remove', folder)}>Remove from library</button>
          <button class="button" onclick={() => (removing = '')}>Keep</button>
        {:else}
          <button class="button" disabled={library?.scanning} onclick={() => (removing = folder)}>Remove</button>
        {/if}
      </li>
    {/each}
  </ul>

  <form onsubmit={submit}>
    {#if pickFolder}
      <button type="button" class="button primary" onclick={browse}>Choose a folder</button>
    {/if}
    <label for="path">{pickFolder ? 'Or enter its full path' : 'Full path of a music folder'}</label>
    <div>
      <input id="path" bind:value={path} placeholder="D:\Music or /home/me/Music" spellcheck="false" autocomplete="off" required />
      <button class="button" type="submit">Add</button>
    </div>
  </form>

  <section aria-live="polite">
    {#if library?.scanning}
      <p>
        Scanning{library.total ? `: ${library.done.toLocaleString()} of ${count(library.total, 'new file')}` : ' for changes'}
      </p>
      <progress max={library.total || undefined} value={library.total ? library.done : undefined}></progress>
    {:else if info.folders.length}
      <p>
        {count(info.tracks, 'track')}, {count(info.albums, 'album')}, {count(info.artists, 'artist')}{info.unavailable
          ? `. ${count(info.unavailable, 'track')} not available now`
          : ''}
      </p>
      <button class="button" onclick={() => change('scan')}>Scan again</button>
    {/if}
    {#if library?.problem}<p class="problem">{library.problem}</p>{/if}
  </section>

  <AlbumCovers />

  {#if Object.keys(info.attention).length}
    <h2>May need a look</h2>
    {#each Object.entries(info.attention) as [reason, files] (reason)}
      <details>
        <summary>{reasons[reason] ?? reason} ({files.length.toLocaleString()})</summary>
        <ul>
          {#each files.slice(0, 500) as file (file)}<li>{file}</li>{/each}
          {#if files.length > 500}<li>and {(files.length - 500).toLocaleString()} more</li>{/if}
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
