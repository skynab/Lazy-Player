<script lang="ts">
  import { get, type LyricLine } from '../api';
  import { t } from '../language.svelte';
  import Cover from '../parts/Cover.svelte';
  import { session } from '../session.svelte';

  const track = $derived(session.track);
  const id = $derived(track?.id ?? 0);
  let lines = $state.raw<LyricLine[]>([]);
  let loaded = $state(0);
  let list = $state<HTMLElement>();
  let touched = 0; // when the person last scrolled

  $effect(() => {
    const wanted = id;
    lines = [];
    if (!wanted) return;
    let current = true;
    void get<LyricLine[]>(`tracks/${wanted}/lyrics`).then(
      (r) => {
        if (!current) return;
        lines = r;
        loaded = wanted;
      },
      () => current && (loaded = wanted),
    );
    return () => (current = false);
  });

  const timed = $derived((lines[0]?.time ?? -1) >= 0);
  // The last line that has started. A little early, so the eye is ready for it.
  const active = $derived(timed ? lines.filter((l) => l.time <= session.now.position + 0.25).length - 1 : -1);

  $effect(() => {
    const line = list?.children[active] as HTMLElement | undefined;
    // Leave the page alone for a while after the person has scrolled it.
    if (!line || performance.now() - touched < 4000) return;
    const still = matchMedia('(prefers-reduced-motion: reduce)').matches;
    line.scrollIntoView({ block: 'center', behavior: still ? 'auto' : 'smooth' });
  });
  const touch = () => (touched = performance.now());
</script>

<svelte:window onwheel={touch} ontouchmove={touch} />

{#if track}
  <div class="page">
    <div class="song">
      <div class="cover"><Cover artwork={track.artwork} /></div>
      <h1>{track.title}</h1>
      <p>{track.artist}</p>
      {#if track.albumId}<p><a href={`#/album/${track.albumId}`}>{track.album}</a></p>{/if}
    </div>
    <section aria-label={t('Lyrics')}>
      {#if lines.length}
        <ul bind:this={list}>
          {#each lines as line, i (i)}
            <li class={{ active: i === active, timed }}>
              {#if timed && line.text}
                <button aria-current={i === active ? 'true' : undefined} onclick={() => session.seek(line.time)}>{line.text}</button>
              {:else}
                {line.text || '\u00a0'}
              {/if}
            </li>
          {/each}
        </ul>
      {:else if loaded === id}
        <p class="muted">{t("No lyrics for this song. Lazy Player shows them if they are in the song's tags, or in an .lrc file with the same name beside it.")}</p>
      {/if}
    </section>
  </div>
{:else}
  <h1>{t('Now playing')}</h1>
  <p class="muted">{t('Nothing is playing.')}</p>
{/if}

<style>
  .page {
    display: grid;
    grid-template-columns: minmax(200px, 340px) minmax(0, 1fr);
    gap: 48px;
    align-items: start;
  }
  .song {
    position: sticky;
    top: 0;
  }
  h1 {
    margin: 20px 0 6px;
  }
  .song p {
    margin: 4px 0;
    color: var(--muted);
  }
  a {
    color: var(--accent);
  }
  ul {
    list-style: none;
    margin: 0;
    padding: 0;
    font-size: 1.2rem;
    line-height: 1.6;
  }
  li.timed {
    color: var(--muted);
  }
  li.active {
    color: var(--accent);
    font-weight: 600;
  }
  button {
    width: 100%;
    padding: 4px 0;
    border: 0;
    background: none;
    color: inherit;
    font-weight: inherit;
    text-align: left;
  }
  @media (max-width: 720px) {
    .page {
      grid-template-columns: minmax(0, 1fr);
      gap: 20px;
    }
    .song {
      position: static;
      text-align: center;
    }
    .cover {
      width: min(260px, 70vw);
      margin: 0 auto;
    }
  }
</style>
