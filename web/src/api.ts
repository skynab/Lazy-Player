import { fromHost, t } from './language.svelte';

export interface Track {
  id: number;
  title: string;
  artist: string;
  album: string;
  albumId: number;
  artwork: string;
  disc: number;
  track: number;
  duration: number;
  playable: boolean;
}
export interface Album {
  id: number;
  title: string;
  artist: string;
  year: number;
  tracks: number;
  discs: number;
  duration: number;
  artwork: string;
}
export interface Artist {
  id: number;
  name: string;
  albums: number;
  tracks: number;
}
export interface Genre {
  id: number;
  name: string;
  albums: number;
}
export interface Playlist {
  id: number;
  name: string;
  tracks: number;
  duration: number;
}
export interface Folder {
  root: number;
  path: string;
  name: string;
  tracks: number;
}
export type Levelling = 'off' | 'songs' | 'albums';
export interface LyricLine {
  time: number; // negative if the words have no times
  text: string;
}
export interface PlayedTrack {
  track: Track;
  last: number;
  times: number;
}
export type Repeat = 'off' | 'all' | 'one';
export interface QueueEntry {
  key: number;
  track: Track;
}
export interface HostState {
  number: number; // higher is newer
  isHost: boolean;
  version: string;
  player: {
    available: boolean;
    playing: boolean;
    position: number;
    duration: number;
    volume: number;
    shuffle: boolean;
    repeat: Repeat;
    key: number;
    track: Track | null;
    queueVersion: number;
    failures: number;
    failedTitle: string;
  };
  levelling: { mode: Levelling; left: number };
  library: { version: number; lists: number; scanning: boolean; changing?: boolean; done: number; total: number; problem?: string };
  sharing?: {
    on: boolean;
    urls: string[];
    code: string; // empty if there is a password
    password: boolean;
    problem: string;
    devices: { id: string; name: string; seen: number }[];
  };
}
export interface LibraryInfo {
  folders: string[];
  tracks: number;
  albums: number;
  artists: number;
  unavailable: number;
  attention: Record<string, string[]>;
}

export class ApiError extends Error {
  constructor(
    readonly status: number,
    message: string,
  ) {
    super(message);
  }
}

async function request(path: string, body?: object): Promise<Response> {
  const response = await fetch(
    path,
    body && {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(body),
    },
  );
  if (!response.ok) {
    const detail = await response.json().catch(() => null);
    throw new ApiError(response.status, detail?.error ? fromHost(detail.error) : t('Something went wrong'));
  }
  return response;
}

export const get = async <T>(path: string): Promise<T> => (await request(`/api/${path}`)).json();
export const post = async <T>(path: string, body: object = {}): Promise<T> =>
  (await request(`/api/${path}`, body)).json();
export const pair = (code: string) => request('/api/pair', { code });

export const artworkUrl = (name: string) => `/api/artwork/${name}`;

// Formats this browser can play beyond MP3, FLAC and WAV. The host converts the others.
const probe = new Audio();
const extra = Object.entries({
  aac: 'audio/mp4; codecs="mp4a.40.2"',
  alac: 'audio/mp4; codecs="alac"',
  vorbis: 'audio/ogg; codecs="vorbis"',
  opus: 'audio/ogg; codecs="opus"',
})
  .filter(([, type]) => probe.canPlayType(type) === 'probably')
  .map(([name]) => name)
  .join(',');
export const streamUrl = (track: Track) => `/api/tracks/${track.id}/stream?can=${extra}`;
