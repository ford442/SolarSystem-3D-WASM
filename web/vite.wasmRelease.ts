import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readdirSync, readFileSync, renameSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { brotliCompressSync, constants as zlib, gzipSync } from 'node:zlib';
import type { Plugin } from 'vite';

// Versioned binaries (docs/RELEASE.md "Caching and versioned URLs").
//
// build-web.sh copies the Emscripten outputs into public/ under fixed names (SolarSystem.wasm, SolarSystem.data,
// SolarSystem-mt.js/.wasm, SolarSystem-wgpu*). Served from fixed URLs, a browser could pair a new app bundle with
// an old .wasm it still had cached. At build time this plugin moves them into `wasm/<release>/`, where <release> is
// a hash of their bytes, so a new binary is always a new URL and an unchanged one keeps its cache. The names inside
// the folder stay the same: the threaded glue starts its workers from its own URL, and they must find it there.
// Precompressed .br and .gz siblings are written beside each file for a server that can serve them (public/.htaccess).
//
// The dev server keeps them at the base root (no release folder): `import.meta.env.VITE_WASM_RELEASE` is '' there.

/** The Emscripten outputs build-web.sh puts in public/. src/SolarSystem.js is bundled by Vite, so it is not one. */
export const WASM_BINARY = /^SolarSystem(-wgpu)?(-mt)?\.(js|wasm|data)$/;
export const RELEASE_DIR = 'wasm';
const COMPRESS = /\.(js|wasm|data)$/;

/** Hash of every binary's name and bytes (16 hex), or '' when public/ has none (a TypeScript-only checkout). */
export function wasmReleaseId(publicDir: string): string {
    if (!existsSync(publicDir)) {
        return '';
    }
    const names = readdirSync(publicDir)
        .filter((name) => WASM_BINARY.test(name))
        .sort();
    if (names.length === 0) {
        return '';
    }
    const hash = createHash('sha256');
    for (const name of names) {
        hash.update(name);
        hash.update('\0');
        hash.update(readFileSync(join(publicDir, name)));
        hash.update('\0');
    }
    return hash.digest('hex').slice(0, 16);
}

/** Moves the binaries Vite copied to `outDir` into `outDir/wasm/<release>/` and writes .br/.gz beside them. */
export function moveBinariesIntoRelease(outDir: string, release: string, compress = true): string[] {
    const target = join(outDir, RELEASE_DIR, release);
    mkdirSync(target, { recursive: true });
    const moved: string[] = [];
    for (const name of readdirSync(outDir).filter((entry) => WASM_BINARY.test(entry))) {
        const to = join(target, name);
        renameSync(join(outDir, name), to);
        moved.push(name);
        if (compress && COMPRESS.test(name)) {
            const bytes = readFileSync(to);
            writeFileSync(`${to}.gz`, gzipSync(bytes, { level: 9 }));
            writeFileSync(
                `${to}.br`,
                brotliCompressSync(bytes, {
                    params: {
                        [zlib.BROTLI_PARAM_QUALITY]: 11,
                        [zlib.BROTLI_PARAM_SIZE_HINT]: bytes.length,
                        [zlib.BROTLI_PARAM_MODE]: name.endsWith('.js')
                            ? zlib.BROTLI_MODE_TEXT
                            : zlib.BROTLI_MODE_GENERIC,
                    },
                }),
            );
        }
    }
    return moved.sort();
}

/** `release` comes from wasmReleaseId(publicDir); '' leaves the binaries where they are. */
export function wasmReleasePlugin(release: string): Plugin {
    let outDir = '';
    return {
        name: 'solar-system-wasm-release',
        apply: 'build',
        config() {
            return { define: { 'import.meta.env.VITE_WASM_RELEASE': JSON.stringify(release) } };
        },
        configResolved(config) {
            outDir = resolve(config.root, config.build.outDir);
        },
        closeBundle() {
            if (release === '') {
                return;
            }
            const moved = moveBinariesIntoRelease(outDir, release);
            this.info(`moved ${moved.join(', ')} into ${RELEASE_DIR}/${release}/ (+ .br/.gz)`);
        },
    };
}
