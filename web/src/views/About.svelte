<script lang="ts">
  import { dependencies } from '../../../third_party/dependencies.json';
  import { later, t } from '../language.svelte';
  import { session } from '../session.svelte';

  const groups = [
    { kind: 'shipped', title: later('Included in Lazy Player') },
    { kind: 'system', title: later('Provided by your system') },
    { kind: 'build', title: later('Used only to build and test it') },
  ];

  // Each licence is a file of its own, fetched when it is opened.
  const files = import.meta.glob<string>(['../../../third_party/licenses/*.txt', '../../../LICENSE'], {
    query: '?raw',
    import: 'default',
  });
  const own = '../../../LICENSE';
  const fileOf = (name: string) => `../../../third_party/licenses/${name}.txt`;
  let texts = $state<Record<string, string>>({});

  async function load(event: Event, file: string) {
    if (!(event.currentTarget as HTMLDetailsElement).open || texts[file]) return;
    texts[file] = await files[file]().catch(() => t('The text could not be loaded. Is Lazy Player still open?'));
  }
</script>

{#snippet licence(file: string, label: string)}
  <details ontoggle={(e) => load(e, file)}>
    <summary>{label}</summary>
    <pre>{texts[file] ?? t('Loading…')}</pre>
  </details>
{/snippet}

<section>
  <h1>{t('About Lazy Player')}</h1>
  <p>
    {session.host ? t('Version {version}.', { version: session.host.version }) : ''}
    {t('A home music player, released under the Apache License 2.0. It uses the third-party software listed here.')}
  </p>
  {@render licence(own, t('Licence of Lazy Player'))}
  {#each groups as group (group.kind)}
    <h2>{t(group.title)}</h2>
    <ul>
      {#each dependencies.filter((d) => d.kind === group.kind) as d (d.name)}
        <li>
          <a href={d.url} target="_blank" rel="noreferrer">{d.name}</a>
          {d.version}
          <span>{d.licence}. {d.purpose}.</span>
          {#if files[fileOf(d.name)]}{@render licence(fileOf(d.name), t('Licence text'))}{/if}
        </li>
      {/each}
    </ul>
  {/each}
</section>

<style>
  section {
    max-width: 65ch;
    line-height: 1.5;
  }
  ul {
    list-style: none;
    padding: 0;
  }
  li {
    padding: 10px 0;
    border-top: 1px solid var(--line);
  }
  li span {
    display: block;
    color: var(--muted);
  }
  a {
    color: var(--accent);
  }
  summary {
    min-height: 36px;
    line-height: 36px;
    cursor: pointer;
    color: var(--muted);
  }
  pre {
    max-height: 320px;
    overflow: auto;
    padding: 12px;
    border: 1px solid var(--line);
    border-radius: 8px;
    background: var(--surface);
    font-size: 0.8rem;
    white-space: pre-wrap;
    overflow-wrap: anywhere;
  }
</style>
