<script lang="ts">
  import { get, post, type HostState } from '../api';
  import { session } from '../session.svelte';

  const sharing = $derived(session.host?.sharing);
  let busy = $state(false);
  let removing = $state('');
  let hosts = $state.raw<{ name: string; url: string }[] | null>(null);
  let looking = $state(false);

  async function change(action: 'on' | 'off' | 'remove', id = '') {
    busy = true;
    await session.attempt(async () => session.accept(await post<HostState>(`sharing/${action}`, { id })));
    removing = '';
    busy = false;
  }

  let startup = $state.raw({ possible: false, on: false });
  void get<typeof startup>('startup').then((r) => (startup = r), () => {});
  async function setStartup(event: Event) {
    const box = event.currentTarget as HTMLInputElement;
    const result = await session.attempt(() => post<typeof startup>('startup', { on: box.checked }));
    if (result) startup = result;
    else box.checked = startup.on;
  }

  async function look() {
    looking = true;
    hosts = (await session.attempt(() => get<{ name: string; url: string }[]>('hosts'))) ?? null;
    looking = false;
  }

  function lastUsed(seconds: number) {
    const days = Math.floor((Date.now() / 1000 - seconds) / 86400);
    return days < 1 ? 'in the last day' : days === 1 ? 'yesterday' : `${days} days ago`;
  }
</script>

<h1>Other devices</h1>

{#if sharing}
  <h2>Share this computer's music</h2>
  <p>Phones and computers on your home network can play this library in their browser. Each one needs the pairing code once.</p>
  <button class={['button', !sharing.on && 'primary']} disabled={busy} onclick={() => change(sharing.on ? 'off' : 'on')}>
    {sharing.on ? 'Turn sharing off' : 'Turn sharing on'}
  </button>
  {#if sharing.problem}<p class="problem" role="alert">{sharing.problem}</p>{/if}

  {#if sharing.on && sharing.urls.length}
    <div class="connect">
      <img src={`/api/sharing/qr?for=${encodeURIComponent(sharing.urls[0] + sharing.code)}`} alt="QR code that connects a phone" />
      <div>
        <h3>Phone or tablet</h3>
        <p>Connect it to the same Wi-Fi, then point its camera at this code.</p>
        <h3>Computer</h3>
        <p>Open <strong class="address">{sharing.urls[0]}</strong> and enter the code <strong class="code">{sharing.code}</strong></p>
        {#if sharing.urls.length > 1}
          <p class="muted">If that address does not work, try {sharing.urls.slice(1).join(' or ')}</p>
        {/if}
      </div>
    </div>
    <details>
      <summary>A device cannot connect?</summary>
      <ul>
        <li>Check that it is on the same network, and not on a guest network or using mobile data.</li>
        <li>
          If Windows asks whether to allow Lazy Player, choose <strong>private networks</strong>. That only works if your
          home Wi-Fi is set to “Private”: look in Settings, Network &amp; internet, under the network's properties.
        </li>
        <li>This computer must be awake.</li>
      </ul>
    </details>
  {:else if sharing.on}
    <p>Sharing is on, but this computer is not connected to a network.</p>
  {/if}

  {#if sharing.devices.length}
    <h2>Paired devices</h2>
    <ul class="devices">
      {#each sharing.devices as device (device.id)}
        <li>
          <span>{device.name}<small class="muted">Last used {lastUsed(device.seen)}</small></span>
          {#if removing === device.id}
            <button class="button danger" disabled={busy} onclick={() => change('remove', device.id)}>Remove device</button>
            <button class="button" onclick={() => (removing = '')}>Keep</button>
          {:else}
            <button class="button" aria-label={`Remove ${device.name}`} onclick={() => (removing = device.id)}>Remove</button>
          {/if}
        </li>
      {/each}
    </ul>
    <p class="muted">A removed device must be paired again. The pairing code changes too.</p>
  {/if}

  {#if startup.possible}
    <h2>Start with Windows</h2>
    <label class="check">
      <input type="checkbox" checked={startup.on} onchange={setStartup} />
      Start Lazy Player when I sign in to Windows
    </label>
    <p class="muted">It opens in the tray beside the clock, without a window. Useful if other devices play music from this computer.</p>
  {/if}

  <h2>Play from another computer</h2>
  <p>If Lazy Player is sharing music on another computer, you can open it here.</p>
  <button class="button" disabled={looking} onclick={look}>{looking ? 'Looking…' : 'Look for other computers'}</button>
  <div aria-live="polite">
    {#if hosts?.length}
      <ul class="devices">
        {#each hosts as host (host.url)}
          <li>
            <span>{host.name}<small class="muted">{host.url}</small></span>
            <a class="button primary" href={`${host.url}/?home=${location.port}`}>Open</a>
          </li>
        {/each}
      </ul>
    {:else if hosts}
      <p>None found. Check that sharing is on there, and that both computers are on the same network.</p>
    {/if}
  </div>
{/if}

<style>
  p {
    max-width: 65ch;
  }
  h3 {
    font-size: 1rem;
    margin: 0;
  }
  h3 + p {
    margin: 4px 0 18px;
  }
  .connect {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 16px 28px;
    margin: 24px 0 8px;
  }
  .connect > div {
    flex: 1 1 260px;
  }
  img {
    width: 220px;
    height: 220px;
    border-radius: 8px;
  }
  .address {
    overflow-wrap: anywhere;
  }
  .code {
    letter-spacing: 0.12em;
    font-family: ui-monospace, monospace;
  }
  .check {
    display: flex;
    align-items: center;
    gap: 10px;
    min-height: 44px;
  }
  .check input {
    width: 20px;
    height: 20px;
    margin: 0;
    accent-color: var(--accent);
  }
  .problem,
  .danger {
    color: var(--error);
  }
  summary {
    cursor: pointer;
    min-height: 40px;
    line-height: 40px;
  }
  details li {
    max-width: 65ch;
    margin-bottom: 8px;
  }
  .devices {
    list-style: none;
    padding: 0;
  }
  .devices li {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 8px;
    padding: 8px 0;
    border-bottom: 1px solid var(--line);
  }
  .devices span {
    flex: 1 1 180px;
    overflow-wrap: anywhere;
  }
  small {
    display: block;
  }
</style>
