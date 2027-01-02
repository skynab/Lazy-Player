<script lang="ts">
  import { get, post, type HostState } from '../api';
  import { count, language, later, t } from '../language.svelte';
  import { session } from '../session.svelte';

  type Tool = 'duplicates' | 'organise' | 'rename' | 'names' | 'tags' | 'covers' | 'embed' | 'forget';
  interface Item {
    from: string;
    to: string;
    sure: boolean;
    files: number;
    tracks?: number[]; // given where one file can be in several items
  }
  interface Plan {
    id: string;
    tool: Tool;
    items: Item[];
    leftOut: number;
  }
  interface Health {
    undo: { tool: Tool; time: number; changes: number } | null;
    removed: { files: number; bytes: number; folder: string };
    result: { tool: Tool | 'delete'; undone: boolean; done: number; stopped: boolean; failed: { path: string; reason: string }[] } | null;
  }

  const titles: Record<string, string> = {
    duplicates: later('Remove duplicates'),
    organise: later('Organise into folders'),
    rename: later('Clean up file names'),
    names: later('Clean up artist and album names'),
    tags: later('Fill in missing information'),
    covers: later('Save album covers'),
    embed: later('Save album covers'),
    forget: later('Forget missing songs'),
    delete: later('Delete for good'),
  };
  // What a person agrees to. {files} is a number of files.
  const warnings: Record<Tool, string> = {
    duplicates: later('{files} will be moved out of your music, into a folder named “Lazy Player removed files”. Playlists will use the copy that stays. You can put the files back until you delete them for good.'),
    organise: later('{files} will be moved on this computer. Other programs that use these files, such as another music player, will not find them at their old place.'),
    rename: later('{files} will get a new name on this computer. Other programs that use these files, such as another music player, will not find them under their old name.'),
    names: later('The artist and album names inside {files} will be changed. Other music programs will show the new names too.'),
    tags: later('Names will be written into {files}. Other music programs will show them too.'),
    covers: later('A picture named “cover.jpg” will be added to {files}. Nothing is replaced.'),
    embed: later('A cover will be added inside {files}, which makes each a little larger. Songs that have a picture are left alone.'),
    forget: later('{files} will be taken out of the library. This cannot be undone, but a song that comes back is found again by the next scan.'),
  };
  const nothing: Record<Tool, string> = {
    duplicates: later('No duplicates were found.'),
    organise: later('Everything is in its place already.'),
    rename: later('All names are fine already.'),
    names: later('All names are fine already.'),
    tags: later('Nothing is missing that Lazy Player can fill in.'),
    covers: later('No album folder needs a cover.'),
    embed: later('No song needs a cover.'),
    forget: later('No songs are missing.'),
  };
  const leftOut: Partial<Record<Tool, string>> = {
    organise: later('{files} would stay where they are, because information is missing or an album would be mixed up with another. “Fill in missing information” can help.'),
    rename: later('{files} would keep their name, because information is missing. “Fill in missing information” can help.'),
    covers: later('{files} are in folders that hold more than one album, so a picture there would be wrong for some.'),
    forget: later('{files} are on a drive that is not connected, so they are kept.'),
  };
  const reasons: Record<string, string> = Object.fromEntries(
    [
      later('It is no longer there'),
      later('Another file with that name is already there'),
      later('It is in use or may not be changed'),
      later('The copy to keep is no longer there'),
      later('The two copies are no longer the same'),
      later('It could not be written, so it was left as it was'),
    ].map((r) => [r, r]),
  );

  const kPage = 200;
  let health = $state.raw<Health | null>(null);
  let plan = $state.raw<Plan | null>(null);
  let chosen = $state.raw(new Set<number>());
  let shown = $state(kPage);
  let looking = $state<Tool | ''>('');
  let empty = $state.raw<{ tool: Tool; text: string } | null>(null);
  let layout = $state('artist-album');
  let rename = $state(true);
  let place = $state<'covers' | 'embed'>('covers');
  let asking = $state.raw<{ title: string; text: string; button: string; backup: boolean; run: () => Promise<unknown> } | null>(null);
  let dialog = $state<HTMLDialogElement>();

  const library = $derived(session.host?.library);
  const result = $derived(health?.result);
  const busy = $derived(!!library?.scanning || !!looking);
  const files = $derived.by(() => {
    const picked = plan?.items.filter((_, i) => chosen.has(i)) ?? [];
    const tracks = new Set(picked.flatMap((item) => item.tracks ?? []));
    return tracks.size + picked.reduce((n, item) => n + (item.tracks ? 0 : item.files), 0);
  });

  $effect(() => {
    void library?.version;
    void library?.changing;
    void session.attempt(async () => (health = await get<Health>('health')));
  });
  $effect(() => dialog?.showModal());

  async function look(tool: Tool, options: object = {}) {
    looking = tool;
    empty = null;
    const found = await session.attempt(() => post<Plan>('health/plan', { tool, ...options }));
    looking = '';
    if (!found) return;
    const rest = found.leftOut && leftOut[tool] ? ` ${t(leftOut[tool], { files: count(found.leftOut, 'file') })}` : '';
    if (!found.items.length) {
      empty = { tool, text: t(nothing[tool]) + rest };
      return;
    }
    plan = { ...found, tool };
    chosen = new Set(found.items.flatMap((item, i) => (item.sure ? [i] : [])));
    shown = kPage;
    document.querySelector('main')?.scrollTo(0, 0);
  }

  function toggle(i: number) {
    const next = new Set(chosen);
    if (!next.delete(i)) next.add(i);
    chosen = next;
  }
  const all = (on: boolean) => (chosen = new Set(on ? plan?.items.keys() : []));

  // Nothing is changed before this question is answered.
  function askApply() {
    const { id, tool } = plan!;
    const items = [...chosen];
    asking = {
      title: t(titles[tool]),
      text: t(warnings[tool], { files: tool === 'covers' ? count(files, 'folder') : count(files, 'file') }),
      button: t('Yes, go ahead'),
      backup: tool !== 'forget',
      run: async () => {
        session.accept(await post<HostState>('health/apply', { id, items }));
        plan = null;
      },
    };
  }
  const askUndo = () =>
    (asking = {
      title: t('Undo the last change'),
      text: t('“{title}” will be taken back: files return to how and where they were.', { title: t(titles[health!.undo!.tool]) }),
      button: t('Undo'),
      backup: false,
      run: async () => session.accept(await post<HostState>('health/undo')),
    });
  const askDelete = () =>
    (asking = {
      title: t('Delete for good'),
      text: t('The duplicates put aside ({files}) will be deleted from this computer. This cannot be undone.', { files: count(health!.removed.files, 'file') }),
      button: t('Delete for good'),
      backup: false,
      run: async () => session.accept(await post<HostState>('health/delete')),
    });
  async function agree() {
    const run = asking!.run;
    asking = null;
    await session.attempt(run);
  }
  const stop = () => session.attempt(async () => session.accept(await post<HostState>('health/stop')));

  const size = (bytes: number) => t('{n} MB', { n: Math.ceil(bytes / 1e6).toLocaleString(language()) });
  const when = (seconds: number) => new Date(seconds * 1000).toLocaleString(language(), { dateStyle: 'medium', timeStyle: 'short' });
