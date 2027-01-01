import {
  ApiError,
  artworkUrl,
  get,
  post,
  streamUrl,
  type HostState,
  type Levelling,
  type Playlist,
  type QueueEntry,
  type Repeat,
  type Track,
} from './api';
import { holdPlayback } from './background';
import { later, t } from './language.svelte';

const kNoHost = later('The host is not responding. Is Lazy Player still open?');

// The host's state, this device's own playback, and one set of controls for both.
class Session {
  host = $state.raw<HostState | null>(null);
  needsPairing = $state(false);
  error = $state('');
  output = $state<'host' | 'here'>('host');

  // The tracks whose menu is open, and the lists it offers.
  menu = $state.raw<Track[] | null>(null);
  playlists = $state.raw<Playlist[]>([]);
  favourites = $state.raw<Track[]>([]);
  #loved = $derived(new Set(this.favourites.map((t) => t.id)));
  #lists = 0;

  #chosen = false;
  #events: EventSource | null = null;
  #retry = 0;
  #newest = 0;
  // The host sends its position only when it jumps. In between, the clock moves it along.
  #receivedAt = 0;
  #clock = $state(0);
  #hostQueue = $state.raw<QueueEntry[]>([]);
  #hostQueueVersion = 0;
  #failures: number | null = null;

  // Playback on this device.
  #audio = new Audio();
  #queue = $state.raw<QueueEntry[]>([]);
  #unshuffled: QueueEntry[] = [];
  #key = $state(0);
  #nextKey = 1;
  #here = $state({ playing: false, position: 0, duration: 0, volume: 1 });
  #volume = 1;
  #level = 1; // for even volume
  // To tell when a track counts as played: after half of it, or four minutes.
  #listened = { key: 0, seconds: 0, at: 0, counted: false };
  screenOn = $state(localStorage.getItem('screenOn') === 'yes');
  #shuffle = $state(false);
  #repeat = $state<Repeat>('off');

