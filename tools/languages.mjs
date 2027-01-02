// Keeps the translations in web/src/languages complete.
//   node tools/languages.mjs --check         check every language, for CI
//   node tools/languages.mjs fr "Français"   add a language, or the text a language lacks
// New text is added as "", to be filled in. Text that is no longer used is removed.
// The help page is translated in docs/GUIDE.<code>.md. Without it, the English one is shown.
import { existsSync, readFileSync, readdirSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));
const read = (path) => readFileSync(root + path, 'utf8');
const folder = 'web/src/languages/';

// All text that people see, in the order it appears in the source.
const used = new Set();
const sources = readdirSync(root + 'web/src', { recursive: true }).map((f) => f.replaceAll('\\', '/')).sort();
for (const file of sources.filter((f) => /\.(ts|svelte)$/.test(f))) {
  const source = read(`web/src/${file}`);
  // t('…') and later('…'), but not t(variable)
  for (const [, text] of source.matchAll(/(?<![\w.])(?:t|later)\(\s*('(?:[^'\\\n]|\\.)*'|"(?:[^"\\\n]|\\.)*")/g))
    used.add(text.slice(1, -1).replace(/\\(.)/g, '$1'));
  for (const [, one] of source.matchAll(/(?<![\w.])count\([^'"\n]*?,\s*'([^']+)'\)/g)) used.add(`{n} ${one}s`);
}
const errors = [];
for (const file of readdirSync(root + 'src/server').filter((f) => f.endsWith('.cpp')).sort())
  for (const [, text] of read(`src/server/${file}`).matchAll(/fail\(res,\s*\d+,\s*"([^"]+)"\)/g)) used.add(text);
for (const [, text] of read('src/desktop/system_windows.cpp').matchAll(/\bword\("([^"]+)"\)/g))
  if (!used.has(text)) errors.push(`trayWords in language.svelte.ts lacks "${text}"`);

const names = (text) => [...new Set(text.match(/\{\w+\}/g))].sort().join();
const bold = (text) => text.split('**').length;

const [code, name] = process.argv.slice(2);
if (code && code !== '--check') {
  const path = `${folder}${code}.json`;
  const old = existsSync(root + path) ? JSON.parse(read(path)) : { name: name ?? code, text: {} };
  const text = Object.fromEntries([...used].map((english) => [english, old.text[english] ?? '']));
  writeFileSync(root + path, JSON.stringify({ name: name ?? old.name, text }, null, 2) + '\n');
  console.log(`${path}: ${Object.values(text).filter((t) => !t).length} of ${used.size} still to translate`);
} else {
  const files = readdirSync(root + folder);
  for (const file of files) {
    const { text } = JSON.parse(read(folder + file));
    for (const english of used) {
      const found = text[english];
      const forms = typeof found === 'object' ? Object.values(found) : [found];
      if (!forms.length || forms.some((f) => !f)) errors.push(`${file} lacks: ${english}`);
      else if (typeof found === 'object' && !found.other) errors.push(`${file} needs an "other" form: ${english}`);
      else if (forms.some((f) => names(f) !== names(english))) errors.push(`${file} changes a {name} in: ${english}`);
      else if (forms.some((f) => bold(f) !== bold(english))) errors.push(`${file} changes the ** in: ${english}`);
    }
    for (const english of Object.keys(text)) if (!used.has(english)) errors.push(`${file} has text that is not used: ${english}`);
  }
  if (errors.length) {
    console.error(errors.join('\n') + '\n\nRun "node tools/languages.mjs <code>" to update a file, then fill in the empty text.');
    process.exit(1);
  }
  console.log(`${files.length} translation${files.length === 1 ? '' : 's'} checked, ${used.size} texts each.`);
}
