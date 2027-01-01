<script lang="ts">
  import type { Track } from '../api';
  import { time } from '../format';
  import { session } from '../session.svelte';

  // "album" shows track numbers; "mixed" shows the album of each track instead.
  let { tracks, kind, albumArtist = '' }: { tracks: Track[]; kind: 'album' | 'mixed'; albumArtist?: string } =
    $props();
  const discs = $derived(new Set(tracks.map((t) => t.disc || 1)).size > 1);
</script>

<ol>
  {#each tracks as track, i (track.id)}
    {#if kind === 'album' && discs && (i === 0 || (tracks[i - 1].disc || 1) !== (track.disc || 1))}
      <li class="disc">Disc {track.disc || 1}</li>
    {/if}
    <li class={{ current: session.track?.id === track.id, off: !track.playable }}>
      <button class="row" onclick={() => session.play(tracks, i)} disabled={!track.playable}>
        {#if kind === 'album'}<span class="number">{track.track || ''}</span>{/if}
        <span class="name">
          <span class="title">{track.title}</span>
          {#if !track.playable}
            <span class="sub">Cannot be played yet</span>
          {:else if kind === 'mixed'}
            <span class="sub">{track.artist}{track.album ? `, ${track.album}` : ''}</span>
          {:else if track.artist !== albumArtist}
            <span class="sub">{track.artist}</span>
          {/if}
        </span>
        <span class="time">{time(track.duration)}</span>
      </button>
      {#if track.playable}
        <button class="small" onclick={() => session.add([track], true)} aria-label={`Play ${track.title} next`}>
          Next
        </button>
        <button class="small" onclick={() => session.add([track])} aria-label={`Add ${track.title} to the queue`}>
          Add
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
  .off {
    color: var(--muted);
  }
  .row:disabled {
    cursor: default;
  }
</style>
