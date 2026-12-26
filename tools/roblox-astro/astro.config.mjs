import { defineConfig } from 'astro/config';

export default defineConfig({
  site: 'https://roblox.int.eli.gift',
  output: 'static',
  base: '/',
  build: {
    format: 'directory',
  },
});
