<script lang="ts">
  import { time } from '../format';
  import { later, t } from '../language.svelte';
  import { router } from '../router.svelte';
  import { session } from '../session.svelte';
  import Cover from './Cover.svelte';
  import Icon from './Icon.svelte';

  // While a slider is being dragged, its own value wins over incoming updates.
  let dragging = $state<number | null>(null);
  const now = $derived(session.now);
  const position = $derived(dragging ?? now.position);
  const repeatLabel = $derived(
    t({ off: later('Repeat is off'), all: later('Repeating the queue'), one: later('Repeating this track') }[session.repeat]),
  );

  async function seek(event: Event) {
    await session.seek(Number((event.currentTarget as HTMLInputElement).value));
    dragging = null;
  }
</script>

<footer aria-label={t('Player')}>
  <div class="track">
    {#if session.track}
      <a class="cover" href={router.view === 'now' ? '#/queue' : '#/now'} aria-label={t('Now playing')} title={t('Now playing')}>
        <Cover artwork={session.track.artwork} />
      </a>
      <div class="names">
        {#if session.track.albumId}
          <a href={`#/album/${session.track.albumId}`}>{session.track.title}</a>
        {:else}
          <strong>{session.track.title}</strong>
        {/if}
        <span>{session.track.artist}</span>
      </div>
    {:else}
      <p>{t('Nothing is playing.')}</p>
    {/if}
  </div>

  <div class="centre">
    <div class="buttons">
      <button
        class={['icon extra', session.shuffle && 'on']}
        aria-pressed={session.shuffle}
        aria-label={t('Shuffle')}
        title={t('Shuffle')}
        onclick={() => session.toggleShuffle()}><Icon name="shuffle" /></button
      >
      <button class="icon" aria-label={t('Previous track')} title={t('Previous track')} disabled={!session.track} onclick={() => session.previous()}>
        <Icon name="previous" />
      </button>
      <button
        class="icon play"
        aria-label={now.playing ? t('Pause') : t('Play')}
        title={now.playing ? t('Pause') : t('Play')}
        disabled={!session.track}
        onclick={() => session.toggle()}><Icon name={now.playing ? 'pause' : 'play'} size={26} /></button
      >
      <button class="icon" aria-label={t('Next track')} title={t('Next track')} disabled={!session.track} onclick={() => session.next()}>
        <Icon name="next" />
      </button>
      <button
        class={['icon extra', session.repeat !== 'off' && 'on']}
        aria-label={repeatLabel}
        title={repeatLabel}
        onclick={() => session.cycleRepeat()}
        ><Icon name="repeat" />{#if session.repeat === 'one'}<small>1</small>{/if}</button
      >
    </div>
    <div class="seek">
      <span>{time(position)}</span>
      <input
        type="range"
        aria-label={t('Position')}
        aria-valuetext={t('{position} of {length}', { position: time(position), length: time(now.duration) })}
        min="0"
        max={now.duration || 1}
        step="0.1"
        value={position}
        disabled={!session.track}
        oninput={(e) => (dragging = Number(e.currentTarget.value))}
        onchange={seek}
      />
      <span>{time(now.duration)}</span>
    </div>
  </div>

  <div class="side">
    <span class="volume"><Icon name="volume" /></span>
    <input
      class="volume"
      type="range"
      aria-label={t('Volume')}
      min="0"
      max="1"
      step="0.01"
      value={now.volume}
      oninput={(e) => session.setVolume(Number(e.currentTarget.value))}
    />
    <a class={['icon', router.view === 'queue' && 'on']} href="#/queue" aria-label={t('Queue')} title={t('Queue')}>
      <Icon name="queue" />
    </a>
  </div>
</footer>

<style>
  footer {
    display: grid;
    grid-template-columns: minmax(0, 1fr) minmax(0, 1.4fr) minmax(0, 1fr);
    align-items: center;
    gap: 20px;
    padding: 10px 20px;
    border-top: 1px solid var(--line);
    background: var(--surface);
  }
  .track {
    display: flex;
    align-items: center;
    gap: 12px;
    min-width: 0;
  }
  .track p {
    color: var(--muted);
    margin: 0;
  }
  .cover {
    width: 56px;
    flex: none;
  }
  .names {
    min-width: 0;
  }
  .names > * {
    display: block;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .names a {
    color: inherit;
    font-weight: 600;
    text-decoration: none;
  }
  .names a:hover {
    text-decoration: underline;
  }
  .names span {
    color: var(--muted);
    font-size: 0.9rem;
  }
  .buttons {
    display: flex;
    justify-content: center;
    align-items: center;
    gap: 6px;
  }
  .icon {
    position: relative;
    display: inline-grid;
    place-items: center;
    width: 42px;
    height: 42px;
    border: 0;
    border-radius: 50%;
    background: none;
    color: inherit;
  }
  .icon:hover:not(:disabled) {
    background: var(--hover);
  }
  .icon:disabled {
    opacity: 0.4;
    cursor: default;
  }
  .extra,
  .side .icon {
    color: var(--muted);
  }
  .icon.on {
    color: var(--accent);
    background: var(--hover);
  }
  .icon small {
    position: absolute;
    right: 5px;
    bottom: 3px;
    font-size: 0.7rem;
    font-weight: 700;
  }
  .icon.play,
  .icon.play:hover:not(:disabled) {
    background: var(--accent);
    color: var(--on-accent);
  }
  .seek {
    display: flex;
    align-items: center;
    gap: 10px;
    color: var(--muted);
    font-size: 0.85rem;
    font-variant-numeric: tabular-nums;
  }
  .seek span {
    min-width: 2.6em;
    text-align: center;
  }
  input {
    flex: 1;
    min-width: 0;
    height: 24px;
    margin: 0;
    accent-color: var(--accent);
  }
  .side {
    display: flex;
    align-items: center;
    justify-content: flex-end;
    gap: 8px;
    color: var(--muted);
  }
  .side input {
    max-width: 130px;
  }
  span.volume {
    display: inline-grid;
  }
  @media (max-width: 720px) {
    footer {
      grid-template-columns: minmax(0, 1fr) auto;
      gap: 4px 12px;
      padding: 8px 12px;
    }
    .cover {
      width: 44px;
    }
    .centre {
      display: contents;
    }
    .buttons {
      gap: 0;
    }
    .seek {
      grid-column: 1 / -1;
    }
    .extra,
    .side {
      display: none;
    }
  }
</style>
