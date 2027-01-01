<script lang="ts">
  import { onMount } from 'svelte';
  import { pair } from './api';
  import { keepScreenOn } from './background';
  import PlayerBar from './parts/PlayerBar.svelte';
  import TrackMenu from './parts/TrackMenu.svelte';
  import { router } from './router.svelte';
  import { session } from './session.svelte';
  import About from './views/About.svelte';
  import Browse from './views/Browse.svelte';
  import Devices from './views/Devices.svelte';
  import Folders from './views/Folders.svelte';
  import Help from './views/Help.svelte';
  import History from './views/History.svelte';
  import LibraryFolders from './views/LibraryFolders.svelte';
  import NowPlaying from './views/NowPlaying.svelte';
  import Playlists from './views/Playlists.svelte';
  import Queue from './views/Queue.svelte';

  let code = $state('');
  // Set when another copy of Lazy Player opened this page in its own window.
  const home = new URLSearchParams(location.search).get('home') ?? '';
  const links = [
    ['albums', 'Albums'],
    ['artists', 'Artists'],
    ['genres', 'Genres'],
    ['songs', 'Songs'],
    ['years', 'Years'],
    ['folders', 'Folders'],
    ['playlists', 'Playlists'],
    ['favourites', 'Favourites'],
    ['history', 'History'],
    ['search', 'Search'],
  ];
  const section = $derived({ album: 'albums', artist: 'artists', genre: 'genres', year: 'years', playlist: 'playlists' }[router.view] ?? router.view);

  async function submitCode(event: SubmitEvent) {
    event.preventDefault();
    if (!(await session.attempt(() => pair(code)))) return;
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
    if (!linkCode || !session.needsPairing) return;
    if (await session.attempt(() => pair(linkCode))) await session.connect();
  }

  onMount(() => {
    const stop = session.follow();
    return stop;
  });
  const awake = $derived(session.screenOn && session.now.playing);
  $effect(() => keepScreenOn(awake));
  $effect(() => {
    if (router.view === 'pair') void connect();
  });
</script>

<svelte:window onkeydown={keydown} />

{#snippet goHome()}
  {#if /^\d{2,5}$/.test(home)}<a href={`http://127.0.0.1:${home}/`}>Back to my own music</a>{/if}
{/snippet}

{#if session.needsPairing}
  <form class="pair" onsubmit={submitCode}>
    <h1>Connect this device</h1>
    {#if session.error}<p class="error" role="alert">{session.error}</p>{/if}
    <label for="code">Enter the pairing code shown on the host computer.</label>
    <input id="code" bind:value={code} maxlength="9" autocomplete="off" autocapitalize="characters" spellcheck="false" required />
    <button class="button primary" type="submit">Connect</button>
    {@render goHome()}
  </form>
{:else}
  <div class="shell">
    <nav aria-label="Library">
      <p class="brand">Lazy Player</p>
      {#each links as [view, label] (view)}
        <a href={`#/${view}`} aria-current={section === view ? 'page' : undefined}>{label}</a>
      {/each}
      <a class="narrow" href="#/queue" aria-current={section === 'queue' ? 'page' : undefined}>Queue</a>
      <div class="rest">
        {@render goHome()}
        {#if session.host?.isHost}
          <a href="#/library" aria-current={section === 'library' ? 'page' : undefined}>
            Music folders{session.host.library.scanning ? ' (scanning)' : ''}
          </a>
          <a href="#/share" aria-current={section === 'share' ? 'page' : undefined}>Other devices</a>
        {/if}
        <a href="#/help" aria-current={section === 'help' ? 'page' : undefined}>Help</a>
        <a href="#/about" aria-current={section === 'about' ? 'page' : undefined}>About</a>
      </div>
    </nav>

    <main>
      {#if session.error}
        <p class="error" role="alert">{session.error} <button class="small" onclick={() => (session.error = '')}>Dismiss</button></p>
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
    padding: 18px 12px;
    border-right: 1px solid var(--line);
    overflow-y: auto;
  }
  .brand {
    margin: 0 0 16px;
    padding: 0 10px;
    font-weight: 700;
  }
  nav a {
    display: block;
    padding: 10px;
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
