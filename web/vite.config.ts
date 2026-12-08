import { readFile } from 'node:fs/promises';
import { resolve, sep } from 'node:path';
import { fileURLToPath } from 'node:url';
import { defineConfig, type Plugin } from 'vite';
import { normalizeBase } from './src/buildBase';
import { buildInfoPlugin, collectVersionJson } from './vite.buildInfo';
import { testFixturesPlugin } from './vite.testFixtures';
import { wasmReleaseId, wasmReleasePlugin } from './vite.wasmRelease';

// Dev only: serve ../resource/shaders at <base>__dev/shaders/ for the shader hot reload
// (src/shaderReload.ts). The build preloads shaders into the .data bundle instead.
const shaderRoot = fileURLToPath(new URL('../resource/shaders', import.meta.url));
function devShaderRoute(): Plugin {
    return {
        name: 'solar-system-dev-shaders',
        apply: 'serve',
        configureServer(server) {
            server.middlewares.use(`${server.config.base}__dev/shaders`, (req, res, next) => {
                const relative = decodeURIComponent((req.url ?? '').split('?')[0]).replace(/^\/+/, '');
                const file = resolve(shaderRoot, relative);
                if (!file.startsWith(shaderRoot + sep)) {
                    res.statusCode = 403;
                    res.end();
                    return;
                }
                readFile(file, 'utf8').then(
                    (text) => {
                        res.setHeader('Content-Type', 'text/plain; charset=utf-8');
                        res.setHeader('Cache-Control', 'no-store');
                        res.end(text);
                    },
                    () => next(),
                );
            });
        },
    };
}

// Dev/preview serve Option B (COEP+COOP), which production uses too now that the pthread
// build ships: on an isolated page bootstrap.ts loads SolarSystem-mt.js and the job pool runs
// on workers (docs/CROSS_ORIGIN_HEADERS.md). Asset CDNs emit CORS + CORP, not COEP/COOP.
// SOLARSYSTEM_NO_ISOLATION=1 serves Option A instead (no isolation: the single-threaded
// build), which the second Playwright smoke run uses.
const isolationOff = process.env.SOLARSYSTEM_NO_ISOLATION === '1';
const appIsolationHeaders: Record<string, string> = isolationOff
    ? {}
    : {
          'Cross-Origin-Embedder-Policy': 'require-corp',
          'Cross-Origin-Opener-Policy': 'same-origin',
          'Cross-Origin-Resource-Policy': 'same-origin',
      };

// VITE_BASE moves the whole app (docs/RELEASE.md): production is /solar-system/, staging is a sibling
// such as /solar-system-staging/. The app reads it back through import.meta.env.BASE_URL.
const base = normalizeBase(process.env.VITE_BASE);
const webDir = fileURLToPath(new URL('.', import.meta.url));
// The binaries build-web.sh put in public/ move into wasm/<hash of their bytes>/ at build time (vite.wasmRelease.ts).
const wasmRelease = wasmReleaseId(fileURLToPath(new URL('public', import.meta.url)));

export default defineConfig({
    base,
    plugins: [
        devShaderRoute(),
        buildInfoPlugin(collectVersionJson(webDir, base, wasmRelease)),
        wasmReleasePlugin(wasmRelease),
        // Only active under SOLARSYSTEM_TEST_FIXTURES=1 (playwright.config.ts): fixtures + real 404s for `vite preview`.
        testFixturesPlugin(
            fileURLToPath(new URL('../tests/fixtures/web-assets', import.meta.url)),
            fileURLToPath(new URL('../resource/models', import.meta.url)),
        ),
    ],
    server: {
        fs: {
            // Allow serving files from one level up to the project root
            allow: ['..'],
        },
        headers: appIsolationHeaders,
    },
    preview: {
        headers: appIsolationHeaders,
    },
    publicDir: 'public', // This is default, but explicit for clarity
    build: {
        target: 'esnext', // Support top-level await and modern features if needed
    },
});