  constructor() {
    const sync = () => {
      const a = this.#audio;
      this.#here = {
        playing: !a.paused && !a.ended,
        position: a.currentTime,
        duration: Number.isFinite(a.duration) ? a.duration : (this.track?.duration ?? 0),
        volume: this.#volume,
      };
    };
    for (const event of ['timeupdate', 'play', 'pause', 'durationchange', 'volumechange', 'emptied'])
      this.#audio.addEventListener(event, sync);
    this.#audio.addEventListener('timeupdate', () => this.#countPlay());
    this.#audio.addEventListener('play', () => holdPlayback(true));
    this.#audio.addEventListener('pause', () => {
      if (!this.#audio.ended) holdPlayback(false); // a song that ends also "pauses"
    });
    for (const event of ['play', 'pause', 'seeked', 'durationchange'])
      this.#audio.addEventListener(event, () => this.#showPosition());
    this.#audio.addEventListener('ended', () => {
      this.#listened.key = 0;
      if (this.#repeat === 'one') void this.#start(this.#key);
      else this.#step(1);
    });
    this.#audio.addEventListener('error', () => {
      holdPlayback(false);
      if (this.#audio.src) 
        this.error = t('“{title}” could not be played on this device.', { title: this.track?.title ?? '…' });
    });
    if ('mediaSession' in navigator) {
      navigator.mediaSession.setActionHandler('play', () => void this.toggle(true));
      navigator.mediaSession.setActionHandler('pause', () => void this.toggle(false));
      navigator.mediaSession.setActionHandler('nexttrack', () => void this.next());
      navigator.mediaSession.setActionHandler('previoustrack', () => void this.previous());
      navigator.mediaSession.setActionHandler('seekto', (e) => void this.seek(e.seekTime ?? 0));
    }
  }

  get onHost() {
    return this.output === 'host';
  }
  get track(): Track | null {
    if (this.onHost) return this.host?.player.track ?? null;
    return this.#queue.find((e) => e.key === this.#key)?.track ?? null;
  }
  get key() {
    return this.onHost ? (this.host?.player.key ?? 0) : this.#key;
  }
  get queue() {
    return this.onHost ? this.#hostQueue : this.#queue;
  }
  get now() {
    if (!this.onHost) return this.#here;
    const player = this.host?.player;
    if (!player) return { playing: false, position: 0, duration: 0, volume: 1 };
    const passed = player.playing ? Math.max(0, this.#clock - this.#receivedAt) / 1000 : 0;
    return { ...player, position: Math.min(player.position + passed, player.duration || Infinity) };
  }
  get shuffle() {
    return this.onHost ? (this.host?.player.shuffle ?? false) : this.#shuffle;
  }
  get repeat(): Repeat {
    return this.onHost ? (this.host?.player.repeat ?? 'off') : this.#repeat;
  }

  // Runs something that may fail, and shows the reason if it does.
  async attempt<T>(work: () => Promise<T>, asked = true): Promise<T | undefined> {
    try {
      const result = await work();
      if (asked) this.error = '';
      return result;
    } catch (e) {
      if (e instanceof ApiError && e.status === 401) this.needsPairing = true;
      else if (e instanceof ApiError) this.error = e.message;
      else this.error = t(kNoHost);
    }
  }

  // Follows the host's state for as long as the page can be seen. Returns a function that stops.
  follow() {
    const update = () => {
      if (document.hidden) this.#disconnect();
      else void this.connect();
    };
    const timer = setInterval(() => {
      if (!document.hidden && this.onHost && this.host?.player.playing) this.#clock = performance.now();
    }, 250);
    document.addEventListener('visibilitychange', update);
    update();
    return () => {
      document.removeEventListener('visibilitychange', update);
      clearInterval(timer);
      this.#disconnect();
    };
  }

  async connect() {
    this.#disconnect();
    this.#newest = 0; // the host may have restarted
    await this.refresh();
    if (document.hidden || this.needsPairing || this.#events) return;
    const events = (this.#events = new EventSource('/api/events'));
    events.onmessage = (e) => void this.attempt(() => this.accept(JSON.parse(e.data)), false);
    events.onerror = () => {
      this.#disconnect();
      // Asking for the state shows whether the host has gone or this device was removed.
      this.#retry = window.setTimeout(() => void this.connect(), 1500);
    };
  }

  #disconnect() {
    clearTimeout(this.#retry);
    this.#events?.close();
    this.#events = null;
  }

  async refresh() {
    try {
      await this.accept(await get<HostState>('state'));
      this.needsPairing = false;
      if (this.error === t(kNoHost)) this.error = '';
    } catch (e) {
      if (e instanceof ApiError && e.status === 401) this.needsPairing = true;
      else if (!(e instanceof ApiError)) this.error = t(kNoHost);
    }
  }

  async accept(state: HostState) {
    if (state.number <= this.#newest) return; // a newer one came first
    this.#newest = state.number;
    this.#clock = this.#receivedAt = performance.now();
    this.host = state;
    if (!this.#chosen) {
      this.#chosen = true;
      this.output = state.isHost && state.player.available ? 'host' : 'here';
    }
    if (this.#failures !== null && state.player.failures > this.#failures)
      this.error = t('“{title}” could not be played and was skipped.', { title: state.player.failedTitle });
    this.#failures = state.player.failures;
    if (state.library.lists !== this.#lists) {
      const [playlists, favourites] = await Promise.all([get<Playlist[]>('playlists'), get<Track[]>('favourites')]);
      this.playlists = playlists;
      this.favourites = favourites;
      this.#lists = state.library.lists;
    }
    if (state.player.queueVersion !== this.#hostQueueVersion) {
      const queue = await get<{ version: number; items: QueueEntry[] }>('queue');
      this.#hostQueue = queue.items;
      this.#hostQueueVersion = queue.version;
    }
  }

  isFavourite(track: Track) {
    return this.#loved.has(track.id);
  }

  async setFavourite(track: Track, on: boolean) {
    await this.attempt(() => post('favourites', { track: track.id, on }));
    await this.refresh();
  }

  // Changes a playlist. Returns false if it could not.
  async playlist(action: 'rename' | 'delete' | 'add' | 'remove' | 'move', body: object) {
    const done = await this.attempt(() => post(`playlists/${action}`, body));
    await this.refresh();
    return done !== undefined;
  }

  async createPlaylist(name: string, tracks: Track[] = []) {
    const made = await this.attempt(() => post<{ id: number }>('playlists/create', { name, tracks: tracks.map((t) => t.id) }));
    await this.refresh();
    return made?.id;
  }

  #send(path: string, body?: object) {
    return this.attempt(async () => this.accept(await post<HostState>(path, body)));
  }

  choose(output: 'host' | 'here') {
    if (output === 'host') this.#audio.pause();
    this.output = output;
  }

  // Plays the tracks from "start". Tracks that cannot be played are left out.
  async play(tracks: Track[], start = 0, shuffle?: boolean) {
    if (shuffle && start === 0) start = Math.floor(Math.random() * tracks.length);
    if (this.onHost) return this.#send('queue/play', { tracks: tracks.map((t) => t.id), start, shuffle });
    const playable = tracks.filter((t) => t.playable);
    if (!playable.length) {
      this.error = t('None of these tracks can be played yet.');
      return;
    }
    if (shuffle !== undefined) this.#shuffle = shuffle;
    this.#unshuffled = this.#queue = this.#entries(playable);
    const index = Math.max(0, playable.indexOf(tracks[start]));
    this.#key = this.#queue[index].key;
    if (this.#shuffle) this.#mix();
    await this.#start(this.#key);
  }

  async add(tracks: Track[], next = false) {
    if (this.onHost) return this.#send('queue/add', { tracks: tracks.map((t) => t.id), next });
    const entries = this.#entries(tracks.filter((t) => t.playable));
    const insert = (list: QueueEntry[]) => {
      const at = next ? list.findIndex((e) => e.key === this.#key) + 1 : list.length;
      return [...list.slice(0, at), ...entries, ...list.slice(at)];
    };
    this.#queue = insert(this.#queue);
    this.#unshuffled = insert(this.#unshuffled);
    if (!this.#key && entries.length) this.#load(entries[0].key);
  }

  async jump(key: number) {
    if (this.onHost) return this.#send('queue/jump', { key });
    await this.#start(key);
  }

  async remove(key: number) {
    if (this.onHost) return this.#send('queue/remove', { key });
    const index = this.#queue.findIndex((e) => e.key === key);
    const playing = this.#here.playing;
    const rest = this.#queue.filter((e) => e.key !== key);
    this.#unshuffled = this.#unshuffled.filter((e) => e.key !== key);
    this.#queue = rest;
    if (key !== this.#key) return;
    if (playing && rest[index]) await this.#start(rest[index].key);
    else this.#load((rest[index] ?? rest[0])?.key ?? 0);
  }

  async move(key: number, to: number) {
    if (this.onHost) return this.#send('queue/move', { key, to });
    const list = [...this.#queue];
    const [entry] = list.splice(
      list.findIndex((e) => e.key === key),
      1,
    );
    list.splice(to, 0, entry);
    this.#queue = list;
    if (!this.#shuffle) this.#unshuffled = list;
  }

  async clear() {
    if (this.onHost) return this.#send('queue/clear');
    this.#queue = this.#unshuffled = [];
    this.#load(0);
  }

  async toggle(play = !this.now.playing) {
    if (this.onHost) return this.#send(play ? 'player/play' : 'player/pause');
    if (!play) this.#audio.pause();
    else if (this.#key) await this.#resume();
  }

  async next() {
    if (this.onHost) return this.#send('player/next');
    this.#step(1, true);
  }

  async previous() {
    if (this.onHost) return this.#send('player/previous');
    if (this.#audio.currentTime > 3) this.#audio.currentTime = 0;
    else this.#step(-1, true);
  }

  async seek(value: number) {
    if (this.onHost) return this.#send('player/seek', { value });
    this.#audio.currentTime = value;
  }

  async setVolume(value: number) {
    if (this.onHost) return this.#send('player/volume', { value });
    this.#volume = value;
    this.#applyVolume();
    this.#here.volume = value;
  }

  setScreenOn(on: boolean) {
    this.screenOn = on;
    localStorage.setItem('screenOn', on ? 'yes' : 'no');
  }

  async toggleShuffle() {
    if (this.onHost) return this.#send('player/shuffle', { value: !this.shuffle });
    this.#shuffle = !this.#shuffle;
    if (this.#shuffle) this.#mix();
    else this.#queue = this.#unshuffled;
  }

  async cycleRepeat() {
    const next = ({ off: 'all', all: 'one', one: 'off' } as const)[this.repeat];
    if (this.onHost) return this.#send('player/repeat', { value: next });
    this.#repeat = next;
  }

  #entries(tracks: Track[]): QueueEntry[] {
    return tracks.map((track) => ({ key: this.#nextKey++, track }));
  }

  // Shuffles the queue, with the current track first.
  #mix() {
    const rest = this.#queue.filter((e) => e.key !== this.#key);
    for (let i = rest.length - 1; i > 0; i--) {
      const j = Math.floor(Math.random() * (i + 1));
      [rest[i], rest[j]] = [rest[j], rest[i]];
    }
    this.#queue = [...this.#queue.filter((e) => e.key === this.#key), ...rest];
  }

  // iPhones do not let a page change the volume, so there this has no effect.
  #applyVolume() {
    this.#audio.volume = Math.min(1, this.#volume * this.#level);
  }

  async #findLevel(track: Track) {
    const key = this.#key;
    let level = 1;
    if (track.id > 0 && this.host?.levelling.mode !== 'off')
      level = await get<{ level: number }>(`tracks/${track.id}/level`).then((r) => r.level, () => 1);
    if (key !== this.#key) return;
    this.#level = level;
    this.#applyVolume();
  }

  async setLevelling(value: Levelling) {
    await this.#send('levelling', { value });
    if (!this.onHost && this.track) await this.#findLevel(this.track);
  }

  #countPlay() {
    const l = this.#listened;
    const at = this.#audio.currentTime;
    if (l.key !== this.#key) this.#listened = { key: this.#key, seconds: 0, at, counted: false };
    else {
      const passed = at - l.at;
      if (passed > 0 && passed < 2) l.seconds += passed; // larger steps are seeking
      l.at = at;
      const track = this.#queue.find((e) => e.key === this.#key)?.track;
      if (l.counted || !track || track.id <= 0 || l.seconds < Math.min(track.duration / 2, 240)) return;
      l.counted = true;
      void post('history', { track: track.id }).catch(() => {}); // not worth a message
    }
  }

  // Tells the lock screen how far the song is.
  #showPosition() {
    const { duration, currentTime, paused, ended } = this.#audio;
    if (!('mediaSession' in navigator) || !(duration > 0 && duration < Infinity)) return;
    navigator.mediaSession.playbackState = paused && !ended ? 'paused' : 'playing';
    navigator.mediaSession.setPositionState({ duration, position: Math.min(currentTime, duration) });
  }

  #load(key: number, starting = false) {
    if (!starting) holdPlayback(false);
    this.#key = key;
    const track = this.track;
    if (track) void this.#findLevel(track);
    if (!track) {
      this.#audio.removeAttribute('src');
      this.#audio.load();
      return;
    }
    this.#audio.src = streamUrl(track);
    // Shown on a phone's lock screen, in browsers that support it.
    if ('mediaSession' in navigator)
      navigator.mediaSession.metadata = new MediaMetadata({
        title: track.title,
        artist: track.artist,
        album: track.album,
        artwork: track.artwork ? [{ src: artworkUrl(track.artwork), type: 'image/jpeg' }] : [],
      });
  }

  async #start(key: number) {
    this.#load(key, true);
    await this.#resume();
  }

  async #resume() {
    try {
      await this.#audio.play();
      this.error = '';
    } catch (e) {
      // Starting another track interrupts this one, which is not a problem.
      if (e instanceof DOMException && e.name === 'AbortError') return;
      holdPlayback(false);
      this.error = t('This browser could not play the track.');
    }
  }

  #step(by: 1 | -1, pressed = false) {
    const length = this.#queue.length;
    let to = this.#queue.findIndex((e) => e.key === this.#key) + by;
    if (to < 0 || to >= length) {
      if (this.#repeat === 'off' || !length) {
        if (!pressed && length) this.#load(this.#queue[0].key);
        return;
      }
      to = (to + length) % length;
    }
    if (pressed && !this.#here.playing) this.#load(this.#queue[to].key);
    else void this.#start(this.#queue[to].key);
  }
}

export const session = new Session();
