<script lang="ts">
  import { onMount } from 'svelte';
  import { get, pair, post } from './api';
  import icon from './icon.svg';
  import { keepScreenOn } from './background';
  import { later, t, trayWords } from './language.svelte';
  import LanguagePicker from './parts/LanguagePicker.svelte';
  import PlayerBar from './parts/PlayerBar.svelte';
  import TrackMenu from './parts/TrackMenu.svelte';
  import { router } from './router.svelte';
  import { session } from './session.svelte';
  import About from './views/About.svelte';
  import Browse from './views/Browse.svelte';
  import Devices from './views/Devices.svelte';
  import Folders from './views/Folders.svelte';
  import Health from './views/Health.svelte';
  import Help from './views/Help.svelte';
  import History from './views/History.svelte';
  import LibraryFolders from './views/LibraryFolders.svelte';
  import NowPlaying from './views/NowPlaying.svelte';
  import Playlists from './views/Playlists.svelte';
  import Queue from './views/Queue.svelte';

  let code = $state('');
  let usesPassword = $state(false);
  // Set when another copy of Lazy Player opened this page in its own window.
  const home = new URLSearchParams(location.search).get('home') ?? '';
  const links = [
    ['albums', later('Albums')],
    ['artists', later('Artists')],
    ['genres', later('Genres')],
    ['songs', later('Songs')],
    ['years', later('Years')],
    ['folders', later('Folders')],
    ['playlists', later('Playlists')],
    ['favourites', later('Favourites')],
    ['history', later('History')],
    ['search', later('Search')],
  ];
  const section = $derived({ album: 'albums', artist: 'artists', genre: 'genres', year: 'years', playlist: 'playlists' }[router.view] ?? router.view);

  // Whether the host wants its password, or the code it shows.
  async function findOut() {
    usesPassword = await get<{ password: boolean }>('pair').then((r) => r.password, () => usesPassword);
    return usesPassword;
  }

  async function submitCode(event: SubmitEvent) {
    event.preventDefault();
    const paired = await session.attempt(() => pair(usesPassword ? code.normalize('NFC') : code));
    if (!paired) return void (await findOut()); // it may have changed meanwhile
    code = '';
    await session.connect();
  }

  function keydown(event: KeyboardEvent) {
    // Space plays and pauses, unless it already means something to the focused control.
    const target = event.target as HTMLElement;
    if (event.key !== ' ' || target.closest('button, input, select, a, summary, dialog') || !session.track) return;
    event.preventDefault();
    void session.toggle();
  }

  // A QR code opens "#/pair/CODE". The code then leaves the address, so it is not bookmarked.
  async function connect() {
    const linkCode = router.view === 'pair' ? router.parts[1] : '';
    if (linkCode) location.replace('#/albums');
    await session.connect();
    if (!linkCode || !session.needsPairing || (await findOut())) return;
    if (await session.attempt(() => pair(linkCode))) await session.connect();
  }

  onMount(() => {
    const stop = session.follow();
    return stop;
  });
  const awake = $derived(session.screenOn && session.now.playing);
  $effect(() => keepScreenOn(awake));
  const isHost = $derived(session.host?.isHost ?? false);
  $effect(() => {
    if (isHost) void post('words', trayWords()).catch(() => {}); // the menu then stays as it was
  });
  $effect(() => {
    if (session.needsPairing) void findOut();
  });
  $effect(() => {
    if (router.view === 'pair') void connect();
  });
</script>

<svelte:window onkeydown={keydown} />

