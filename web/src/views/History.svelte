<script lang="ts">
  import { get, post, type PlayedTrack } from '../api';
  import { count, language, t } from '../language.svelte';
  import TrackList from '../parts/TrackList.svelte';
  import { session } from '../session.svelte';

  let lists = $state.raw<{ recent: PlayedTrack[]; most: PlayedTrack[] } | null>(null);
  let shown = $state<'recent' | 'most'>('recent');
  let clearing = $state(false);
  const list = $derived(lists?.[shown] ?? []);
  const tracks = $derived(list.map((p) => p.track));
  const notes = $derived(
    Object.fromEntries(list.map((p) => [p.track.id, shown === 'most' ? count(p.times, 'time') : when(p.last)])),
  );

  $effect(() => {
    void session.host?.library.lists;
    void session.attempt(async () => (lists = await get('history')));
  });

  function when(seconds: number) {
    const date = new Date(seconds * 1000);
    const today = new Date().toDateString() === date.toDateString();
    return today
      ? date.toLocaleTimeString(language(), { hour: '2-digit', minute: '2-digit' })
      : date.toLocaleDateString(language(), { day: 'numeric', month: 'short' });
  }

  async function clear() {
    clearing = false;
    await session.attempt(() => post('history/clear'));
    await session.refresh();
  }
</script>

<h1>{t('History')}</h1>
<div class="actions">
  <button class="button" aria-pressed={shown === 'recent'} onclick={() => (shown = 'recent')}>{t('Recently played')}</button>
  <button class="button" aria-pressed={shown === 'most'} onclick={() => (shown = 'most')}>{t('Most played')}</button>
</div>
{#if tracks.length}
  <TrackList {tracks} kind="mixed" {notes} />
  {#if session.host?.isHost}
    <div class="actions end">
      {#if clearing}
        <span>{t('Forget everything that was played?')}</span>
        <button class="button danger" onclick={clear}>{t('Clear history')}</button>
        <button class="button" onclick={() => (clearing = false)}>{t('Keep')}</button>
      {:else}
        <button class="button" onclick={() => (clearing = true)}>{t('Clear history')}</button>
      {/if}
    </div>
  {/if}
{:else if lists}
  <p class="muted">{t('Nothing yet. A song counts once about half of it has played.')}</p>
{/if}

<style>
  .actions {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 10px;
    margin-bottom: 20px;
  }
  .end {
    margin: 24px 0 0;
  }
  .button[aria-pressed='true'] {
    border-color: var(--accent);
    color: var(--accent);
    font-weight: 600;
  }
  .danger {
    color: var(--error);
  }
</style>
