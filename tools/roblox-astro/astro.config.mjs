import { defineConfig } from 'astro/config';

export default defineConfig({
  site: 'https://roblox.in.net',
  output: 'static',
  base: '/',
  build: {
    format: 'directory',
  },
});
