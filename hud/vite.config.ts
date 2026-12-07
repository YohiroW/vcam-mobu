import { defineConfig } from 'vite'

export default defineConfig({
  base: './',
  build: {
    target: 'es2022',
    modulePreload: false,
    license: { fileName: 'THIRD_PARTY_LICENSES.md' },
  },
})
