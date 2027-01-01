<script lang="ts">
  import { onMount } from 'svelte';
  import { pair } from './api';
  import PlayerBar from './parts/PlayerBar.svelte';
  import { router } from './router.svelte';
  import { session } from './session.svelte';
  import About from './views/About.svelte';
  import Browse from './views/Browse.svelte';
  import LibraryFolders from './views/LibraryFolders.svelte';
  import Queue from './views/Queue.svelte';

  let code = $state('');
  const links = [
    ['albums', 'Albums'],
    ['artists', 'Artists'],
    ['genres', 'Genres'],
    ['songs', 'Songs'],
    ['search', 'Search'],
  ];
  const section = $derived({ album: 'albums', artist: 'artists', genre: 'genres' }[router.view] ?? router.view);

  async function submitCode(event: SubmitEvent) {
    event.preventDefault();
    if (!(await session.attempt(() => pair(code)))) return;
    code = '';
    await session.refresh();
  }

  function keydown(event: KeyboardEvent) {
    // Space plays and pauses, unless it already means something to the focused control.
    const target = event.target as HTMLElement;
    if (event.key !== ' ' || target.closest('button, input, select, a, summary') || !session.track) return;
    event.preventDefault();
    void session.toggle();
  }

  onMount(() => {
    void session.refresh();
    const timer = setInterval(() => {
      if (!document.hidden && !session.needsPairing) void session.refresh();
    }, 500);
    return () => clearInterval(timer);
  });
</script>

<svelte:window onkeydown={keydown} />

{#if session.needsPairing}
  <form class="pair" onsubmit={submitCode}>
    <h1>Connect this device</h1>
    {#if session.error}<p class="error" role="alert">{session.error}</p>{/if}
    <label for="code">Enter the pairing code shown on the host computer.</label>
    <input id="code" bind:value={code} maxlength="9" autocomplete="off" autocapitalize="characters" spellcheck="false" required />
    <button class="button primary" type="submit">Connect</button>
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
        {#if session.host?.isHost}
          <a href="#/library" aria-current={section === 'library' ? 'page' : undefined}>
            Music folders{session.host.library.scanning ? ' (scanning)' : ''}
          </a>
          <a href="#/share" aria-current={section === 'share' ? 'page' : undefined}>Other devices</a>
        {/if}
        <a href="#/about" aria-current={section === 'about' ? 'page' : undefined}>About</a>
      </div>
    </nav>

    <main>
      {#if session.error}
        <p class="error" role="alert">{session.error} <button class="small" onclick={() => (session.error = '')}>Dismiss</button></p>
      {/if}
      {#if router.view === 'queue'}
        <Queue />
      {:else if router.view === 'library'}
        <LibraryFolders />
      {:else if router.view === 'about'}
        <About />
      {:else if router.view === 'share'}
        <h1>Other devices</h1>
        {#if session.host?.sharing?.url}
          <p>On a phone or computer on the same network, open <strong>{session.host.sharing.url}</strong></p>
          <p>Then enter the pairing code <strong class="code">{session.host.sharing.code}</strong></p>
        {:else if session.host?.sharing}
          <p>Sharing is on, but this computer is not connected to a network.</p>
        {:else}
          <p>Sharing is off. To use a phone, start Lazy Player with <code>--share</code>.</p>
        {/if}
      {:else}
        <Browse />
      {/if}
    </main>
    <PlayerBar />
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
  .code {
    letter-spacing: 0.12em;
    font-family: ui-monospace, monospace;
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
