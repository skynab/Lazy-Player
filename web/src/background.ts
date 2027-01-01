import silence from './silence.flac';

const android = /Android/.test(navigator.userAgent);

// Android mutes a browser behind a locked screen if its sound stops even briefly, as it does
// between two songs. A silent clip under the music fills that gap. It must last over five
// seconds, or Chrome does not count it. iPhones do not need it.
const filler = android ? new Audio(silence) : null;
if (filler) filler.loop = true;

export function holdPlayback(on: boolean) {
  if (!on) filler?.pause();
  else if (filler?.paused) void filler.play().catch(() => {});
}

// Browsers offer their real "keep the screen on" only to encrypted pages, which this is not.
// Chrome on Android also keeps it on while a page shows a live video, so play a tiny one.
export const canKeepScreenOn = android && 'captureStream' in HTMLCanvasElement.prototype;
let video: HTMLVideoElement | null = null;

export function keepScreenOn(on: boolean) {
  if (!on || !canKeepScreenOn) return video?.pause();
  if (!video) {
    const canvas = document.createElement('canvas');
    canvas.width = canvas.height = 16;
    const picture = canvas.getContext('2d');
    video = document.createElement('video');
    video.muted = video.playsInline = true;
    video.srcObject = canvas.captureStream();
    picture?.fillRect(0, 0, 16, 16); // the video starts with its first picture
  }
  void video.play().catch(() => {});
}