{#snippet goHome()}
  {#if /^\d{2,5}$/.test(home)}<a href={`http://127.0.0.1:${home}/`}>{t('Back to my own music')}</a>{/if}
{/snippet}

{#if session.needsPairing}
  <form class="pair" onsubmit={submitCode}>
    <img src={icon} alt="" width="72" height="72" />
    <h1>{t('Connect this device')}</h1>
    {#if session.error}<p class="error" role="alert">{session.error}</p>{/if}
    {#if usesPassword}
      <label for="password">{t('Enter the password for this music.')}</label>
      <input id="password" type="password" bind:value={code} maxlength="100" autocomplete="current-password" required />
    {:else}
      <label for="code">{t('Enter the pairing code shown on the host computer.')}</label>
      <input id="code" class="code" bind:value={code} maxlength="9" autocomplete="off" autocapitalize="characters" spellcheck="false" required />
    {/if}
    <button class="button primary" type="submit">{t('Connect')}</button>
    {@render goHome()}
    <LanguagePicker />
  </form>
{:else}
  <div class="shell">
    <nav aria-label={t('Library')}>
      <p class="brand"><img src={icon} alt="" width="28" height="28" />Lazy Player</p>
      {#each links as [view, label] (view)}
        <a href={`#/${view}`} aria-current={section === view ? 'page' : undefined}>{t(label)}</a>
      {/each}
      <a class="narrow" href="#/queue" aria-current={section === 'queue' ? 'page' : undefined}>{t('Queue')}</a>
      <div class="rest">
        {@render goHome()}
        {#if session.host?.isHost}
          <a href="#/library" aria-current={section === 'library' ? 'page' : undefined}>
            {session.host.library.scanning ? t('Music folders (scanning)') : t('Music folders')}
          </a>
          <a href="#/health" aria-current={section === 'health' ? 'page' : undefined}>{t('File health')}</a>
          <a href="#/share" aria-current={section === 'share' ? 'page' : undefined}>{t('Other devices')}</a>
        {/if}
        <a href="#/help" aria-current={section === 'help' ? 'page' : undefined}>{t('Help')}</a>
        <a href="#/about" aria-current={section === 'about' ? 'page' : undefined}>{t('About')}</a>
        <LanguagePicker />
      </div>
    </nav>

    <main>
      {#if session.error}
        <p class="error" role="alert">{session.error} <button class="small" onclick={() => (session.error = '')}>{t('Dismiss')}</button></p>
      {/if}
      {#if router.view === 'queue'}
        <Queue />
      {:else if router.view === 'playlists' || router.view === 'playlist' || router.view === 'favourites'}
        <Playlists />
      {:else if router.view === 'now'}
        <NowPlaying />
      {:else if router.view === 'history'}
        <History />
      {:else if router.view === 'folders'}
        <Folders />
      {:else if router.view === 'library'}
        <LibraryFolders />
      {:else if router.view === 'health' && isHost}
        <Health />
      {:else if router.view === 'help'}
        <Help />
      {:else if router.view === 'about'}
        <About />
      {:else if router.view === 'share'}
        <Devices />
      {:else}
        <Browse />
      {/if}
    </main>
    <PlayerBar />
    {#if session.menu}<TrackMenu tracks={session.menu} />{/if}
  </div>
{/if}

<style>
  .shell {
    height: 100dvh;
    display: grid;
    grid-template: minmax(0, 1fr) auto / 200px minmax(0, 1fr);
    padding-top: env(safe-area-inset-top);
    padding-bottom: env(safe-area-inset-bottom);
  }
  .shell > :global(footer) {
    grid-column: 1 / -1;
  }
  nav {
    display: flex;
    flex-direction: column;
    padding: 12px;
    border-right: 1px solid var(--line);
    overflow-y: auto;
  }
  .brand {
    display: flex;
    align-items: center;
    gap: 8px;
    margin: 0 0 16px;
    padding: 0 10px;
    font-weight: 700;
  }
  nav a {
    display: block;
    padding: 6px 10px;
    border-radius: 8px;
    color: var(--muted);
    text-decoration: none;
  }
  nav a:hover {
    background: var(--hover);
  }
  nav a[aria-current] {
    color: var(--accent);
    background: var(--hover);
    font-weight: 600;
  }
  .rest {
    margin-top: auto;
    padding-top: 20px;
    font-size: 0.92rem;
  }
  .narrow {
    display: none;
  }
  .rest > :global(select) {
    margin: 8px 4px 0;
  }
  @media (pointer: coarse) {
    nav a {
      padding: 10px;
    }
  }
  main {
    overflow-y: auto;
    padding: 24px 32px 40px;
  }
  .error {
    color: var(--error);
    font-weight: 600;
  }
  .pair {
    display: grid;
    gap: 16px;
    max-width: 420px;
    margin: 0 auto;
    padding: 40px 20px;
  }
  .pair input {
    height: 56px;
    padding: 0 16px;
    border: 1px solid var(--muted);
    border-radius: 10px;
    background: var(--surface);
    font-size: 1.5rem;
  }
  .pair .code {
    letter-spacing: 0.15em;
    text-transform: uppercase;
  }
  @media (max-width: 720px) {
    .shell {
      grid-template: auto minmax(0, 1fr) auto / minmax(0, 1fr);
    }
    nav {
      flex-direction: row;
      padding: 4px 8px;
      border-right: 0;
      border-bottom: 1px solid var(--line);
      overflow-x: auto;
      scrollbar-width: none; /* the cut-off last item shows that there is more */
    }
    .brand {
      display: none;
    }
    nav a {
      padding: 12px 10px;
      white-space: nowrap;
    }
    .narrow {
      display: block;
    }
    .rest {
      display: flex;
      margin: 0;
      padding: 0;
      font-size: inherit;
    }
    main {
      padding: 16px 16px 28px;
    }
  }
</style>
