<script lang="ts">
  import type { Levelling } from '../api';
  import { canKeepScreenOn } from '../background';
  import { time } from '../format';
  import { count, t } from '../language.svelte';
  import Icon from '../parts/Icon.svelte';
  import { session } from '../session.svelte';

  const queue = $derived(session.queue);
  const total = $derived(queue.reduce((sum, e) => sum + e.track.duration, 0));
  const hostSpeakers = $derived(session.host?.isHost ? t("This computer's speakers") : t("Host computer's speakers"));
</script>

<div class="heading">
  <h1>{t('Queue')}</h1>
  {#if queue.length}
    <div class="actions">
      <button class="button" onclick={() => (session.menu = queue.map((e) => e.track))}>{t('Save as playlist')}</button>
      <button class="button" onclick={() => session.clear()}>{t('Clear')}</button>
    </div>
  {/if}
</div>

<fieldset>
  <legend>{t('Play on')}</legend>
  <label>
    <input
      type="radio"
      name="output"
      checked={session.onHost}
      disabled={!session.host?.player.available}
      onchange={() => session.choose('host')}
    />
    {hostSpeakers}
  </label>
  <label>
    <input type="radio" name="output" checked={!session.onHost} onchange={() => session.choose('here')} />
    {session.host?.isHost ? t('This window (streaming test)') : t('This device')}
  </label>
</fieldset>

{#if canKeepScreenOn}
  <label class="check">
    <input type="checkbox" checked={session.screenOn} onchange={(e) => session.setScreenOn(e.currentTarget.checked)} />
    {t('Keep the screen on while music plays')}
  </label>
{/if}

<label class="level">
  {t('Even volume')}
  <select
    value={session.host?.levelling.mode ?? 'off'}
    onchange={(e) => session.setLevelling(e.currentTarget.value as Levelling)}
  >
    <option value="off">{t('Off')}</option>
    <option value="albums">{t('Between albums')}</option>
    <option value="songs">{t('Between all songs')}</option>
  </select>
  {#if session.host?.levelling.mode !== 'off' && session.host?.levelling.left}
    <span class="muted">{t('Measuring: {songs} left', { songs: count(session.host.levelling.left, 'song') })}</span>
  {/if}
</label>

<div class="modes">
  <button
    class="button round"
    aria-pressed={session.shuffle}
    aria-label={t('Shuffle')}
    title={t('Shuffle')}
    onclick={() => session.toggleShuffle()}><Icon name="shuffle" /></button
  >
  <button class="button" onclick={() => session.cycleRepeat()}>
    {{ off: t('Repeat: off'), all: t('Repeat: queue'), one: t('Repeat: track') }[session.repeat]}
  </button>
</div>

{#if queue.length}
  <p class="muted">{count(queue.length, 'track')}, {time(total)}</p>
  <ol>
    {#each queue as entry, i (entry.key)}
      <li class={{ current: entry.key === session.key }}>
        <button class="row" onclick={() => session.jump(entry.key)}>
          <span class="title">{entry.track.title}</span>
          <span class="muted">{entry.track.artist}</span>
        </button>
        <button class="small" aria-label={t('Move {title} up', { title: entry.track.title })} disabled={i === 0} onclick={() => session.move(entry.key, i - 1)}>
          <Icon name="up" size={20} />
        </button>
        <button class="small" aria-label={t('Move {title} down', { title: entry.track.title })} disabled={i === queue.length - 1} onclick={() => session.move(entry.key, i + 1)}>
          <Icon name="down" size={20} />
        </button>
        <button class="small" aria-label={t('Remove {title}', { title: entry.track.title })} onclick={() => session.remove(entry.key)}>
          <Icon name="close" size={18} />
        </button>
      </li>
    {/each}
  </ol>
{:else}
  <p class="muted">{t('The queue is empty. Play an album, or use “Add” beside any song.')}</p>
{/if}

<style>
  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: 8px;
  }
  .heading {
    display: flex;
    justify-content: space-between;
    align-items: center;
  }
  fieldset {
    display: flex;
    flex-wrap: wrap;
    gap: 0 24px;
    border: 0;
    margin: 0;
    padding: 0;
  }
  legend {
    padding: 0;
    font-weight: 600;
  }
  fieldset label,
  .check {
    display: flex;
    gap: 10px;
    align-items: center;
    min-height: 44px;
  }
  input {
    width: 20px;
    height: 20px;
    margin: 0;
    accent-color: var(--accent);
  }
  .level {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 6px 12px;
    min-height: 44px;
    font-weight: 600;
  }
  .level .muted {
    font-weight: 400;
  }
  select {
    min-height: 36px;
    border: 1px solid var(--muted);
    border-radius: 6px;
    background: var(--surface);
  }
  .modes {
    display: none;
    gap: 10px;
    margin-top: 10px;
  }
  ol {
    list-style: none;
    padding: 0;
    margin: 0;
  }
  li {
    display: flex;
    align-items: center;
    border-bottom: 1px solid var(--line);
    content-visibility: auto;
    contain-intrinsic-size: auto 57px;
  }
  li:hover {
    background: var(--hover);
  }
  .row {
    flex: 1;
    min-width: 0;
    min-height: 56px;
    padding: 6px 8px;
    border: 0;
    background: none;
    text-align: left;
  }
  .row span {
    display: block;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .current .title {
    color: var(--accent);
    font-weight: 600;
  }
  @media (max-width: 720px) {
    .modes {
      display: flex;
    }
  }
</style>
