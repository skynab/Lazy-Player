import { readFileSync } from 'node:fs';
import { svelte } from '@sveltejs/vite-plugin-svelte';
import { defineConfig, type Plugin } from 'vite';

// Turns the user guide into HTML while building, so the app and the project page share one
// text. Knows only the Markdown that the guide uses, and stops the build at anything else.
function guideToHtml(text: string) {
  const inline = (s: string) =>
    s
      .replaceAll('&', '&amp;')
      .replaceAll('<', '&lt;')
      .replace(/`([^`]+)`/g, '<code>$1</code>')
      .replace(/\*\*([^*]+)\*\*/g, '<strong>$1</strong>');
  const blocks = text.replaceAll('\r\n', '\n').trim().split(/\n{2,}/);
  return blocks
    .map((block) => {
      const lines = block.split('\n');
      const heading = /^(#{1,3}) (.+)$/.exec(block);
      if (heading) return `<h${heading[1].length}>${inline(heading[2])}</h${heading[1].length}>`;
      for (const [tag, mark] of [['ul', /^- /], ['ol', /^\d+\. /]] as const)
        if (lines.every((l) => mark.test(l)))
          return `<${tag}>${lines.map((l) => `<li>${inline(l.replace(mark, ''))}</li>`).join('')}</${tag}>`;
      if (lines.length > 1 || /^(?:[#>|-]|\*(?!\*))|\]\(/.test(block)) throw new Error(`The guide: cannot convert: ${lines[0]}`);
      return `<p>${inline(block)}</p>`;
    })
    .join('\n');
}

const guide: Plugin = {
  name: 'guide',
  enforce: 'pre',
  load(id) {
    if (!/\/GUIDE(\.[\w-]+)?\.md$/.test(id)) return null;
    this.addWatchFile(id);
    return `export default ${JSON.stringify(guideToHtml(readFileSync(id, 'utf8')))}`;
  },
};

export default defineConfig({
  plugins: [guide, svelte()],
  // Safari 15 covers iPhones back to the iPhone 6s.
  build: { target: ['es2022', 'safari15'], assetsInlineLimit: 0, modulePreload: false },
});
