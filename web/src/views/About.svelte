<script lang="ts">
  import { dependencies } from '../../../third_party/dependencies.json';

  const groups = [
    { kind: 'shipped', title: 'Included in Lazy Player' },
    { kind: 'system', title: 'Provided by your system' },
    { kind: 'build', title: 'Used only to build and test it' },
  ];
</script>

<section>
  <h2>About Lazy Player</h2>
  <p>
    A home music player, released under the Apache License 2.0. It uses the third-party software
    listed here. Full licence texts are in <code>THIRD_PARTY_NOTICES.md</code>.
  </p>
  {#each groups as group (group.kind)}
    <h3>{group.title}</h3>
    <ul>
      {#each dependencies.filter((d) => d.kind === group.kind) as d (d.name)}
        <li>
          <a href={d.url} target="_blank" rel="noreferrer">{d.name}</a>
          {d.version}
          <span>{d.licence}. {d.purpose}.</span>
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
</style>
