import { existsSync, statSync } from 'node:fs';
import { readFile } from 'node:fs/promises';
import { extname, resolve, sep } from 'node:path';
import type { Plugin } from 'vite';

// `vite preview` for the browser tests (SOLARSYSTEM_TEST_FIXTURES=1, set by playwright.config.ts).
// Two jobs, both about making a missing file visible instead of hiding it:
//  1. Core resources that are published by `deploy.py assets` and never committed (the Phobos/Deimos/ring
//     meshes, Star_Spectrum_Low.dds, flares_bright_Low.dds) are served from tests/fixtures/web-assets/
//     when dist/ has no copy. dist/ itself is never touched, so a fixture cannot be uploaded over a real asset.
//  2. A request for a file that exists in neither place answers a real 404. `vite preview` otherwise answers
//     it with 200 and index.html (the SPA fallback), which looks like a file to everything but a decoder.
//  3. The full-resolution planet textures (resource/textures/*.dds, hundreds of MB) are only streamed once a body is
//     focused at a high tier. They are answered with the 4x4 stand-in below, so the streaming path runs without the
//     real files. Everything else still 404s; the low-resolution set in resource/textures_low/ is preloaded.
// Pages, directories and the base URL itself are left to preview's normal handling.
const MIME: Record<string, string> = {
    '.obj': 'text/plain; charset=utf-8',
    '.dds': 'application/octet-stream',
    '.ktx2': 'application/octet-stream',
    '.mp3': 'audio/mpeg',
};

/**
 * `fixtureRoot` mirrors the deployed layout (`resource/...`). `committedModels` is the repo's own
 * `resource/models/`: sphere.obj is the one model that is committed, and nothing preloads it.
 */
export function testFixturesPlugin(fixtureRoot: string, committedModels: string): Plugin {
    return {
        name: 'solar-system-test-fixtures',
        apply: 'serve',
        configurePreviewServer(server) {
            if (process.env.SOLARSYSTEM_TEST_FIXTURES !== '1') {
                return;
            }
            const { base, root, build } = server.config;
            const outDir = resolve(root, build.outDir);
            server.middlewares.use((req, res, next) => {
                if (req.method !== 'GET' && req.method !== 'HEAD') {
                    next();
                    return;
                }
                const path = decodeURIComponent((req.url ?? '').split('?')[0]);
                if (!path.startsWith(base) || extname(path) === '' || extname(path) === '.html') {
                    next();
                    return;
                }
                const relative = path.slice(base.length);
                const inDist = resolve(outDir, relative);
                if (inDist.startsWith(outDir + sep) && existsSync(inDist) && statSync(inDist).isFile()) {
                    next();
                    return;
                }
                const standIn = /^resource\/textures\/[^/]+\.dds$/.test(relative)
                    ? [resolve(fixtureRoot, 'resource/textures_low/Star_Spectrum_Low.dds')]
                    : [];
                const candidates = [
                    resolve(fixtureRoot, relative),
                    ...standIn,
                    ...(relative.startsWith('resource/models/')
                        ? [resolve(committedModels, relative.slice('resource/models/'.length))]
                        : []),
                ];
                const fixture = candidates.find(
                    (file) =>
                        (file.startsWith(fixtureRoot + sep) || file.startsWith(committedModels + sep)) &&
                        existsSync(file) &&
                        statSync(file).isFile(),
                );
                if (fixture) {
                    void readFile(fixture).then((body) => {
                        res.statusCode = 200;
                        res.setHeader('Content-Type', MIME[extname(fixture)] ?? 'application/octet-stream');
                        res.setHeader('Content-Length', String(body.length));
                        res.end(req.method === 'HEAD' ? undefined : body);
                    }, next);
                    return;
                }
                res.statusCode = 404;
                res.setHeader('Content-Type', 'text/plain; charset=utf-8');
                res.end(`404 ${path}`);
            });
        },
    };
}
