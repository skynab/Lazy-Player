<script lang="ts">
  import type { Track } from '../api';
  import { time } from '../format';
  import { t } from '../language.svelte';
  import { session } from '../session.svelte';
  import Icon from './Icon.svelte';

  // "album" shows track numbers; "mixed" shows the album of each track instead.
  let {
    tracks,
    kind,
    albumArtist = '',
    notes = {}, // shown instead of the length, by track id
  }: { tracks: Track[]; kind: 'album' | 'mixed'; albumArtist?: string; notes?: Record<number, string> } = $props();
  const discs = $derived(new Set(tracks.map((t) => t.disc || 1)).size > 1);
</script>

<ol>
  {#each tracks as track, i (track.id)}
    {#if kind === 'album' && discs && (i === 0 || (tracks[i - 1].disc || 1) !== (track.disc || 1))}
      <li class="disc">{t('Disc {n}', { n: track.disc || 1 })}</li>
    {/if}
    <li class={{ current: session.track?.id === track.id, off: !track.playable }}>
      <button class="row" onclick={() => session.play(tracks, i)} disabled={!track.playable}>
        {#if kind === 'album'}<span class="number">{track.track || ''}</span>{/if}
        <span class="name">
          <span class="title">{track.title}</span>
          {#if !track.playable}
            <span class="sub">{t('Not available, damaged or protected')}</span>
          {:else if kind === 'mixed'}
            <span class="sub">{track.artist}{track.album ? `, ${track.album}` : ''}</span>
          {:else if track.artist !== albumArtist}
            <span class="sub">{track.artist}</span>
          {/if}
        </span>
        <span class="time">{notes[track.id] ?? time(track.duration)}</span>
      </button>
      {#if track.playable}
        {#if track.id > 0}
          <button
            class={['small wide', session.isFavourite(track) && 'loved']}
            aria-pressed={session.isFavourite(track)}
            aria-label={t('Favourite: {title}', { title: track.title })}
            onclick={() => session.setFavourite(track, !session.isFavourite(track))}><Icon name={session.isFavourite(track) ? 'loved' : 'heart'} size={19} /></button
          >
        {/if}
        <button class="small wide" onclick={() => session.add([track], true)} aria-label={t('Play {title} next', { title: track.title })}>
          {t('Next')}
        </button>
        <button class="small wide" onclick={() => session.add([track])} aria-label={t('Add {title} to the queue', { title: track.title })}>
          {t('Add')}
        </button>
        <button class="small" onclick={() => (session.menu = [track])} aria-label={t('More for {title}', { title: track.title })}>
          <Icon name="more" size={20} />
        </button>
      {/if}
    </li>
  {/each}
</ol>

<style>
  ol {
    list-style: none;
    margin: 0;
    padding: 0;
  }
  li {
    display: flex;
    align-items: center;
    border-bottom: 1px solid var(--line);
    content-visibility: auto;
    contain-intrinsic-size: auto 53px;
  }
  .disc {
    padding: 22px 8px 8px;
    font-weight: 600;
  }
  .row {
    flex: 1;
    min-width: 0;
    min-height: 52px;
    display: flex;
    align-items: center;
    gap: 14px;
    padding: 6px 8px;
    border: 0;
    background: none;
    text-align: left;
  }
  li:not(.disc):hover {
    background: var(--hover);
  }
  .number {
    width: 24px;
    text-align: right;
    color: var(--muted);
  }
  .name {
    flex: 1;
    min-width: 0;
  }
  .title,
  .sub {
    display: block;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .sub {
    color: var(--muted);
    font-size: 0.88rem;
  }
  .time,
  .number {
    font-variant-numeric: tabular-nums;
  }
  .time {
    color: var(--muted);
  }
  .current .title {
    color: var(--accent);
    font-weight: 600;
  }
  .loved {
    color: var(--accent);
  }
  @media (max-width: 720px) {
    .wide {
      display: none;
    }
  }
  .off {
    color: var(--muted);
  }
  .row:disabled {
    cursor: default;
  }
</style>
