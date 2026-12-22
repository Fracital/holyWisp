import { defineConfig } from 'astro/config';

export default defineConfig({
  site: 'https://ci.eli.gift',
  output: 'static',
  base: '/',
  build: {
    format: 'directory',
  },
});
