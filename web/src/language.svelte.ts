// The interface is written in English. Each file in "languages" translates it, with the
// English text as the key. To add a language: node tools/languages.mjs fr "Français"
interface Language {
  name: string; // in the language itself
  // Text with a number may have a form for each plural, such as {"one": …, "other": …}.
  text: Record<string, string | Partial<Record<Intl.LDMLPluralRule, string>>>;
}
type Values = Record<string, string | number>;

const all: Record<string, Language> = { en: { name: 'English', text: {} } };
const files = import.meta.glob<Language>('./languages/*.json', { eager: true, import: 'default' });
for (const [path, file] of Object.entries(files)) all[path.replace(/^.*\/|\.json$/g, '')] = file;
export const languages = Object.entries(all).map(([code, { name }]) => ({ code, name }));

// What this person chose on this device, or else what their browser is set to.
function preferred() {
  const base = (code: string) => code.toLowerCase().split('-')[0];
  for (const wanted of [localStorage.getItem('language') ?? '', ...navigator.languages]) {
    const found =
      languages.find((l) => l.code.toLowerCase() === wanted.toLowerCase()) ??
      languages.find((l) => base(l.code) === base(wanted));
    if (found) return found.code;
  }
  return 'en';
}

let current = $state(preferred());
document.documentElement.lang = current; // also picks the right shapes for Japanese characters
export const language = () => current;
export function setLanguage(code: string) {
  current = document.documentElement.lang = code;
  localStorage.setItem('language', code);
}

const fill = (text: string, values: Values) => text.replace(/\{(\w+)\}/g, (_, name) => String(values[name] ?? ''));

export function t(english: string, values: Values = {}) {
  const found = all[current].text[english];
  return fill((typeof found === 'string' && found) || english, values);
}

// Marks text that is translated where it is shown, so that tools/languages.mjs finds it.
export const later = (english: string) => english;

// A number of things, such as "1 song" or "12 songs".
export function count(n: number, one: string) {
  const english = n === 1 ? `{n} ${one}` : `{n} ${one}s`;
  const found = all[current].text[`{n} ${one}s`];
  const form = typeof found === 'string' ? found : (found?.[new Intl.PluralRules(current).select(n)] ?? found?.other);
  return fill(form || english, { n: n.toLocaleString(current) });
}

// Messages from the host are English. Some have a name or a number in them.
const withValue = [
  later('Port {value} is used by another program, so sharing could not start.'),
  later('The scan stopped: {value}'),
  later('Not connected: {value}.'),
  later('Could not read: {value}.'),
];
const patterns = withValue.map((english) => {
  const [before, after] = english.split('{value}').map((s) => s.replace(/[.*+?^${}()|[\]\\]/g, '\\$&'));
  // Several may follow each other, and a folder name may contain a full stop.
  return { english, pattern: new RegExp(`${before}(.+?)${after}(?=\\s*$|\\s+(?:Not connected|Could not read): )`, 'g') };
});
export function fromHost(message: string) {
  if (message in all[current].text) return t(message);
  for (const { english, pattern } of patterns) message = message.replace(pattern, (_, value) => t(english, { value }));
  return message;
}

// Names the host gives to devices, such as "Windows PC (Firefox)".
const devices = [
  later('Android phone'),
  later('Android tablet'),
  later('Windows PC'),
  later('Mac or iPad'),
  later('Linux PC'),
  later('Other device'),
];
export function deviceName(name: string) {
  const known = devices.find((d) => name === d || name.startsWith(`${d} (`));
  return known ? t(known) + name.slice(known.length) : name;
}

// The menu of the icon beside the clock is not part of the page, so the host is told these.
export const trayWords = () =>
  Object.fromEntries(
    [
      later('Open Lazy Player'),
      later('Play'),
      later('Pause'),
      later('Next track'),
      later('Previous track'),
      later('Quit'),
      later('Lazy Player is still running'),
      later('Other devices can keep playing your music. To stop it, right-click this icon and choose Quit.'),
    ].map((english) => [english, t(english)]),
  );
