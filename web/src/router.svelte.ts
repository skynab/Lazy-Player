// The address after "#", such as "#/album/12", decides which view is shown.
// This makes the Back button work.
const parse = () => decodeURIComponent(location.hash.replace(/^#\/?/, '')).split('/');

class Router {
  parts = $state.raw(parse());
  constructor() {
    window.addEventListener('hashchange', () => {
      this.parts = parse();
      document.querySelector('main')?.scrollTo(0, 0);
    });
  }
  get view() {
    return this.parts[0] || 'albums';
  }
  get id() {
    return Number(this.parts[1] ?? 0);
  }
}
export const router = new Router();