</script>

{#snippet tool(name: Tool, text: string, button: string, options: () => object = () => ({}))}
  <p>{text}</p>
  <button class="button" disabled={busy} onclick={() => look(name, options())}>{looking === name ? t('Looking…') : button}</button>
  {#if empty?.tool === name}<p class="muted" role="status">{empty.text}</p>{/if}
{/snippet}

<h1>{plan ? t(titles[plan.tool]) : t('File health')}</h1>

{#if library?.changing}
  <section aria-live="polite">
    <p>{t('Changing your files: {done} of {total}', { done: library.done.toLocaleString(language()), total: library.total.toLocaleString(language()) })}</p>
    <progress max={library.total || undefined} value={library.total ? library.done : undefined}></progress>
    <button class="button" onclick={stop}>{t('Stop')}</button>
  </section>
{:else if plan}
  <p>{t('Nothing has been changed yet. Look through the list, and untick what you want to leave as it is.')}</p>
  {#if plan.leftOut && leftOut[plan.tool]}
    <p class="muted">{t(leftOut[plan.tool]!, { files: count(plan.leftOut, 'file') })}</p>
  {/if}
  {#if plan.tool === 'duplicates' && plan.items.some((i) => !i.sure)}
    <p>{t('Exact copies are ticked. The others are the same song in another file, for example with a different quality, so check those yourself.')}</p>
  {:else if plan.tool === 'names' && plan.items.some((i) => !i.sure)}
    <p>{t('Names that differ by more than capitals and punctuation are not ticked, because they may be different artists.')}</p>
  {/if}
  <div class="actions">
    <button class="button primary" disabled={!chosen.size || busy} onclick={askApply}>
      {t('Continue with {n} of {total}', { n: chosen.size.toLocaleString(language()), total: plan.items.length.toLocaleString(language()) })}
    </button>
    <button class="button" onclick={() => (plan = null)}>{t('Cancel')}</button>
    <button class="small" onclick={() => all(true)}>{t('Tick all')}</button>
    <button class="small" onclick={() => all(false)}>{t('Untick all')}</button>
  </div>
  <ul class="plan">
    {#each plan.items.slice(0, shown) as item, i (i)}
      <li>
        <label>
          <input type="checkbox" checked={chosen.has(i)} onchange={() => toggle(i)} />
          <span>
            {item.from}
            {#if plan.tool === 'duplicates'}
              <small class="muted">{item.sure ? t('Exact copy of {path}', { path: item.to }) : t('Same song as {path}', { path: item.to })}</small>
            {:else if item.to}
              <small class="muted">
                {plan.tool === 'embed' ? item.to : `→ ${item.to}`}{plan.tool === 'names' || plan.tool === 'embed' ? ` (${count(item.files, 'file')})` : ''}
              </small>
            {/if}
          </span>
        </label>
      </li>
    {/each}
  </ul>
  {#if plan.items.length > shown}
    <button class="button" onclick={() => (shown += kPage)}>{t('Show more')}</button>
  {/if}
{:else}
  <p>{t('These tools tidy the music files on this computer. Each one first shows what it would do, and changes nothing until you agree. Other devices cannot use them.')}</p>

  {#if result}
    <section class="result" role="status">
      <strong>{t(titles[result.tool])}</strong>
      <p>
        {result.undone ? t('Undone: {n}.', { n: result.done.toLocaleString(language()) }) : t('Done: {n}.', { n: result.done.toLocaleString(language()) })}
        {#if result.stopped}{t('It stopped before the end.')}{/if}
      </p>
      {#if result.failed.length}
        <details>
          <summary>{t('Could not be changed')} ({result.failed.length.toLocaleString(language())})</summary>
          <ul>
            {#each result.failed.slice(0, 500) as f, i (i)}<li>{f.path}<small class="muted">{t(reasons[f.reason] ?? f.reason)}</small></li>{/each}
          </ul>
        </details>
      {/if}
    </section>
  {/if}
  {#if health?.undo}
    <div class="row">
      <span>{t('Last change: {title}, {date}', { title: t(titles[health.undo.tool]), date: when(health.undo.time) })}</span>
      <button class="button" disabled={busy} onclick={askUndo}>{t('Undo')}</button>
    </div>
  {/if}
  {#if health?.removed.files}
    <div class="row">
      <span>{t('Duplicates put aside: {files}, {size}', { files: count(health.removed.files, 'file'), size: size(health.removed.bytes) })}</span>
      <button class="button danger" disabled={busy} onclick={askDelete}>{t('Delete for good')}</button>
    </div>
  {/if}
  {#if library?.scanning}<p class="muted" role="status">{t('Lazy Player is scanning your music. These tools can be used when it has finished.')}</p>{/if}

  <h2>{t(titles.duplicates)}</h2>
  {@render tool('duplicates', t('Finds songs that are on the same album more than once, and keeps the best copy of each.'), t('Look for duplicates'))}

  <h2>{t(titles.organise)}</h2>
  <div class="options">
    <label>
      {t('Organise by')}
      <select bind:value={layout}>
        <option value="artist-album">{t('Artist, then album')}</option>
        <option value="album">{t('Album')}</option>
        <option value="genre">{t('Genre, artist, then album')}</option>
        <option value="artist">{t('Artist only')}</option>
        <option value="songs">{t('Song, all in one folder')}</option>
      </select>
    </label>
    <label><input type="checkbox" bind:checked={rename} /> {t('Also name files after the song')}</label>
  </div>
  <p class="muted">
    {t('Example: {path}', {
      path: {
        'artist-album': `Artist/Album/${rename ? '01 - Song' : '…'}.mp3`,
        album: `Album (Artist)/${rename ? '01 - Song' : '…'}.mp3`,
        genre: `Genre/Artist/Album/${rename ? '01 - Song' : '…'}.mp3`,
        artist: `Artist/${rename ? 'Song' : '…'}.mp3`,
        songs: `${rename ? 'Artist - Song' : '…'}.mp3`,
      }[layout] ?? '',
    })}
    {#if layout === 'artist' || layout === 'songs'}
      {t('Folders will hold several albums, so cover pictures cannot move along. Save the covers inside the songs first.')}
    {/if}
  </p>
  {@render tool('organise', t('Moves songs into folders by their artist and album, inside the same music folder. Covers and lyrics go with them, and folders left empty are removed.'), t('See what would move'), () => ({ option: layout, rename }))}

  <h2>{t(titles.rename)}</h2>
  {@render tool('rename', t('Names files after their songs, such as “01 - Song.mp3”, without moving them to another folder.'), t('Look at file names'))}

  <h2>{t(titles.names)}</h2>
  {@render tool('names', t('Finds artists and albums that are spelled in more than one way, such as “Beatles” and “The Beatles”, and uses the most common spelling for all.'), t('Look for different spellings'))}

  <h2>{t(titles.tags)}</h2>
  {@render tool('tags', t('Some files do not say what they are, so Lazy Player took their names from the folder and file name. This writes those names into the files.'), t('Look for missing information'))}

  <h2>{t(titles.covers)}</h2>
  <div class="options">
    <label>
      {t('Save covers')}
      <select bind:value={place}>
        <option value="covers">{t('In the album folders')}</option>
        <option value="embed">{t('Inside the songs')}</option>
      </select>
    </label>
  </div>
  {@render tool(place, t('Saves covers from the library with your music, so that other programs can show them too. To find missing covers online first, use “Look for covers online” under Music folders.'), t('Look for albums to add covers to'))}
  <p><a href="#/library">{t('Music folders')}</a></p>

  <h2>{t(titles.forget)}</h2>
  {@render tool('forget', t('Takes songs out of the library whose files you deleted or moved yourself. No files are changed.'), t('Look for missing songs'))}
{/if}

{#if asking}
  <dialog bind:this={dialog} aria-labelledby="ask-title" onclose={() => (asking = null)}>
    <h2 id="ask-title">{asking.title}</h2>
    <p>{asking.text}</p>
    {#if asking.backup}
      <p><strong>{t('This changes your own files. Have a backup of your music before you go on.')}</strong></p>
      <p>{t('You can undo it on this page afterwards.')}</p>
    {/if}
    <div class="actions">
      <!-- The safe choice comes first, so it also has the focus. -->
      <button class="button" onclick={() => (asking = null)}>{t('Cancel')}</button>
      <button class="button danger" onclick={agree}>{asking.button}</button>
    </div>
  </dialog>
{/if}

<style>
  p {
    max-width: 65ch;
  }
  .danger {
    color: var(--error);
    border-color: var(--error);
  }
  .actions,
  .row,
  .options {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 10px;
    margin: 14px 0;
  }
  .options {
    gap: 10px 24px;
  }
  .row {
    padding: 8px 0;
    border-bottom: 1px solid var(--line);
  }
  .row span {
    flex: 1 1 220px;
  }
  .result {
    max-width: 65ch;
    padding: 12px 16px;
    border: 1px solid var(--line);
    border-radius: 10px;
    background: var(--surface);
  }
  .result p {
    margin: 4px 0;
  }
  ul {
    list-style: none;
    margin: 0;
    padding: 0;
    overflow-wrap: anywhere;
  }
  .plan li {
    border-bottom: 1px solid var(--line);
  }
  .plan label {
    display: flex;
    gap: 12px;
    padding: 8px 0;
    cursor: pointer;
  }
  .plan span {
    min-width: 0;
  }
  .plan + button {
    margin-top: 16px;
  }
  small {
    display: block;
  }
  input[type='checkbox'] {
    flex: none;
    width: 18px;
    height: 18px;
    margin: 2px 0 0;
    vertical-align: text-bottom;
    accent-color: var(--accent);
  }
  select {
    min-height: 36px;
    border: 1px solid var(--muted);
    border-radius: 6px;
    background: var(--surface);
    color: inherit;
    font: inherit;
  }
  progress {
    display: block;
    width: 100%;
    max-width: 560px;
    margin-bottom: 16px;
    accent-color: var(--accent);
  }
  summary {
    cursor: pointer;
    min-height: 40px;
    line-height: 40px;
  }
  dialog {
    width: min(480px, calc(100vw - 24px));
    padding: 20px;
    border: 1px solid var(--line);
    border-radius: 14px;
    background: var(--surface);
    color: var(--text);
  }
  dialog::backdrop {
    background: rgb(0 0 0 / 45%);
  }
  dialog h2 {
    margin: 0 0 8px;
  }
  dialog .actions {
    justify-content: flex-end;
    margin-bottom: 0;
  }
</style>
