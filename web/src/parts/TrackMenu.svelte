<script lang="ts">
  import { onMount } from 'svelte';
  import type { Track } from '../api';
  import { count, language, t } from '../language.svelte';
  import { session } from '../session.svelte';

  // What can be done with one track, or with several at once.
  let { tracks }: { tracks: Track[] } = $props();
  let dialog: HTMLDialogElement;
  let name = $state('');
  const known = $derived(tracks.filter((t) => t.id > 0));
  const one = $derived(tracks.length === 1 ? tracks[0] : null);

  onMount(() => dialog.showModal());

  const close = () => (session.menu = null);  // removing the dialog also closes it
  async function run(work: () => Promise<unknown>) {
    close();
    await work();
  }
  function create(event: SubmitEvent) {
    event.preventDefault();
    void run(() => session.createPlaylist(name.trim(), known));
  }
</script>

<!-- A click on the backdrop lands on the dialog itself. The keyboard has Escape. -->
<!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_noninteractive_element_interactions -->
<dialog
  bind:this={dialog}
  aria-labelledby="menu-title"
  onclose={close}
  onclick={(e) => e.target === dialog && close()}
>
  <div class="content">
    <h2 id="menu-title">{one ? one.title : count(tracks.length, 'song')}</h2>
    {#if one}
      <button onclick={() => run(() => session.add(tracks, true))}>{t('Play next')}</button>
      <button onclick={() => run(() => session.add(tracks))}>{t('Add to queue')}</button>
      {#if one.id > 0}
        <button onclick={() => run(() => session.setFavourite(one, !session.isFavourite(one)))}>
          {session.isFavourite(one) ? t('Remove from favourites') : t('Add to favourites')}
        </button>
      {/if}
    {/if}
    {#if known.length}
      <h3>{t('Add to playlist')}</h3>
      <div class="lists">
        {#each session.playlists as playlist (playlist.id)}
          <button onclick={() => run(() => session.playlist('add', { id: playlist.id, tracks: known.map((t) => t.id) }))}>
            {playlist.name} <span class="muted">{playlist.tracks.toLocaleString(language())}</span>
          </button>
        {/each}
      </div>
      <form onsubmit={create}>
        <input bind:value={name} aria-label={t('Name of a new playlist')} placeholder={t('New playlist')} maxlength="100" autocomplete="off" required />
        <button class="button primary" type="submit">{t('Create')}</button>
      </form>
    {/if}
    <button class="close" onclick={close}>{t('Cancel')}</button>
  </div>
</dialog>

<style>
  dialog {
    width: min(400px, calc(100vw - 24px));
    max-height: min(640px, calc(100dvh - 24px));
    padding: 0;
    border: 1px solid var(--line);
    border-radius: 14px;
    background: var(--surface);
    color: var(--text);
  }
  dialog::backdrop {
    background: rgb(0 0 0 / 45%);
  }
  .content {
    padding: 18px;
  }
  h2 {
    margin: 0 0 8px;
    overflow-wrap: anywhere;
  }
  h3 {
    margin: 16px 0 4px;
    font-size: 0.95rem;
    color: var(--muted);
  }
  .lists {
    max-height: 240px;
    overflow-y: auto;
  }
  .content > button,
  .lists button {
    display: flex;
    justify-content: space-between;
    gap: 12px;
    width: 100%;
    min-height: 46px;
    align-items: center;
    padding: 6px 10px;
    border: 0;
    border-radius: 8px;
    background: none;
    text-align: left;
    overflow-wrap: anywhere;
  }
  .content > button:hover,
  .lists button:hover {
    background: var(--hover);
  }
  form {
    display: flex;
    gap: 8px;
    margin: 10px 0;
  }
  input {
    flex: 1;
    min-width: 0;
    padding: 0 12px;
    border: 1px solid var(--muted);
    border-radius: 8px;
    background: var(--bg);
  }
  .close {
    color: var(--muted);
  }
</style>
