import { defineConfig } from 'vitest/config';
import react from '@vitejs/plugin-react';

export default defineConfig({
  plugins: [react()],
  base: '/',
  build: {
    outDir: '../data/web',
    emptyOutDir: true,
    cssCodeSplit: false,
    assetsInlineLimit: 1_048_576,
    rollupOptions: {
      output: {
        entryFileNames: 'app.js',
        chunkFileNames: 'app-[name].js',
        assetFileNames: (info) => {
          if (info.name && info.name.endsWith('.css')) return 'style.css';
          return '[name][extname]';
        },
      },
    },
    target: 'es2018',
    minify: 'esbuild',
  },
  server: {
    proxy: {
      '/api': 'http://192.168.4.1',
    },
  },
  test: {
    include: ['src/**/*.test.{ts,tsx}'],
    passWithNoTests: true,
    environment: 'jsdom',
    setupFiles: './vitest.setup.ts',
    css: true,
  },
});
