import { defineConfig } from 'vitest/config';
import { svelte } from '@sveltejs/vite-plugin-svelte';
import path from 'path';

export default defineConfig({
	plugins: [svelte()],
	resolve: {
		alias: {
			'$lib': path.resolve(__dirname, 'src/lib'),
		},
		/// Under jsdom, svelte's browser export must be used (default points to the server runtime)
		conditions: ['browser'],
	},
	test: {
		environment: 'jsdom',
		include: ['tests/**/*.test.ts'],
		setupFiles: ['tests/setup.ts'],
		/// jsdom environment setup takes ~40% of the total run; under concurrency waitFor polling easily exceeds the default 5s
		/// (measured: 3-7s when run alone, 6-9s timeouts at full concurrency), so raise it to 20s to eliminate false failures.
		testTimeout: 20_000,
		coverage: {
			// Under istanbul, binary-expr counts only logical operators, avoiding v8 branch noise from string concatenation `+`
			provider: 'istanbul',
			include: ['src/**'],
			// Exclude main.ts as the entry bootstrap (untestable under jsdom, has mount side effects), following the Dashboard convention.
			// CSS must be excluded: vitest 5's istanbul uncovered completion skips instrumentation for CSS,
			// which misattributes the instrumenter's leftover identity-map state (zero counts) to that file (observed polluting macros.ts).
			exclude: ['src/**/*.d.ts', 'src/main.ts', 'src/**/*.css', 'src/**/*.html', 'src-tauri/**'],
			reporter: ['text', 'json-summary', 'json'],
		},
	},
});
