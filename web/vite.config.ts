import { svelte } from '@sveltejs/vite-plugin-svelte';
import { defineConfig } from 'vite';

export default defineConfig({
  plugins: [svelte()],
  // Safari 15 covers iPhones back to the iPhone 6s.
  build: { target: ['es2022', 'safari15'], assetsInlineLimit: 0, modulePreload: false },
});
