import type { Album } from './api';
import { fold } from './format';

// Looks for album covers at MusicBrainz and the Cover Art Archive, two free public
// collections. Sends only the names of the artist and the album.

export class Busy extends Error {}

const wait = (ms: number, signal: AbortSignal) =>
  new Promise<void>((resolve, reject) => {
    signal.throwIfAborted();
    const timer = setTimeout(resolve, ms);
    signal.addEventListener('abort', () => (clearTimeout(timer), reject(signal.reason)), { once: true });
  });

// Tries again when a site says it is too busy, for about a minute and a half. MusicBrainz
// is often busy for one question and free for the next.
async function ask(url: string, signal: AbortSignal, waiting: (busy: boolean) => void) {
  for (const pause of [2000, 3000, 5000, 8000, 10000, 15000, 20000, 25000, 0]) {
    const response = await fetch(url, { signal, credentials: 'omit' });
    const busy = response.status === 503 || response.status === 429;
    waiting(busy);
    if (!busy) return response;
    if (pause) await wait(pause, signal);
  }
  throw new Busy();
}

// Only letters and digits, so "Wires...And" and "Wires… and" are the same.
const plain = (text: string) => fold(text).replace(/&/g, 'and').replace(/[^\p{L}\p{N}]/gu, '');
// Without an ending such as "(Deluxe Edition)" or "[Disc 1]".
const withoutEnding = (title: string) => title.replace(/\s*[([][^)\]]*[)\]]\s*$/, '');
const quoted = (text: string) => `"${text.replace(/["\\]/g, ' ')}"`;

interface Group {
  id: string;
  title: string;
  'artist-credit'?: { name: string; artist?: { name: string } }[];
  'secondary-types'?: string[];
}

// Returns the cover, or null if there is none that surely belongs to this album.
export async function findCover(
  album: Album,
  signal: AbortSignal,
  waiting: (busy: boolean) => void,
): Promise<Blob | null> {
  const artist = plain(album.artist);
  for (const title of new Set([album.title, withoutEnding(album.title)])) {
    if (!plain(title)) continue;
    await wait(1100, signal); // the site allows one question each second
    const query = `releasegroup:${quoted(title)} AND artist:${quoted(album.artist)}`;
    const response = await ask(
      `https://musicbrainz.org/ws/2/release-group?fmt=json&limit=10&query=${encodeURIComponent(query)}`,
      signal,
      waiting,
    );
    if (!response.ok) throw new Error(`MusicBrainz answered ${response.status}`);
    const groups: Group[] = (await response.json())['release-groups'] ?? [];
    const same = groups.filter(
      (g) =>
        [plain(g.title), plain(withoutEnding(g.title))].includes(plain(title)) &&
        g['artist-credit']?.some((c) => plain(c.name) === artist || plain(c.artist?.name ?? '') === artist),
    );
    // Studio albums before live recordings and collections of the same name.
    same.sort((a, b) => (a['secondary-types']?.length ?? 0) - (b['secondary-types']?.length ?? 0));
    for (const group of same.slice(0, 3)) {
      const image = await ask(`https://coverartarchive.org/release-group/${group.id}/front-500`, signal, waiting);
      if (image.ok) return image.blob();
    }
  }
  return null;
}
