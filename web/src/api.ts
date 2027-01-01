export interface HostState {
  isHost: boolean;
  track: { title: string; format: string } | null;
  player: {
    available: boolean;
    playing: boolean;
    position: number;
    duration: number;
    volume: number;
  };
  sharing?: { url: string; code: string };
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
    throw new ApiError(response.status, detail?.error ?? 'Something went wrong');
  }
  return response;
}

export const getState = async (): Promise<HostState> => (await request('/api/state')).json();

export const pair = (code: string) => request('/api/pair', { code });

export const control = async (
  action: 'play' | 'pause' | 'seek' | 'volume',
  value?: number,
): Promise<HostState> => (await request(`/api/player/${action}`, { value })).json();
