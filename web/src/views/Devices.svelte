<script lang="ts">
  import { get, post, type HostState } from '../api';
  import { deviceName, fromHost, t } from '../language.svelte';
  import Bold from '../parts/Bold.svelte';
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

  let password = $state('');
  let showing = $state(false);
  let locked = $state('');
  async function setPassword(value: string) {
    busy = true;
    locked = '';
    const had = sharing?.password;
    const done = await session.attempt(async () => {
      await session.accept(await post<HostState>('sharing/password', { password: value.normalize('NFC') }));
      return true;
    });
    if (done) {
      password = '';
      showing = false;
      locked = !value ? t('The password was removed.') : had ? t('The password was changed.') : t('The password was set.');
    }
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
    return days < 1 ? t('Last used in the last day') : days === 1 ? t('Last used yesterday') : t('Last used {days} days ago', { days });
  }
</script>

<h1>{t('Other devices')}</h1>

{#if sharing}
  <h2>{t("Share this computer's music")}</h2>
  <p>{t('Phones and computers on your home network can play this library in their browser. Each one needs the pairing code, or your password, once.')}</p>
  <button class={['button', !sharing.on && 'primary']} disabled={busy} onclick={() => change(sharing.on ? 'off' : 'on')}>
    {sharing.on ? t('Turn sharing off') : t('Turn sharing on')}
  </button>
  {#if sharing.problem}<p class="problem" role="alert">{fromHost(sharing.problem)}</p>{/if}

  {#if sharing.on && sharing.urls.length}
    <div class="connect">
      <img src={`/api/sharing/qr?for=${encodeURIComponent(sharing.urls[0] + sharing.code)}`} alt={t('QR code that connects a phone')} />
      <div>
        <h3>{t('Phone or tablet')}</h3>
        <p>{t('Connect it to the same Wi-Fi, then point its camera at this code.')} {#if sharing.password}{t('It then asks for the password.')}{/if}</p>
        <h3>{t('Computer')}</h3>
        <p>
          {#if sharing.password}
            <Bold text={t('Open **{address}** and enter the password', { address: sharing.urls[0] })} />
          {:else}
            <Bold text={t('Open **{address}** and enter the code **{code}**', { address: sharing.urls[0], code: sharing.code })} code={sharing.code} />
          {/if}
        </p>
        {#if sharing.urls.length > 1}
          <p class="muted">{t('If that address does not work, try {addresses}', { addresses: sharing.urls.slice(1).join(', ') })}</p>
        {/if}
      </div>
    </div>
    <details>
      <summary>{t('A device cannot connect?')}</summary>
      <ul>
        <li>{t('Check that it is on the same network, and not on a guest network or using mobile data.')}</li>
        <li>
          <Bold
            text={t("If Windows asks whether to allow Lazy Player, choose **private networks**. That only works if your home Wi-Fi is set to “Private”: look in Settings, Network & internet, under the network's properties.")}
          />
        </li>
        <li>{t('This computer must be awake.')}</li>
      </ul>
    </details>
  {:else if sharing.on}
    <p>{t('Sharing is on, but this computer is not connected to a network.')}</p>
  {/if}

  <h2>{t('Password')}</h2>
  <p>
    {sharing.password
      ? t('A password is set. A new device has to enter it before it can connect.')
      : t('You can choose a password that devices have to enter before they can connect. It replaces the pairing code.')}
  </p>
  <form
    class="password"
    onsubmit={(e) => {
      e.preventDefault();
      void setPassword(password);
    }}
  >
    <label for="new-password">{sharing.password ? t('New password') : t('Password')}</label>
    <input id="new-password" type={showing ? 'text' : 'password'} bind:value={password} minlength="6" maxlength="100" autocomplete="new-password" autocapitalize="off" spellcheck="false" required />
    <button class="button" disabled={busy}>{sharing.password ? t('Change password') : t('Set password')}</button>
    {#if sharing.password}
      <button class="button" type="button" disabled={busy} onclick={() => setPassword('')}>{t('Remove password')}</button>
    {/if}
  </form>
  <label class="check"><input type="checkbox" bind:checked={showing} /> {t('Show what I type')}</label>
  <p role="status">{locked}</p>
  <p class="muted">{t('Setting or changing it disconnects every paired device, and each has to enter the new one. Use at least 6 characters, and not a password you use elsewhere.')}</p>

  {#if sharing.devices.length}
    <h2>{t('Paired devices')}</h2>
    <ul class="devices">
      {#each sharing.devices as device (device.id)}
        <li>
          <span>{deviceName(device.name)}<small class="muted">{lastUsed(device.seen)}</small></span>
          {#if removing === device.id}
            <button class="button danger" disabled={busy} onclick={() => change('remove', device.id)}>{t('Remove device')}</button>
            <button class="button" onclick={() => (removing = '')}>{t('Keep')}</button>
          {:else}
            <button class="button" aria-label={t('Remove {title}', { title: deviceName(device.name) })} onclick={() => (removing = device.id)}>{t('Remove')}</button>
          {/if}
        </li>
      {/each}
    </ul>
    <p class="muted">
      {sharing.password
        ? t('A removed device can come back with the password. To keep it out, change the password.')
        : t('A removed device must be paired again. The pairing code changes too.')}
    </p>
  {/if}

  {#if startup.possible}
    <h2>{t('Start with Windows')}</h2>
    <label class="check">
      <input type="checkbox" checked={startup.on} onchange={setStartup} />
      {t('Start Lazy Player when I sign in to Windows')}
    </label>
    <p class="muted">{t('It opens in the tray beside the clock, without a window. Useful if other devices play music from this computer.')}</p>
  {/if}

  <h2>{t('Play from another computer')}</h2>
  <p>{t('If Lazy Player is sharing music on another computer, you can open it here.')}</p>
  <button class="button" disabled={looking} onclick={look}>{looking ? t('Looking…') : t('Look for other computers')}</button>
  <div aria-live="polite">
    {#if hosts?.length}
      <ul class="devices">
        {#each hosts as host (host.url)}
          <li>
            <span>{host.name}<small class="muted">{host.url}</small></span>
            <a class="button primary" href={`${host.url}/?home=${location.port}`}>{t('Open')}</a>
          </li>
        {/each}
      </ul>
    {:else if hosts}
      <p>{t('None found. Check that sharing is on there, and that both computers are on the same network.')}</p>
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
  .password {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 10px;
  }
  .password input {
    flex: 0 1 260px;
    min-width: 0;
    height: 40px;
    padding: 0 12px;
    border: 1px solid var(--muted);
    border-radius: 8px;
    background: var(--surface);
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
