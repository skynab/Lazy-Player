<script lang="ts">
  import { onMount } from 'svelte';
  import { ApiError, control, getState, pair, type HostState } from './api';
  import About from './About.svelte';

  let host = $state<HostState | null>(null);
  let needsPairing = $state(false);
  let error = $state('');
  let code = $state('');
  let showAbout = $state(false);

  let output = $state<'host' | 'here' | null>(null);
  let audio = $state<HTMLAudioElement>();
  let here = $state({ playing: false, position: 0, duration: 0 });
  // While a slider is being dragged, its own value wins over incoming updates.
  let dragging = $state<number | null>(null);

  const now = $derived(output === 'host' && host ? host.player : here);
  const position = $derived(dragging ?? now.position);
  const canPlay = $derived(
    !!host?.track && (output === 'here' || (output === 'host' && host.player.available)),
  );

  function report(e: unknown) {
    if (e instanceof ApiError && e.status === 401) needsPairing = true;
    error = e instanceof ApiError ? e.message : 'The host is not responding. Is Lazy Player still open?';
  }

  async function refresh() {
    try {
      host = await getState();
      output ??= host.isHost && host.player.available ? 'host' : 'here';
      needsPairing = false;
      error = '';
    } catch (e) {
      report(e);
      if (needsPairing) error = '';
    }
  }

  async function submitCode(event: SubmitEvent) {
    event.preventDefault();
    try {
      await pair(code);
      code = '';
      await refresh();
    } catch (e) {
      report(e);
    }
  }

  async function send(action: 'play' | 'pause' | 'seek' | 'volume', value?: number) {
    try {
      host = await control(action, value);
      error = '';
    } catch (e) {
      report(e);
    }
  }

  async function toggle() {
    if (output === 'host') return send(host?.player.playing ? 'pause' : 'play');
    if (!audio) return;
    if (!audio.paused) return audio.pause();
    try {
      await audio.play();
      error = '';
    } catch {
      error = 'This browser could not play the file.';
    }
  }

  async function seek(event: Event) {
    const value = Number((event.currentTarget as HTMLInputElement).value);
    if (output === 'host') await send('seek', value);
    else if (audio) audio.currentTime = value;
    dragging = null;
  }

  function choose(next: 'host' | 'here') {
    if (next === 'host') audio?.pause();
    output = next;
  }

  function syncAudio() {
    if (!audio) return;
    here = {
      playing: !audio.paused && !audio.ended,
      position: audio.currentTime,
      duration: Number.isFinite(audio.duration) ? audio.duration : 0,
    };
  }

  function time(seconds: number) {
    const s = Math.floor(seconds);
    return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, '0')}`;
  }

  // Shows the track on a phone's lock screen, in browsers that support it.
  $effect(() => {
    if (!('mediaSession' in navigator) || !host?.track || output !== 'here') return;
    navigator.mediaSession.metadata = new MediaMetadata({
      title: host.track.title,
      artist: 'Lazy Player',
    });
    navigator.mediaSession.setActionHandler('play', () => void audio?.play());
    navigator.mediaSession.setActionHandler('pause', () => audio?.pause());
  });

  onMount(() => {
    void refresh();
    const timer = setInterval(() => {
      if (!document.hidden && !needsPairing) void refresh();
    }, 1000);
    return () => clearInterval(timer);
  });
</script>

<div class="page">
  <header>
    <h1>Lazy Player</h1>
    <button class="text" onclick={() => (showAbout = !showAbout)}>
      {showAbout ? 'Back to player' : 'About'}
    </button>
  </header>

  {#if error}<p class="error" role="alert">{error}</p>{/if}

  {#if showAbout}
    <About />
  {:else if needsPairing}
    <form class="pair" onsubmit={submitCode}>
      <h2>Connect this device</h2>
      <label for="code">Enter the pairing code shown on the host computer.</label>
      <input
        id="code"
        bind:value={code}
        maxlength="9"
        autocomplete="off"
        autocapitalize="characters"
        spellcheck="false"
        required
      />
      <button class="primary" type="submit">Connect</button>
    </form>
  {/if}

  <!-- Stays in the page while About is open, so music on this device keeps playing. -->
  {#if host && !needsPairing}
    <main hidden={showAbout}>
      <div class={['disc', now.playing && 'spinning']} aria-hidden="true"></div>

      <section class="controls" aria-label="Player">
        {#if host.track}
          <h2>{host.track.title}</h2>
          <p class="muted">{host.track.format.toUpperCase()}</p>
        {:else}
          <h2>No music loaded</h2>
          <p class="muted">Close Lazy Player, then drag a music file onto it to open it.</p>
        {/if}

        <input
          type="range"
          aria-label="Position"
          aria-valuetext={`${time(position)} of ${time(now.duration)}`}
          min="0"
          max={now.duration || 1}
          step="0.1"
          value={position}
          disabled={!canPlay}
          oninput={(e) => (dragging = Number(e.currentTarget.value))}
          onchange={seek}
        />
        <div class="times"><span>{time(position)}</span><span>{time(now.duration)}</span></div>

        <button class="primary play" onclick={toggle} disabled={!canPlay}>
          {now.playing ? 'Pause' : 'Play'}
        </button>

        <fieldset>
          <legend>Play on</legend>
          <label>
            <input
              type="radio"
              name="output"
              checked={output === 'host'}
              disabled={!host.player.available}
              onchange={() => choose('host')}
            />
            {host.isHost ? "This computer's speakers" : "Host computer's speakers"}
          </label>
          <label>
            <input
              type="radio"
              name="output"
              checked={output === 'here'}
              onchange={() => choose('here')}
            />
            {host.isHost ? 'This window (streaming test)' : 'This device'}
          </label>
        </fieldset>

        {#if output === 'host'}
          <label class="volume">
            Volume
            <input
              type="range"
              min="0"
              max="1"
              step="0.01"
              value={host.player.volume}
              onchange={(e) => send('volume', Number(e.currentTarget.value))}
            />
          </label>
        {/if}
      </section>

      {#if host.isHost}
        <section class="share" aria-label="Home sharing">
          {#if host.sharing?.url}
            <p>On another device, open <strong>{host.sharing.url}</strong></p>
            <p>Pairing code <strong class="code">{host.sharing.code}</strong></p>
          {:else if host.sharing}
            <p>Sharing is on, but this computer is not connected to a network.</p>
          {:else}
            <p>Sharing is off. Start Lazy Player with <code>--share</code> to use a phone.</p>
          {/if}
        </section>
      {/if}

      {#if host.track}
        <audio
          bind:this={audio}
          src="/api/stream"
          preload="metadata"
          ontimeupdate={syncAudio}
          onplay={syncAudio}
          onpause={syncAudio}
          onended={syncAudio}
          ondurationchange={syncAudio}
        ></audio>
      {/if}
    </main>
  {/if}
</div>

<style>
  .page {
    max-width: 860px;
    margin: 0 auto;
    padding: max(20px, env(safe-area-inset-top)) 20px max(28px, env(safe-area-inset-bottom));
  }
  header {
    display: flex;
    justify-content: space-between;
    align-items: center;
    margin-bottom: 28px;
  }
  h1 {
    font-size: 1.1rem;
    margin: 0;
  }
  h2 {
    font-size: 1.7rem;
    line-height: 1.2;
    margin: 0;
    overflow-wrap: anywhere;
  }
  main {
    display: grid;
    grid-template-columns: minmax(0, 300px) minmax(0, 1fr);
    gap: 32px 44px;
    align-items: center;
  }
  main[hidden] {
    display: none;
  }
  .disc {
    aspect-ratio: 1;
    border-radius: 50%;
    background:
      radial-gradient(circle, var(--bg) 0 4%, var(--label) 4.5% 34%, transparent 34.5%),
      conic-gradient(#16302e, #2c6f69, #16302e 30%, #16302e 50%, #2c6f69 65%, #16302e 80%);
  }
  .spinning {
    animation: spin 4s linear infinite;
  }
  @keyframes spin {
    to {
      transform: rotate(1turn);
    }
  }
  .muted {
    color: var(--muted);
    margin: 6px 0 0;
  }
  input[type='range'] {
    width: 100%;
    height: 28px;
    margin: 18px 0 0;
    accent-color: var(--accent);
  }
  .times {
    display: flex;
    justify-content: space-between;
    color: var(--muted);
    font-variant-numeric: tabular-nums;
  }
  .primary {
    min-height: 48px;
    padding: 0 28px;
    border: 0;
    border-radius: 24px;
    background: var(--accent);
    color: var(--on-accent);
    font-weight: 600;
  }
  .primary:disabled {
    opacity: 0.45;
    cursor: default;
  }
  .play {
    min-width: 130px;
    margin: 14px 0 22px;
  }
  .text {
    min-height: 44px;
    border: 0;
    background: none;
    color: var(--accent);
  }
  fieldset {
    border: 0;
    margin: 0;
    padding: 0;
  }
  legend {
    padding: 0;
    font-weight: 600;
  }
  fieldset label {
    display: flex;
    gap: 10px;
    align-items: center;
    min-height: 44px;
  }
  input[type='radio'] {
    width: 20px;
    height: 20px;
    margin: 0;
    accent-color: var(--accent);
  }
  .volume {
    display: grid;
    grid-template-columns: auto minmax(0, 220px);
    gap: 14px;
    align-items: center;
    margin-top: 10px;
  }
  .volume input {
    margin: 0;
  }
  .share {
    grid-column: 1 / -1;
    border-top: 1px solid var(--line);
    padding-top: 14px;
  }
  .share p {
    margin: 8px 0;
    overflow-wrap: anywhere;
  }
  .code {
    letter-spacing: 0.12em;
    font-family: ui-monospace, monospace;
  }
  .pair {
    display: grid;
    gap: 16px;
    max-width: 380px;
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
  .error {
    color: var(--error);
    font-weight: 600;
  }
  @media (max-width: 640px) {
    main {
      grid-template-columns: minmax(0, 1fr);
    }
    .disc {
      width: min(58vw, 240px);
      margin: 0 auto;
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .spinning {
      animation: none;
    }
  }
</style>
